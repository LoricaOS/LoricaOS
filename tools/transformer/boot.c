/* Real predictions first. Only then open the independent full-prefix logits. */
#define _POSIX_C_SOURCE 200809L
#include "model.h"
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define CHECK(cond) do { if (!(cond)) { \
    fprintf(stderr, "[STORY] FAIL line=%d %s\n", __LINE__, #cond); exit(1); \
} } while (0)

enum { CHECKED = 8, STEPS = 32 };
static const char *const backends[] = {"auto", "scalar", "avx2", "avx512"};

/* A stdio writev can split one telemetry line between two other services'
 * console messages. Submit each complete test record in one write. */
static void record(const char *format, ...) __attribute__((format(printf, 1, 2)));
static void record(const char *format, ...)
{
    char line[STEPS * 128 + 256];
    va_list ap;
    va_start(ap, format);
    int n = vsnprintf(line, sizeof(line), format, ap);
    va_end(ap);
    CHECK(n > 0 && (size_t)n < sizeof(line));
    CHECK(write(STDERR_FILENO, line, n) == n);
}

static uint64_t now(void)
{
    struct timespec ts;
    CHECK(!clock_gettime(CLOCK_MONOTONIC, &ts));
    return (uint64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

#ifdef STORY_REQUIRE_GPU
/* Repeat the same prompt with resident weights, a fresh sequence and no
 * host logits. Compare all winners after timing the GPU selection loop. */
static void select_again(lt_model *m, lc_pool *pool, story_gpu *gpu, const char *name,
                         const uint32_t *input, size_t n, const uint32_t expected[STEPS])
{
    lt_session *s = NULL;
    CHECK(!lt_session_create(&s, m, pool));
    story_gpu before = *gpu;
    CHECK(!story_gpu_enable(gpu, s, m));
    uint64_t begin = now();
    CHECK(!lt_prefill(s, input, n - 1));
    uint32_t ids[STEPS], token = input[n-1];
    uint64_t start = now(), first = 0;
    for (unsigned i = 0; i < STEPS; i++) {
        CHECK(!lt_step(s, token, NULL, &ids[i]));
        if (!i)
            first = now() - start;
        token = ids[i];
    }
    uint64_t elapsed = now() - start;
    CHECK(!memcmp(ids, expected, sizeof(ids)));
    CHECK(lt_position(s) == n - 1 + STEPS);
    CHECK(gpu->uploads == before.uploads && gpu->bytes == before.bytes);
    CHECK(gpu->selected - before.selected == STEPS);
    CHECK(gpu->calls - before.calls == STEPS * gpu->uploads);
    CHECK(gpu->prefill_rows - before.prefill_rows == n - 1);
    CHECK(gpu->prefill_batches - before.prefill_batches == (n - 2) / LT_PREFILL_ROWS + 1);
    CHECK(start > begin && elapsed > first && first);
    record("[STORY] %s matched=%u selected=%u prefill_ns=%llu first_ns=%llu total_ns=%llu\n",
           name, STEPS, gpu->selected - before.selected, (unsigned long long)(start-begin),
           (unsigned long long)first, (unsigned long long)elapsed);
    lt_session_destroy(s);
}
#endif

static void sample(lt_model *m, lc_pool *pool, story_gpu *gpu, const char *prompt, const char *name,
                   const char *oracle, const uint32_t *ids, size_t length)
{
    uint32_t input[LT_CONTEXT], generated[STEPS];
    size_t n;
    int chat = m->arch == LT_QWEN2;
    CHECK(!(chat ? lt_encode_chat(m, prompt, input, &n) : lt_encode(m, prompt, input, &n)));
    CHECK(n == length && !memcmp(input, ids, n * sizeof(*input)));

    lt_session *s = NULL;
    CHECK(!lt_session_create(&s, m, pool));
#ifdef STORY_REQUIRE_GPU
    story_gpu before = *gpu;
    CHECK(!story_gpu_enable(gpu, s, m));
#else
    (void)gpu;
#endif
    const size_t vocab = m->vocab;
    float (*scores)[vocab] = malloc((CHECKED + 1) * sizeof(*scores));
    CHECK(scores);
    uint32_t token = 0;
    uint64_t prefill = now();
    if (chat) {
        CHECK(!lt_prefill(s, input, n - 1));
    } else {
        for (size_t i = 0; i + 1 < n; i++)
            CHECK(!lt_step(s, input[i], scores[CHECKED], &token));
    }
    CHECK(lt_position(s) == n - 1);
    prefill = now() - prefill;
    token = input[n-1];
    size_t steps = 0;
    uint64_t start = now(), first = 0;
    while (steps < STEPS) {
        float *out = scores[steps < CHECKED ? steps : CHECKED];
        CHECK(!lt_step(s, token, out, &generated[steps]));
        if (!steps)
            first = now() - start;
        token = generated[steps++];
        /* Use equal-length Qwen workloads even when 1.5B finishes early.
         * Only render the actual response up to the first end marker. */
        if (!chat && token == m->eos)
            break;
    }
    uint64_t elapsed = now() - start;
    lt_session_destroy(s);
#ifdef STORY_REQUIRE_GPU
    unsigned projections = gpu->completed - before.completed;
    size_t scored = chat ? steps : n - 1 + steps;
    CHECK(projections == scored * (7*m->n_layers + 1));
    CHECK(before.uploads ? gpu->uploads == before.uploads : gpu->uploads > 0);
    CHECK(gpu->calls - before.calls == scored * gpu->uploads);
    char extra[40] = "", batch[64] = "";
    if (chat) {
        unsigned rows = gpu->prefill_rows - before.prefill_rows;
        unsigned batches = gpu->prefill_batches - before.prefill_batches;
        CHECK(rows == n - 1 && batches == (rows + LT_PREFILL_ROWS - 1) / LT_PREFILL_ROWS);
        snprintf(batch, sizeof(batch), " batches=%u rows=%u", batches, rows);
    }
    if (chat)
        snprintf(extra, sizeof(extra), " q8=%u", gpu->formats[STORY_Q8] - before.formats[STORY_Q8]);
    record("[STORY] %s GPU projections=%u launches=%u q4=%u fp32=%u "
                    "q4k=%u q6k=%u%s uploads=%u bytes=%zu%s\n",
            name, projections, gpu->calls - before.calls,
            gpu->formats[STORY_Q4] - before.formats[STORY_Q4],
            gpu->formats[STORY_FP32] - before.formats[STORY_FP32],
            gpu->formats[STORY_Q4_K] - before.formats[STORY_Q4_K],
            gpu->formats[STORY_Q6_K] - before.formats[STORY_Q6_K], extra,
            gpu->uploads - before.uploads, gpu->bytes - before.bytes, batch);
#endif
    CHECK(steps >= CHECKED && elapsed > first && first > 0);

    if (chat) {
        CHECK(steps == STEPS && prefill > 0);
        char list[STEPS * 8 + 1];
        size_t end = 0;
        for (size_t i = 0; i < steps; ++i) {
            int len = snprintf(list + end, sizeof(list) - end, "%s%u", i ? "," : "", generated[i]);
            CHECK(len > 0 && (size_t)len < sizeof(list) - end);
            end += len;
        }
        record("[STORY] %s prefill=%zu prefill_ns=%llu tokens=%s\n",
                name, n - 1, (unsigned long long)prefill, list);
    }
    char text[STEPS * 128 + 1];
    size_t at = 0;
    for (size_t i = 0; i < steps; i++) {
        if (chat && (generated[i] == m->eos || generated[i] == m->bos))
            break;
        size_t bytes;
        CHECK(!lt_decode(m, generated[i], !i && n == 1, text + at, sizeof(text)-1-at, &bytes));
        at += bytes;
    }
    for (size_t i = 0; i < at; i++)
        if ((unsigned char)text[i] < 32 || text[i] == 127)
            text[i] = ' ';
    text[at] = '\0';
    record("[STORY] %s first=%u steps=%zu first_ns=%llu total_ns=%llu\n",
            name, generated[0], steps, (unsigned long long)first, (unsigned long long)elapsed);
    record("[STORY] %s text=%s%s\n", name, chat ? "" : prompt, text);

    /* Each step must agree over the entire vocabulary, including the winner.
     * An oversized, truncated or non-finite oracle is not a passing check. */
    FILE *file = fopen(oracle, "rb");
    CHECK(file);
    float peak = 0;
    float *ref = scores[CHECKED];
    for (size_t i = 0; i < CHECKED; i++) {
        CHECK(fread(ref, sizeof(float), vocab, file) == vocab);
        uint32_t best = 0;
        for (uint32_t j = 0; j < vocab; j++) {
            float delta = fabsf(scores[i][j] - ref[j]);
            if (!(delta <= 0.0002f)) {
                fprintf(stderr, "[STORY] FAIL %s step=%zu index=%u actual=%.8f expected=%.8f\n",
                        name, i, j, scores[i][j], ref[j]);
                exit(1);
            }
            if (delta > peak)
                peak = delta;
            if (ref[j] > ref[best])
                best = j;
        }
        CHECK(generated[i] == best);
    }
    CHECK(fgetc(file) == EOF && !ferror(file));
    CHECK(!fclose(file));
    record("[STORY] %s verified=%u max_abs=%.9f ids=%u,%u,%u,%u,%u,%u,%u,%u\n",
            name, CHECKED * m->vocab, peak, generated[0], generated[1], generated[2],
            generated[3], generated[4], generated[5], generated[6], generated[7]);
    free(scores);
#ifdef STORY_REQUIRE_GPU
    if (chat)
        select_again(m, pool, gpu, name, input, n, generated);
#endif
}

int main(int argc, char **argv)
{
    const char *dir = argc == 2 ? argv[1] : "/usr/share/story";
    CHECK(argc <= 2);
    CHECK(!chdir(dir));
    lt_model *m;
    int err = story_load(&m, "model.gguf");
    if (err) {
        fprintf(stderr, "[STORY] FAIL model load %s\n", strerror(err));
        return 1;
    }
    lc_pool *pool;
    CHECK(!lc_pool_create(&pool, 4, LC_AUTO));
    record("[STORY] layers=%d heads=%d vocab=%d backend=%s threads=4\n",
            m->n_layers, m->heads, m->vocab, backends[lc_pool_backend(pool)]);
    const uint32_t bos[] = {1}, girl[] = {1, 450, 2217, 7826};
    story_gpu gpu = {0};
    if (m->arch == LT_QWEN2) {
        /* Compare the full prompt including roles against the model tokenizer. */
        const uint32_t primes[] = {
            151644, 8948, 198, 2610, 525, 1207, 16948, 11, 3465, 553, 54364, 14817,
            13, 1446, 525, 264, 10950, 17847, 13, 151645, 198, 151644, 872, 198,
            852, 279, 1156, 4236, 10250, 5109, 13, 151645, 198, 151644, 77091, 198
        };
        const uint32_t ice[] = {
            151644, 8948, 198, 2610, 525, 1207, 16948, 11, 3465, 553, 54364, 14817,
            13, 1446, 525, 264, 10950, 17847, 13, 151645, 198, 151644, 872, 198,
            641, 825, 11652, 11, 3170, 1558, 9853, 2224, 389, 3015, 30,
            151645, 198, 151644, 77091, 198
        };
        sample(m, pool, &gpu, "List the first five prime numbers.", "primes",
               "first.f32", primes, sizeof(primes)/sizeof(*primes));
        sample(m, pool, &gpu, "In one sentence, why does ice float on water?", "ice",
               "second.f32", ice, sizeof(ice)/sizeof(*ice));
    } else {
        sample(m, pool, &gpu, "", "bos", "first.f32", bos, 1);
        sample(m, pool, &gpu, "The little girl", "girl", "second.f32", girl, 4);
    }
#ifdef STORY_REQUIRE_GPU
    CHECK(!story_gpu_destroy(&gpu));
#endif
    lc_pool_destroy(pool);
    story_free(m);
    record("[STORY] PASS\n");
    return 0;
}
