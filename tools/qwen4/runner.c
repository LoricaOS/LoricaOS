/* CPU reference and native guest smoke test for llama.cpp a5377922.
 * Time pretokenized prompts through first-piece conversion, then the
 * remaining greedy steps. Keep model loading and console I/O separate. */
#define _POSIX_C_SOURCE 200809L
#include <llama.h>
#include <ggml-cpu.h>
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "spec.h"
#include "greedy.h"
#include "spec-learn.h"
#include "spec-pointer.h"
#ifdef LORICA_Q4_GPU
#include "expert.h"
#include "attn.h"
#endif
#ifdef LORICA_Q4_SGEMM_WRAP
#include <stdatomic.h>
struct ggml_compute_params;
#include "llamafile/sgemm.h"
#include "tiled/tiled.h"
#include "q8-columns.h"

/* A single context is evaluated at a time. Keep the same vector-dot
 * reduction order as single-token decoding during verification. LLAMAFILE
 * switches to a different reduction at 2+ columns, enough to flip routing
 * and eventually the greedy choice. Leave prompt processing unchanged. */
static _Atomic int verify_columns;
static _Atomic uint64_t vnni_groups;

/* GGML can switch to a different K-quant dot product as soon as eight
 * rows hit one matrix, before the SGEMM hook below. Match the reduction
 * order of the single-token target during verification only. */
extern __typeof__(ggml_compute_forward_mul_mat_tiled) __real_ggml_compute_forward_mul_mat_tiled;
extern __typeof__(ggml_compute_forward_mul_mat_id_tiled) __real_ggml_compute_forward_mul_mat_id_tiled;

bool __wrap_ggml_compute_forward_mul_mat_tiled(const struct ggml_compute_params *params,
                                              struct ggml_tensor *dst)
{
    return !atomic_load_explicit(&verify_columns, memory_order_relaxed) &&
           __real_ggml_compute_forward_mul_mat_tiled(params, dst);
}

bool __wrap_ggml_compute_forward_mul_mat_id_tiled(const struct ggml_compute_params *params,
                                                 struct ggml_tensor *dst, int64_t expert,
                                                 int64_t count, const int32_t *rows, char *scratch)
{
    return !atomic_load_explicit(&verify_columns, memory_order_relaxed) &&
           __real_ggml_compute_forward_mul_mat_id_tiled(params, dst, expert, count, rows, scratch);
}
extern __typeof__(llamafile_sgemm) __real_llamafile_sgemm;
extern __typeof__(llamafile_sgemm) __wrap_llamafile_sgemm;
bool __wrap_llamafile_sgemm(const struct ggml_compute_params *params,
                            int64_t m, int64_t n, int64_t k,
                            const void *a, int64_t lda, const void *b, int64_t ldb,
                            void *c, int64_t ldc, int ta, int tb, int tc)
{
    if (n == 1 && q8_verify(params, m, n, k, a, lda, b, ldb, c, ldc, ta, tb, tc))
        return true;
    if (n == atomic_load_explicit(&verify_columns, memory_order_relaxed)) {
        bool handled = q8_verify(params, m, n, k, a, lda, b, ldb, c, ldc, ta, tb, tc);
        if (handled && !params->ith)
            atomic_fetch_add_explicit(&vnni_groups, 1, memory_order_relaxed);
        return handled;
    }
    return __real_llamafile_sgemm(params, m, n, k, a, lda, b, ldb, c, ldc, ta, tb, tc);
}
#endif

enum { CONTEXT = 512, BATCH = 64, MAX_STEPS = 64 };
enum { GPU_EXPERTS = 1, GPU_ATTN = 2 };
_Static_assert(MAX_DRAFT + 1 <= BATCH, "rollback needs a single ubatch");

#define REQUIRE(cond, msg) do { if (!(cond)) { fprintf(stderr, "[Q4] FAIL %s\n", msg); goto out; } } while (0)

static uint64_t now_ns(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts)) {
        perror("clock_gettime");
        exit(1);
    }
    return (uint64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

/* Disjoint wall-clock intervals. Backend syscall counters measure work
 * inside these intervals and must not be added to this total. */
#ifdef LORICA_Q4_PROFILE
struct decode_time {
    uint64_t lookup, inject, draft, handoff, target, sync, select, rollback;
};

static void charge(uint64_t *stamp, uint64_t *part)
{
    uint64_t now = now_ns();
    *part += now - *stamp;
    *stamp = now;
}

static void report_time(int run, const struct decode_time *p, uint64_t total)
{
    uint64_t used = p->lookup + p->inject + p->draft + p->handoff +
                    p->target + p->sync + p->select + p->rollback;
    printf("[Q4-TIME] run=%d lookup=%" PRIu64 " inject=%" PRIu64 " draft=%" PRIu64
           " handoff=%" PRIu64 " target=%" PRIu64 " sync=%" PRIu64
           " select=%" PRIu64 " rollback=%" PRIu64 " other=%" PRIu64 "\n",
           run, p->lookup, p->inject, p->draft, p->handoff, p->target,
           p->sync, p->select, p->rollback, total - used);
}
#define CHARGE(part) charge(&stamp, &times.part)
#else
#define CHARGE(part) ((void)0)
#endif

static int number(const char *s, int min, int max)
{
    char *end;
    long n = strtol(s, &end, 10);
    return end != s && !*end && n >= min && n <= max ? (int)n : -1;
}

static void diagnostic(enum ggml_log_level level, const char *message, void *data)
{
    (void)data;
    if (level == GGML_LOG_LEVEL_ERROR || level == GGML_LOG_LEVEL_WARN)
        fputs(message, stderr);
}

static void print_tokens(const llama_token *tokens, int n)
{
    for (int i = 0; i < n; ++i)
        printf("%s%d", i ? "," : "", tokens[i]);
}

static bool evaluate(struct llama_context *ctx, struct llama_batch_ext *batch,
                     const llama_token *input, int n, int start, bool all_logits)
{
    llama_batch_ext_clear(batch);
    for (int i = 0; i < n; ++i) {
        llama_pos pos = start + i;
        if (llama_batch_ext_add_token(batch, 0, input[i]) != i ||
            !llama_batch_ext_set_pos(batch, i, &pos) ||
            !llama_batch_ext_set_output_logits(batch, i, all_logits || i == n - 1))
            return false;
    }
#ifdef LORICA_Q4_SGEMM_WRAP
    atomic_store_explicit(&verify_columns, all_logits && n > 1 ? n : 0, memory_order_relaxed);
#ifdef LORICA_Q4_GPU
#ifdef LORICA_Q4_EXTENDED
    const char *force = !all_logits && n > 1 ? getenv("GGML_CPU_TILED_MM_FORCE") : NULL;
    if (!all_logits && n > 1 && (!force || atoi(force) != 1))
        lorica_expert_prefill(n);
    else
#endif
        lorica_expert_window(all_logits && n > 1 ? n : 0);
#endif
#endif
    return llama_process(ctx, LLAMA_PROCESS_TYPE_DECODE, batch) == 0;
}

static int greedy(struct llama_context *ctx, int row, int vocab_size)
{
    return greedy_token(llama_get_logits_ith(ctx, row), vocab_size);
}

#ifdef LORICA_Q4_DFLASH
#include "dflash-run.h"
#endif

struct drafter {
    bool neural, dflash;
    struct copy_model copy;
    union {
        struct learned_model lm;
        struct neural_model nn;
#ifdef LORICA_Q4_DFLASH
        struct dflash_model df;
#endif
    };
};

static bool learn_tokens(struct drafter *model, const struct llama_vocab *vocab,
                         const llama_token *tokens, int n, struct neural_data *data)
{
    for (int i = 0; i < n; ++i) {
        char piece[1024];
        int len = llama_token_to_piece(vocab, tokens[i], piece, sizeof(piece), 0, true);
        if (len <= 0)
            return false;
        uint8_t shape = token_shape(piece, len);
        if (!(model->neural ? neural_observe(&model->nn, tokens[i], shape, data)
                           : learned_observe(&model->lm, tokens[i], shape)))
            return false;
    }
    return true;
}

/* Independent training documents for common prose, inventory and record
 * formats. Never train on benchmark results or another request's history. */
static bool fit_model(struct drafter *model, const struct llama_vocab *vocab)
{
    static const char *const documents[] = {
        "Save a copy before closing your project. When you reopen it, select a recent file.",
        "Choose a name for your folder. Select a drive, check free space, then press Enter.",
        "Printing takes a moment. Check paper levels and replace ink if necessary.",
        "A small light above each switch indicates whether power has been connected.",
        "Hold down Shift and select several entries. Drag them to a new location.",
        "Inputs: Mouse, Keyboard, Touch, Pen, Camera, Audio, Screen, Network, Remote, Gamepad.",
        "Colors: Blue, Pink, Red, Green, Gray, Brown, Black, Gold, Orange, Silver, White.",
        "Tools: Open, Save, Copy, Cut, Paste, Find, Print, Close, Help, Settings.",
        "Modes: Auto, Manual, Active, Sleep, Offline, Ready, Busy, Idle, Locked, Hidden.",
        "Files: Music, Video, Images, Notes, Books, Games, Downloads, Documents, Projects.",
        "Cable labels: R, G, B, X, Y, Z, L, N, A, P, Q, S, T, U, V, W.",
        "width = 800\nheight = 600\ndepth = 16\nscale = 2\n",
        "alpha = 16\nbeta = 32\ngamma = 64\ndelta = 128\n",
        "{\"name\": \"queue\", \"mode\": \"fast\", \"source\": \"local\", \"state\": \"idle\"}",
        "{\"name\": \"screen\", \"mode\": \"auto\", \"source\": \"monitor\", \"state\": \"ready\"}",
    };
    /* Train the copy head separately on instructions, logs and short
     * dialogues with repeated and changing references. These documents
     * supply labels for spans, never output IDs for the vocabulary MLP. */
    static const char *const passages[] = {
        "The startup volume is Main. The startup volume can be changed in Settings.",
        "The first item is the adapter. The first item in the menu is always checked.",
        "The last entry in History is a link. The last entry in History contains the address.",
        "My favorite tool is Paint. My favorite tool can draw freehand lines.",
        "Two files have changed. Two files have changed since the last backup.",
        "The support contact is Dawn. The support contact can approve replacements.",
        "A temporary folder contains a backup. A temporary folder will appear on the desktop.",
        "The application window floats above the bar. The application window can be moved.",
        "A file manager lists the available volumes. A file manager also shows bookmarks.",
        "Your current project needs a name. Your current project has no unsaved changes.",
        "New tab opens a fresh session. New tab opens a blank page if no session is saved.",
        "Check the audio output before recording. Pick the audio output in Settings.",
        "Open the print dialog and select the print queue. The print dialog closes automatically.",
        "Select a file name to continue. Type a file name in the box.",
        "Open the color picker on the left. Drag the color picker onto the image.",
        "Select the current user on the right. Confirm the current user in the menu.",
        "Use the lock screen when away from your desk. Show the lock screen on idle.",
        "Read the release notes before installing. Find the release notes in Help.",
        "For a new project, select a new project template in the editor.",
        "Look in the control panel for details. Return to the control panel to change this later.",
        "Switch between Light and Dark. You can choose between Light and Dark at startup.",
        "Travel via Cedar Falls. Change trains in Cedar Falls before noon.",
        "Fly from Oak Ridge. The weather in Oak Ridge will be clear this evening.",
        "Contact River and Stone. The warehouse at River and Stone is closed.",
        "Choose either North or West. You can switch to either North or West later.",
        "Try using Soft and Smooth. Profiles include Soft and Smooth.",
        "Travel through River Grove. Road signs along River Grove are easy to read.",
        "Go past Wind Tunnel. Save the route past Wind Tunnel under a new name.",
        "The second field is optional. The second field is ignored in safe mode.",
        "The main cause of delay is traffic. The main cause of errors is human input.",
        "The size of each page is fixed. The size of each image can change.",
        "The location of a file is a path. The location of a folder is also a path.",
        "The number of open windows is shown here. The number of closed windows is unknown.",
        "The owner of a project may edit it. The owner of a document may move it.",
        "The hot drink is tea. The cold drink is juice.",
        "Automatic login is active. Manual login is also permitted.",
        "Make sure the paper tray is full and the toner tray is empty.",
        "Every garden contains flowers. This garden contains vegetables as well.",
        "If the master switch is off, the backup switch is active.",
        "Each worker receives a message. Only one worker receives the final task.",
        "The return address can be omitted. Our official address can be found here.",
        "Green lights indicate activity. Three lights indicate a full charge.",
        "One volume is near capacity. Another volume is nearly empty.",
        "One message was deleted. The other message was archived.",
        "Bring an extra cable. Attach that cable to the second port.",
        "A large box is empty. The small box is full.",
        "My first task was a build. The second task was a test.",
        "One station has a printer. Another station has a scanner.",
        "The left switch controls sound. The right switch controls brightness.",
        "This key opens the launcher. That key opens the calendar.",
        "Insert the card into the slot. Place a lid over the slot and push down.",
        "Before you begin, close all windows and save your work. Then open a new window.",
        "Hold the button while you drag the cursor. Release the button to finish.",
        "Print a copy on the office printer and a label on the machine by the door.",
        "Can you see the icon on the screen? If you can see it, tap it to switch apps.",
        "To start a job, press Enter. To cancel a job, press Escape.",
        "Start a timer and wait for a sound. Use a different sound for another timer.",
        "First select the source and then select the destination. Verify both entries.",
        "Read the input from a file and write the output to a second file.",
        "We can move the image with a mouse or resize the window with a shortcut.",
        "Each sample uses one row. Each row contains a name, a value and a unit.",
        "Create a new profile and choose a folder for its files. Give it a short name.",
        "The menu opens at the top of the display. The panel appears at the bottom.",
        "Drag to select a line. Click to place the caret. Press a key to insert text.",
        "The first step is to close the app. The second step is to remove the device.",
    };
    uint64_t start = now_ns();
    struct neural_data data = {0};
    for (size_t i = 0; i < sizeof(documents) / sizeof(documents[0]); ++i) {
        llama_token tokens[128];
        int n = llama_tokenize(vocab, documents[i], (int)strlen(documents[i]), tokens, 128, false, false);
        if (model->neural)
            model->nn.context = 0;
        else
            model->lm.context = 0;
        if (n <= 0 || !learn_tokens(model, vocab, tokens, n, &data))
            return false;
    }
    if (model->neural) {
        if (!neural_fit(&model->nn, &data))
            return false;
        struct copy_data samples = {0};
        for (size_t i = 0; i < sizeof(passages) / sizeof(passages[0]); ++i) {
            llama_token ids[128];
            struct spec_word words[128];
            int n = llama_tokenize(vocab, passages[i], (int)strlen(passages[i]), ids, 128, false, false);
            if (n <= 0)
                return false;
            for (int j = 0; j < n; ++j) {
                char piece[1024];
                int len = llama_token_to_piece(vocab, ids[j], piece, sizeof(piece), 0, true);
                words[j] = spec_word(piece, len);
            }
            if (!copy_collect(&samples, ids, words, n))
                return false;
        }
        if (!copy_fit(&model->copy, &samples))
            return false;
        printf("[POINTER] examples=%d positive=%d hidden=%d span=%d\n",
               samples.count, samples.positive, COPY_HIDDEN, COPY_SPAN);
        printf("[NEURAL] fit_tokens=%d rows=%d hidden=%d epochs=%d fit_ns=%" PRIu64 "\n",
               model->nn.tokens, model->nn.labels, NN_HIDDEN, NN_EPOCHS, now_ns() - start);
    } else {
        model->lm.context = 0;
        printf("[LEARN] fit_tokens=%d rows=%d fit_ns=%" PRIu64 "\n",
               model->lm.tokens, model->lm.used, now_ns() - start);
    }
    return true;
}

/* A call may return more than one prediction. Report its latency separately
 * from throughput, using only the decode calls after the first token. */
static void report_calls(int run, uint64_t *durations, int n)
{
    for (int i = 1; i < n; ++i) {
        uint64_t t = durations[i];
        int j = i;
        while (j && t < durations[j - 1]) {
            durations[j] = durations[j - 1];
            --j;
        }
        durations[j] = t;
    }
    uint64_t median = durations[(n - 1) / 2];
    median += (durations[n / 2] - median) / 2;
    printf("[STEP] run=%d calls=%d min_ns=%" PRIu64 " median_ns=%" PRIu64 " max_ns=%" PRIu64 "\n",
           run, n, durations[0], median, durations[n - 1]);
}

static bool run_prompt(struct llama_model *model, const char *prompt, int steps,
                       int threads, int rounds, int window, int gpu, llama_token *result,
                       const struct drafter *prior)
{
    bool ok = false;
    bool profile = result != NULL;
    const struct llama_vocab *vocab = llama_model_get_vocab(model);
    int vocab_size = llama_vocab_n_tokens(vocab);
    struct llama_context *ctx = NULL;
    ggml_threadpool_t pool = NULL;
    struct llama_batch_ext *batch = NULL;
    bool use_df = prior && prior->dflash;
#ifdef LORICA_Q4_DFLASH
    struct dflash_run dr = {0};
#endif
    struct drafter *live = prior && !use_df ? malloc(sizeof(*live)) : NULL;
    REQUIRE(!prior || use_df || live, "request draft model");
    llama_token input[BATCH + MAX_STEPS], reference[MAX_STEPS];
    int n = llama_tokenize(vocab, prompt, (int)strlen(prompt), input, BATCH, true, false);
    REQUIRE(n > 0 && n <= BATCH, "expected 1..64 prompt tokens");
    llama_token *output = input + n;
    printf("[Q4] prompt n=%d ids=", n);
    print_tokens(input, n);
    putchar('\n');

    struct llama_context_params cp = llama_context_default_params();
    int capacity = spec_window(n, steps, window, prior != NULL);
    cp.n_ctx = CONTEXT;
    cp.n_seq_max = 1;
    cp.n_batch = cp.n_ubatch = BATCH;
    cp.n_rs_seq = capacity;
    cp.n_outputs_max = cp.n_outputs_max_per_seq = capacity + 1;
    cp.n_threads = cp.n_threads_batch = threads;
    cp.op_offload = cp.offload_kqv = false;
    if (gpu & GPU_ATTN)
        cp.flash_attn_type = LLAMA_FLASH_ATTN_TYPE_ENABLED;
    cp.no_perf = true;
    ctx = llama_init_from_model(model, cp);
    REQUIRE(ctx && llama_n_ctx(ctx) == CONTEXT && llama_n_batch(ctx) == BATCH &&
            llama_n_ubatch(ctx) == BATCH && llama_n_threads(ctx) == threads &&
            llama_n_threads_batch(ctx) == threads, "context or thread settings");
    REQUIRE(llama_n_rs_seq(ctx) == (unsigned)capacity, "recurrent rollback unsupported");
    /* The draft and target graphs run in sequence. Without an attached
     * pool GGML starts and joins a fresh set of workers on every graph. */
    struct ggml_threadpool_params tp = ggml_threadpool_params_default(threads);
    pool = ggml_threadpool_new(&tp);
    REQUIRE(pool, "CPU worker pool");
    llama_attach_threadpool(ctx, pool, NULL);
    batch = llama_batch_ext_init(ctx);
    llama_memory_t mem = llama_get_memory(ctx);
    REQUIRE(batch && mem, "batch or state");
#ifdef LORICA_Q4_DFLASH
    if (use_df) {
        REQUIRE(dflash_init(&dr, &prior->df, ctx, cp), "DFlash context or feature tap");
        llama_attach_threadpool(dr.ctx, pool, NULL);
    }
#endif
    printf("[Q4] cpu threads=%d context=%d batch=%d steps=%d rounds=%d\n",
           threads, CONTEXT, BATCH, steps, rounds);

    for (int r = 0; r < rounds; ++r) {
        char piece[1024];
        struct spec_word words[BATCH + MAX_STEPS];
        int described = 0;
        int calls = 0, proposed = 0, accepted = 0, rollbacks = 0;
        int copy_proposed = 0, copy_accepted = 0, copy_rollbacks = 0;
        int lm_proposed = 0, lm_accepted = 0, lm_rollbacks = 0, observed = 0;
        uint64_t durations[MAX_STEPS];
        uint64_t start = now_ns();
#ifdef LORICA_Q4_GPU
        if (gpu & GPU_ATTN)
            REQUIRE(lorica_attn_reset(), "GPU recurrent reset");
#endif
        /* Repeated requests in this single-sequence context need a logical
         * reset. The pinned graph explicitly zeros the initial recurrent
         * state and attention masks invalidated cells. Each run still
         * evaluates its whole prompt from position zero. */
        llama_memory_clear(mem, r == 0);
#ifdef LORICA_Q4_DFLASH
        if (use_df) {
            llama_memory_clear(dr.memory, r == 0);
            dr.committed = 0;
        }
#endif
        REQUIRE(llama_memory_seq_pos_max(mem, 0) == -1, "state reset");
        REQUIRE(evaluate(ctx, batch, input, n, 0, false), "prompt decode");
        output[0] = greedy(ctx, -1, vocab_size);
        REQUIRE(output[0] >= 0, "prompt evaluation");
        int bytes = llama_token_to_piece(vocab, output[0], piece, sizeof(piece), 0, true);
        REQUIRE(bytes > 0, "first piece");
        uint64_t first = now_ns(), tick = first;
#ifdef LORICA_Q4_PROFILE
        struct decode_time times = {0};
        uint64_t stamp = first;
#endif
        if (live)
            *live = *prior;
        for (int i = 1; i < steps;) {
            /* Feed the last confirmed token plus a draft in a single ubatch,
             * leaving room for the target's correction or bonus token. */
            int limit = steps - i - 1 < capacity ? steps - i - 1 : capacity;
            int k = limit ? spec_draft(input, n + i, output + i, limit) : 0;
            if (!use_df && limit && !k) {
                while (described < n + i) {
                    int len = llama_token_to_piece(vocab, input[described], piece, sizeof(piece), 0, true);
                    words[described++] = spec_word(piece, len);
                }
                k = spec_phrase(input, words, n, n + i, output + i, limit);
            }
            bool from_lm = prior && limit && !k;
            if (from_lm && live && live->neural)
                k = copy_predict(&live->copy, input, words, n + i, output + i, limit);
            bool from_copy = k && from_lm;
            if (from_lm && live && !k) {
                /* Update lazily from the confirmed prefix. Dropped guesses
                 * are never visible here, even after a partial match. */
                REQUIRE(learn_tokens(live, vocab, input + observed, n + i - observed, NULL), "learn prefix");
                observed = n + i;
                k = live->neural ? neural_predict(&live->nn, output + i, limit)
                                 : learned_predict(&live->lm, output + i, limit);
                REQUIRE(k >= 0, "draft prediction");
            }
            int pos = n + i - 1;
            CHARGE(lookup);
#ifdef LORICA_Q4_DFLASH
            if (use_df && limit) {
#ifdef LORICA_Q4_SGEMM_WRAP
                atomic_store_explicit(&verify_columns, 0, memory_order_relaxed);
#endif
#ifdef LORICA_Q4_GPU
                lorica_expert_window(0);
#endif
                REQUIRE(dflash_commit(&dr, pos), "DFlash feature injection");
                CHARGE(inject);
                if (from_lm) {
                    k = dflash_predict(&dr, &prior->df, output[i-1], limit, output+i);
                    REQUIRE(k >= 0, "DFlash mask decode or selector");
                    CHARGE(draft);
                }
            }
#endif
#ifdef LORICA_Q4_GPU
            bool resident = gpu & GPU_ATTN;
#ifndef LORICA_Q4_BATCH_ATTN
            if (resident && k) {
                REQUIRE(lorica_attn_flush(), "GPU recurrent handoff");
                resident = false;
            }
#endif
            if (resident)
                REQUIRE(lorica_attn_begin(), "GPU recurrent begin");
            CHARGE(handoff);
#endif
            REQUIRE(evaluate(ctx, batch, output + i - 1, k + 1, pos, true), "token decode");
            CHARGE(target);
#ifdef LORICA_Q4_GPU
            if (resident) {
                /* The logits accessor normally waits for graph completion.
                 * The recurrent commit must see all worker updates first. */
                llama_synchronize(ctx);
                REQUIRE(lorica_attn_end(), "GPU recurrent commit");
                CHARGE(sync);
            }
#endif
            ++calls;
            proposed += k;
            int keep = 0;
            for (;;) {
                int token = greedy(ctx, keep, vocab_size);
                REQUIRE(token >= 0, "token evaluation");
                if (keep == k || token != output[i + keep]) {
                    output[i + keep] = token;
                    break;
                }
                ++keep;
            }
            CHARGE(select);
            if (keep != k) {
                /* Drop all inputs from the first wrong guess onward. Qwen4
                 * needs both KV truncation and recurrent-state rollback. */
                REQUIRE(llama_memory_seq_rm(mem, 0, pos + keep + 1, -1) &&
                        llama_memory_seq_pos_max(mem, 0) == pos + keep, "draft rollback");
                ++rollbacks;
                CHARGE(rollback);
            }
            accepted += keep;
            if (from_lm) {
                lm_proposed += k;
                lm_accepted += keep;
                lm_rollbacks += keep != k;
            }
            if (from_copy) {
                copy_proposed += k;
                copy_accepted += keep;
                copy_rollbacks += keep != k;
            }
            i += keep + 1;
            if (profile) {
                uint64_t t = now_ns();
                durations[calls - 1] = t - tick;
                tick = t;
#ifdef LORICA_Q4_PROFILE
                stamp = tick;
#endif
            }
        }
        uint64_t end = profile || steps == 1 ? tick : now_ns();
        REQUIRE(first > start && (steps == 1 || end > first), "invalid clock");
        REQUIRE(llama_memory_seq_pos_max(mem, 0) == n + steps - 2, "short context");
        if (profile && calls)
            report_calls(r, durations, calls);
#ifdef LORICA_Q4_PROFILE
        if (profile)
            report_time(r, &times, end - first);
#endif
        if (window)
            printf("[SPEC] run=%d window=%d calls=%d proposed=%d accepted=%d rollbacks=%d\n",
                   r, window, calls, proposed, accepted, rollbacks);
        if (prior && prior->neural)
            printf("[POINTER] run=%d proposed=%d accepted=%d rollbacks=%d\n",
                   r, copy_proposed, copy_accepted, copy_rollbacks);
        if (prior)
            printf("[%s] run=%d proposed=%d accepted=%d rollbacks=%d\n",
                   use_df ? "DFLASH" : prior->neural ? "NEURAL" : "LEARN",
                   r, lm_proposed, lm_accepted, lm_rollbacks);
        printf("[Q4] run=%d first_ns=%" PRIu64 " rest_ns=%" PRIu64 " ids=",
               r, first - start, end - first);
        print_tokens(output, steps);
        putchar('\n');
        printf("[Q4] text=");
        for (int i = 0; i < steps; ++i) {
            bytes = llama_token_to_piece(vocab, output[i], piece, sizeof(piece), 0, true);
            REQUIRE(bytes > 0, "output piece");
            for (int j = 0; j < bytes; ++j) {
                unsigned char c = (unsigned char)piece[j];
                if (c < 32 || c == 127 || c == '\\')
                    printf("\\x%02x", (unsigned)c);
                else
                    putchar(c);
            }
        }
        putchar('\n');
        if (r == 0) {
            memcpy(reference, output, steps * sizeof(*output));
            if (result)
                memcpy(result, output, steps * sizeof(*output));
        } else {
            REQUIRE(!memcmp(reference, output, steps * sizeof(*output)), "repeat changed");
        }
    }
    ok = true;
out:
#ifdef LORICA_Q4_GPU
    if ((gpu & GPU_ATTN) && !lorica_attn_reset()) {
        fputs("[Q4] FAIL GPU recurrent cleanup\n", stderr);
        ok = false;
    }
#endif
#ifdef LORICA_Q4_DFLASH
    if (dr.batch) llama_batch_ext_free(dr.batch);
    if (dr.ctx) llama_free(dr.ctx);
#endif
    free(live);
    if (batch) llama_batch_ext_free(batch);
    if (ctx) llama_free(ctx);
    if (pool) ggml_threadpool_free(pool);
    return ok;
}

static const struct {
    const char *name;
    const char *prompt;
    int steps;
} cases[] = {
    { "capital", "The capital of France is", 6 },
    { "planets", "The planets of the solar system, in order from the Sun, are", 64 },
    { "weekdays", "Monday, Tuesday, Wednesday, Thursday, Friday, Saturday, Sunday. "
                  "Monday, Tuesday, Wednesday, Thursday, Friday, Saturday, Sunday. Monday,", 64 },
};

static bool run_suite(struct llama_model *model, int threads, int rounds, int window, int gpu,
                      const struct drafter *prior)
{
    bool ok = true;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        llama_token plain[MAX_STEPS], draft[MAX_STEPS];
        int steps = cases[i].steps;
        for (int pass = 0; pass <= (window != 0); ++pass) {
            int w = pass ? window : 0;
            printf("[SUITE] case=%s window=%d gpu=%d\n", cases[i].name, w, gpu);
            if (!run_prompt(model, cases[i].prompt, steps, threads, rounds, w, gpu,
                            pass ? draft : plain, pass ? prior : NULL))
                return false;
        }
        if (window) {
            int j = 0;
            while (j < steps && plain[j] == draft[j])
                ++j;
            printf("[SUITE] case=%s matched=%d/%d\n", cases[i].name, j, steps);
            if (j != steps)
                ok = false;
        }
    }
    return ok;
}

int main(int argc, char **argv)
{
    const char *path = argc > 1 ? argv[1] : "/model.gguf";
    bool suite = argc > 2 && !strcmp(argv[2], "suite");
    const char *prompt = argc > 2 ? argv[2] : cases[0].prompt;
    /* The guest service launcher passes simple words. Read one line on
     * stdin to preserve spaces in a supplied prompt. */
    char line[4096];
    if (argc > 2 && !strcmp(prompt, "-")) {
        if (!fgets(line, sizeof line, stdin) || (!strchr(line, '\n') && !feof(stdin))) {
            fputs("missing or oversized prompt line\n", stderr);
            return 2;
        }
        line[strcspn(line, "\r\n")] = '\0';
        prompt = line;
    }
    int steps = !suite && argc > 3 ? number(argv[3], 1, MAX_STEPS) : 6;
    int t = suite ? 3 : 4;
    int threads = argc > t ? number(argv[t], 1, 64) : 4;
    int rounds = argc > t + 1 ? number(argv[t + 1], 1, 100) : (suite ? 4 : 6);
    int window = argc > t + 2 ? number(argv[t + 2], 0, MAX_DRAFT) : (suite ? MAX_DRAFT : 0);
    int gpu = argc > t + 3 ? number(argv[t + 3], 0, 3) : 0;
    bool learned = argc > t + 4 && !strcmp(argv[t + 4], "learned");
    bool neural = argc > t + 4 && !strcmp(argv[t + 4], "neural");
    bool dflash = argc > t + 4 && !strcmp(argv[t + 4], "dflash2");
    if ((dflash ? argc != t + 6 || !*argv[t + 5] : argc > t + 5) ||
        (argc > t + 4 && (!(learned || neural || dflash) || !window)) ||
        !*path || !*prompt || strlen(prompt) > INT32_MAX ||
        steps < 0 || threads < 0 || rounds < 0 || window < 0 || gpu < 0) {
        fputs("usage: runner [MODEL [PROMPT|- [STEPS [THREADS [ROUNDS [DRAFT [GPU [learned|neural|dflash2 PATH]]]]]]]]\n"
              "       runner MODEL suite [THREADS [ROUNDS [DRAFT [GPU [learned|neural|dflash2 PATH]]]]]\n"
              "DRAFT: 0 for greedy or 1..8 prompt-lookup proposals per batch\n"
              "GPU: 0 for CPU, 1 for experts, 2 for attention, 3 for both\n", stderr);
        return 2;
    }
#ifndef LORICA_Q4_DFLASH
    if (dflash) {
        fputs("DFlash2 mode requires a companion-enabled build\n", stderr);
        return 2;
    }
#endif
#ifndef LORICA_Q4_GPU
    if (gpu) {
        fputs("GPU mode requires a LoricaOS GPU build\n", stderr);
        return 2;
    }
#endif
    int status = 1;
    struct llama_model *model = NULL;
    struct drafter *prior = NULL;
    setvbuf(stdout, NULL, _IOLBF, 0);
    puts("[Q4] start");
    llama_log_set(diagnostic, NULL);
    llama_backend_init();
#ifdef LORICA_Q4_GPU
    if (gpu & GPU_EXPERTS)
        REQUIRE(lorica_expert_init(), "GPU expert initialization");
    if (gpu & GPU_ATTN)
        REQUIRE(lorica_attn_init(), "GPU attention numerical test");
#endif
    ggml_backend_dev_t cpu_only[] = { NULL };
    struct llama_model_params mp = llama_model_default_params();
    mp.devices = cpu_only;
    mp.n_gpu_layers = 0;
    mp.load_mode = LLAMA_LOAD_MODE_MMAP;
    mp.lazy_mode = LLAMA_LAZY_MODE_AUTO;
    mp.use_extra_bufts = false;
    REQUIRE(llama_supports_mmap(), "mmap unavailable");
    uint64_t load = now_ns();
    model = llama_model_load_from_file(path, mp);
    REQUIRE(model, "load model");
    uint64_t loaded = now_ns();
    const struct llama_vocab *vocab = llama_model_get_vocab(model);
    REQUIRE(vocab, "missing vocabulary");
    char arch[64];
    int len = llama_model_meta_val_str(model, "general.architecture", arch, sizeof(arch));
    REQUIRE(len > 0 && (size_t)len < sizeof(arch), "architecture");
    printf("[Q4] model=%s layers=%d vocab=%d bytes=%" PRIu64 " load_ns=%" PRIu64 "\n",
           arch, llama_model_n_layer(model), llama_vocab_n_tokens(vocab), llama_model_size(model), loaded - load);
    if (learned || neural || dflash) {
        prior = calloc(1, sizeof(*prior));
        REQUIRE(prior, "draft allocation");
        prior->neural = neural;
        prior->dflash = dflash;
#ifdef LORICA_Q4_DFLASH
        if (dflash) {
            REQUIRE(dflash_load(&prior->df, argv[t + 5], mp, llama_vocab_n_tokens(vocab)),
                    "DFlash companion or metadata");
        } else
#endif
        {
            REQUIRE(fit_model(prior, vocab), "training draft model");
        }
    }
    if (suite)
        REQUIRE(run_suite(model, threads, rounds, window, gpu, prior), "benchmark suite");
    else
        REQUIRE(run_prompt(model, prompt, steps, threads, rounds, window, gpu, NULL, prior), "benchmark");
    status = 0;
out:
#ifdef LORICA_Q4_GPU
    if (gpu & GPU_ATTN)
        lorica_attn_stats();
    if (gpu & GPU_EXPERTS) {
        lorica_expert_stats();
        lorica_expert_shutdown();
    }
#endif
#ifdef LORICA_Q4_SGEMM_WRAP
    if (suite)
        printf("[Q8-CPU] vnni=%d groups=%" PRIu64 "\n", q8_vnni_available(),
               atomic_load_explicit(&vnni_groups, memory_order_relaxed));
#endif
#ifdef LORICA_Q4_DFLASH
    if (prior && prior->dflash && prior->df.net) llama_model_free(prior->df.net);
#endif
    free(prior);
    if (model) llama_model_free(model);
    llama_backend_free();
    puts(status ? "[Q4] FAIL teardown complete" : "[Q4] PASS");
    return status;
}
