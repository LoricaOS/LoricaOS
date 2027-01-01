/* Host-only syscall stand-in. Run the real GPU adapter and transformer over
 * mixed synthetic weights. Check every tile against the original GGML rows. */
#include "model.h"

#include <errno.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr, "GPU projection test line %d: %s\n", __LINE__, #x); exit(1); \
} } while (0)

/* Non-square matrices force split FP32 calls in both directions, with
 * 768-wide vocabulary weights leaving a shorter final tile. */
enum { DIM = 768, FF = 1376, LAYERS = 2, PROJECTIONS = LAYERS * 7 + 1 };
static struct matrix {
    lt_matrix w;
    size_t rows, cols;
} jobs[PROJECTIONS];
static lt_model model = {
    .dim = DIM, .ff = FF, .n_layers = LAYERS, .context = 2,
    .heads = 12, .kv_heads = 12, .head_dim = 64, .eps = 1e-5f,
    .vocab = LT_VOCAB, .rope_base = 10000,
};
static lc_pool *pool;
static lt_session *sim;
static unsigned created, uploaded_jobs, cursor, uploads, releases, formats[4], tokens;
static size_t offset, bytes;
static uint32_t last_handle = 0x12340000, sequence = 100;
static unsigned position;
static enum { NORMAL, BAD_UPLOAD, FAIL_TILE, FAIL_STEP, BAD_SEQUENCE, BAD_SELECTION, OVERRIDE, FAIL_RELEASE } mode;

/* Check syscall layout independently of the calling translation unit. */
struct story_step {
    uint32_t dim, ff, heads, layers, context, count;
    float eps;
    uint32_t arch;
    const uint32_t *handles;
    const float *norms[141];
};
static struct resident {
    void *data;
    size_t n, k;
    uint32_t handle, format;
} cache[512];

static lt_matrix matrix(unsigned type, size_t rows, size_t cols)
{
    size_t bytes = rows * lc_row_bytes(type, cols);
    size_t block = lc_row_bytes(type, type == LC_Q4_K || type == LC_Q6_K ? 256 : 32);
    CHECK(created < PROJECTIONS && block && bytes);
    uint8_t *w = malloc(bytes);
    CHECK(w);
    uint32_t state = created + 1;
    for (size_t i = 0; i < bytes; i++) {
        state = state * 1664525u + 1013904223u;
        w[i] = state >> 24;
    }
    for (size_t i = 0; i < bytes; i += block) {
        uint8_t *scale = w + i + (type == LC_Q6_K ? 208 : 0);
        scale[0] = 0;
        scale[1] = type == LC_Q4_0 ? 0x20 : type == LC_Q6_K ? 0x04 : 0x0c;
        if (type == LC_Q4_K)
            scale[2] = scale[3] = 0;
    }
    lt_matrix view = {w, type};
    jobs[created++] = (struct matrix){view, rows, cols};
    return view;
}

static int transfer(const void *data, size_t n, size_t k, uint64_t flags)
{
    uint32_t format = (uint32_t)flags, handle = (uint32_t)(flags >> 32);
    if (!data) {
        CHECK(!n && !k && !format && uploads && handle == cache[0].handle);
        if (mode == FAIL_RELEASE) {
            errno = EBUSY;
            return -1;
        }
        for (unsigned i = 0; i < uploads; i++)
            free(cache[i].data);
        lt_session_destroy(sim);
        sim = NULL;
        uploads = 0;
        releases++;
        return 0;
    }
    CHECK(!handle && uploaded_jobs < PROJECTIONS && uploads < 512);
    struct matrix job = jobs[uploaded_jobs];
    CHECK(k == job.cols && k <= 4096 && n && n <= 4096 && n <= job.rows - offset);
    CHECK(n % 16 == 0);
    CHECK(format == (job.w.type == LC_Q4_0 ? 0u : job.w.type == LC_Q4_K ? 2u :
                     job.w.type == LC_Q6_K ? 3u : 1u));
    size_t stride = lc_row_bytes(job.w.type, k);
    size_t row_bytes = format == 1 ? k * sizeof(float) : stride;
    CHECK(n * row_bytes <= (2u << 20));
    CHECK(n == job.rows - offset || n == 4096 || (n + 16)*row_bytes > (2u << 20));
    if (mode == BAD_UPLOAD)
        return 0;
    if (mode == FAIL_TILE && uploaded_jobs == PROJECTIONS - 1 && offset) {
        errno = ENOTSUP;
        return -1;
    }
    const uint8_t *src = job.w.data + offset * stride;
    if (format != 1) {
        CHECK(!memcmp(data, src, n * stride));
    } else {
        for (size_t j = 0; j < n; j++) {
            float row[FF];
            CHECK(!lc_dequantize(job.w.type, src + j*stride, row, k));
            for (size_t i = 0; i < k; i++)
                CHECK(((const float *)data)[i*n + j] == row[i]);
        }
    }
    struct resident *tile = &cache[uploads++];
    last_handle += 7;
    *tile = (struct resident){malloc(n*row_bytes), n, k, last_handle, format};
    CHECK(tile->data);
    memcpy(tile->data, data, n*row_bytes);
    bytes += n*row_bytes;
    ++formats[format];
    offset += n;
    if (offset == job.rows) {
        ++uploaded_jobs;
        offset = 0;
    }
    return tile->handle;
}

/* The simulated device uses only its own copies of uploaded matrix bytes. */
static int project(void *opaque, uint32_t type, const void *weights,
                   const float *x, float *out, size_t rows, size_t k)
{
    (void)opaque; (void)weights;
    size_t stride = lc_row_bytes(type, k);
    for (size_t first = 0; first < rows;) {
        CHECK(cursor < uploads);
        struct resident *tile = &cache[cursor++];
        CHECK(tile->k == k && k <= FF && tile->n <= rows - first);
        for (size_t j = 0; j < tile->n; j++) {
            float sum = 0;
            if (tile->format == 1) {
                const float *column = (const float *)tile->data + j;
                for (size_t i = 0; i < k; i++)
                    sum += x[i] * column[i*tile->n];
            } else {
                float row[FF];
                CHECK(!lc_dequantize(type, (const uint8_t *)tile->data + j*stride, row, k));
                for (size_t i = 0; i < k; i++) sum += x[i] * row[i];
            }
            out[first+j] = sum;
        }
        first += tile->n;
    }
    return 0;
}

static int step(const float *embedding, const float *rotation, float *out,
                const struct story_step *s, uint64_t pos, uint64_t seq)
{
    CHECK(embedding && rotation && out && uploaded_jobs == PROJECTIONS);
    if (!pos) {
        CHECK(!seq && s && s->count == uploads && s->handles);
        CHECK(s->dim == DIM && s->ff == FF && s->heads == model.heads);
        CHECK(s->layers == LAYERS && s->context == model.context && s->eps == model.eps);
        CHECK(!s->arch);
        for (unsigned i = 0; i < uploads; i++)
            CHECK(s->handles[i] == cache[i].handle);
        for (unsigned i = 0; i < LAYERS; i++) {
            CHECK(s->norms[2*i] == model.layers[i].attn_norm);
            CHECK(s->norms[2*i+1] == model.layers[i].ffn_norm);
        }
        CHECK(s->norms[2*LAYERS] == model.output_norm);
        lt_session_destroy(sim);
        CHECK(!lt_session_create(&sim, &model, pool));
        CHECK(!lt_session_set_projector(sim, project, NULL));
        position = 0;
        sequence += 11;
    } else {
        CHECK(!s && seq == sequence && pos == position);
        if (mode == BAD_SEQUENCE)
            return sequence + 1;
    }
    if (mode == FAIL_STEP) {
        errno = ENOTSUP;
        return -1;
    }
    /* Both synthetic prompts use token 0 then token 1. */
    float row[DIM];
    size_t stride = lc_row_bytes(model.embedding.type, DIM);
    CHECK(!lc_dequantize(model.embedding.type, model.embedding.data + pos*stride, row, DIM));
    CHECK(!memcmp(row, embedding, sizeof(row)));
    for (size_t i = 0; i < model.head_dim; i += 2) {
        float angle = pos / powf(10000.0f, (float)i / model.head_dim);
        CHECK(fabsf(rotation[i] - cosf(angle)) < 1e-6f);
        CHECK(fabsf(rotation[i+1] - sinf(angle)) < 1e-6f);
    }
    cursor = 0;
    uint32_t winner;
    CHECK(!lt_step(sim, (uint32_t)pos, out, &winner));
    CHECK(cursor == uploads);
    if (mode == OVERRIDE)
        out[123] = 1e30f;
    tokens++;
    position++;
    return sequence;
}

/* Exercise both published Qwen wire shapes without downloading weights.
 * The synthetic packed windows overlap deliberately. Their distinct bases
 * expose any reordering. Tile limits below are independent of the adapter. */
static lt_model *qwen;
static uint32_t prompt[8192];
static uint32_t qwen_sequence;
static int qwen_upload(const void *data, size_t n, size_t k, uint64_t flags)
{
    if (!data) {
        CHECK(!n && !k && flags == (UINT64_C(101) << 32));
        uploads = 0;
        releases++;
        return 0;
    }
    int large = qwen->n_layers == 28;
    unsigned body = 7 * qwen->n_layers;
    CHECK(uploaded_jobs <= body);
    size_t rows, stride, limit;
    const uint8_t *src;
    if (uploaded_jobs == body) {
        rows = 151936;
        stride = large ? 1260 : 952;
        limit = large ? 1664 : (LT_PREFILL_ROWS == 512 ? 2176 : 2192);
        CHECK(k == qwen->dim && flags == (large ? 3u : 4u));
        src = qwen->output.data;
    } else {
        unsigned op = uploaded_jobs % 7;
        rows = (op == 1 || op == 2) ? 2*qwen->head_dim :
               (op == 4 || op == 5) ? qwen->ff : qwen->dim;
        CHECK(k == (op == 6 ? qwen->ff : qwen->dim) && !flags);
        stride = k/32*18;
        limit = large ? (op == 6 ? 416 : 2416) : (op == 6 ? 752 : 4096);
        src = qwen->embedding.data + 32*uploaded_jobs;
    }
    CHECK(n == (rows - offset > limit ? limit : rows - offset));
    CHECK(n*stride <= (2u << 20));
    /* The older Q8 tiles alternate between aligned and half-aligned
     * source offsets. The new layout must keep every tile contiguous. */
    size_t gap = LT_PREFILL_ROWS != 512 && flags == 4 ? (offset/2192 % 2)*128 : 0;
    CHECK((offset*stride) % 256 == gap);
    CHECK(data == src + offset*stride);
    offset += n;
    if (offset == rows) {
        offset = 0;
        uploaded_jobs++;
    }
    return 101 + uploads++;
}

static int qwen_step(const float *x, const float *rotation, float *out, uint32_t *winner,
                     uint64_t rows, const struct story_step *s, uint64_t pos, uint64_t seq)
{
    int large = qwen->n_layers == 28;
    CHECK(x && rotation && uploads == (large ? 540u : 310u));
    if (!pos) {
        position = 0;
        qwen_sequence += 29;
        CHECK(s && !seq && s->arch == (large ? 2u : 1u) && s->count == uploads);
        CHECK(s->dim == qwen->dim && s->ff == qwen->ff && s->heads == qwen->heads);
        CHECK(s->layers == qwen->n_layers && s->context == 8192 && s->eps == 1e-6f);
        for (unsigned i = 0; i < uploads; i++)
            CHECK(s->handles[i] == 101 + i);
        /* Independent byte offsets from the Aegis ABI for variants 1 and 2. */
        const float *const *biases = s->norms + (large ? 57 : 49);
        CHECK((const char *)biases - (const char *)s == (large ? 496 : 432));
        CHECK(biases[-1] == qwen->output_norm);
        for (unsigned i = 0; i < qwen->n_layers; i++) {
            const lt_layer *l = &qwen->layers[i];
            CHECK(s->norms[2*i] == l->attn_norm && s->norms[2*i+1] == l->ffn_norm);
            CHECK(biases[3*i] == l->q_bias && biases[3*i+1] == l->k_bias);
            CHECK(biases[3*i+2] == l->v_bias);
        }
    } else
        CHECK(!s && seq == qwen_sequence);
    CHECK(pos == position && rows && rows <= LT_PREFILL_ROWS && pos + rows <= 8192);
    size_t head = qwen->head_dim;
    for (size_t i = 0; i < rows; i++) {
        for (size_t j = 0; j < head; j += 2) {
            double angle = (pos+i) * pow(1e6, -(double)j/head);
            double tolerance = 2e-7*(1 + angle);
            CHECK(fabs(rotation[head*i+j] - cos(angle)) < tolerance);
            CHECK(fabs(rotation[head*i+j+1] - sin(angle)) < tolerance);
        }
    }
    if (mode == BAD_SEQUENCE)
        return qwen_sequence + 1;
    if (!out && !winner) {
        for (size_t i = 0; i < rows; i++) {
            float ref[1536];
            size_t dim = qwen->dim;
            const uint8_t *src = qwen->embedding.data + prompt[pos+i]*(dim/32)*18;
            CHECK(!lc_dequantize(LC_Q4_0, src, ref, dim));
            CHECK(!memcmp(ref, x + i*dim, dim*sizeof(float)));
        }
        if (mode == FAIL_STEP && pos == LT_PREFILL_ROWS) {
            errno = ENOTSUP;
            return -1;
        }
        position += rows;
        return qwen_sequence;
    }
    CHECK(rows == 1);
    if (winner) {
        if (mode == FAIL_STEP) {
            errno = EDOM;
            return -1;
        }
        if (mode == BAD_SELECTION) {
            *winner = qwen->vocab;
            return qwen_sequence;
        }
        *winner = pos ? 0 : LT_MAX_VOCAB - 1;
    } else {
        memset(out, 0, LT_MAX_VOCAB*sizeof(*out));
        out[LT_MAX_VOCAB-1] = 2;
    }
    position++;
    tokens++;
    return qwen_sequence;
}

static void check_qwen(int large)
{
    unsigned layers = large ? 28 : 24, dim = large ? 1536 : 896;
    unsigned tiles = large ? 540 : 310, projections = large ? 197 : 169;
    unsigned body = large ? 448 : 240;
    qwen = calloc(1, sizeof(*qwen));
    uint8_t *data = calloc(LT_MAX_VOCAB, large ? 1260 : 952);
    float (*vectors)[1536] = calloc(5*layers+1, sizeof(*vectors));
    float *out = malloc(LT_MAX_VOCAB * sizeof(float));
    CHECK(qwen && data && vectors && out && !uploads);
    tokens = releases = uploaded_jobs = offset = 0;
    qwen->vocab = LT_MAX_VOCAB;
    qwen->arch = LT_QWEN2;
    qwen->dim = dim;
    qwen->ff = large ? 8960 : 4864;
    qwen->n_layers = layers;
    qwen->heads = large ? 12 : 14;
    qwen->kv_heads = 2;
    qwen->head_dim = large ? 128 : 64;
    qwen->eps = 1e-6f;
    qwen->context = 8192;
    qwen->rope_base = 1e6f;
    qwen->embedding = (lt_matrix){data, LC_Q4_0};
    for (unsigned i = 0; i < 8192; i++) {
        prompt[i] = 1000 + i;
        uint8_t *row = data + prompt[i]*(dim/32)*18;
        row[1] = 0x3c; /* scale 1.0 */
        row[2] = (uint8_t)i;
        row[3] = (uint8_t)(i >> 8);
    }
    qwen->output = (lt_matrix){data, large ? LC_Q6_K : LC_Q8_0};
    qwen->output_norm = vectors[2*layers];
    for (unsigned i = 0; i < layers; i++) {
        lt_layer *l = &qwen->layers[i];
        lt_matrix *weights[] = {&l->q, &l->k, &l->v, &l->o, &l->gate, &l->up, &l->down};
        for (unsigned j = 0; j < 7; j++)
            *weights[j] = (lt_matrix){data + 32*(7*i+j), LC_Q4_0};
        l->attn_norm = vectors[2*i];
        l->ffn_norm = vectors[2*i+1];
        l->q_bias = vectors[2*layers+1+3*i];
        l->k_bias = vectors[2*layers+2+3*i];
        l->v_bias = vectors[2*layers+3+3*i];
    }
    lt_session *s;
    story_gpu gpu = {0};
    CHECK(!lc_pool_create(&pool, 1, LC_SCALAR));
    CHECK(!lt_session_create(&s, qwen, pool));
    CHECK(!story_gpu_enable(&gpu, s, qwen));
    uint32_t next;
    CHECK(!lt_step(s, 0, out, &next) && next == LT_MAX_VOCAB-1);
    CHECK(!lt_step(s, next, out, &next) && next == LT_MAX_VOCAB-1);
    CHECK(gpu.completed == 2*projections && gpu.calls == 2*tiles && gpu.uploads == tiles && tokens == 2);
    CHECK(gpu.formats[STORY_Q4] == 2*body);
    CHECK(gpu.formats[large ? STORY_Q6_K : STORY_Q8] == 2*(tiles-body));
    CHECK(gpu.bytes == (large ? 928424448u : 345920512u));
    lt_session_destroy(s);
    CHECK(!lt_session_create(&s, qwen, pool));
    CHECK(!story_gpu_enable(&gpu, s, qwen));
    enum { BATCH = LT_PREFILL_ROWS, PREFIX = 2 * BATCH + 1 };
    mode = FAIL_STEP;
    CHECK(lt_prefill(s, prompt, PREFIX) == ENOTSUP && lt_position(s) == BATCH);
    CHECK(gpu.prefill_batches == 1 && gpu.prefill_rows == BATCH && gpu.calls == 2*tiles);
    mode = NORMAL;
    CHECK(!lt_prefill(s, prompt+BATCH, BATCH+1) && lt_position(s) == PREFIX);
    CHECK(gpu.prefill_batches == 3 && gpu.prefill_rows == PREFIX && gpu.completed == 2*projections);
    CHECK(!lt_step(s, prompt[PREFIX], out, &next) && lt_position(s) == PREFIX+1);
    mode = BAD_SEQUENCE;
    CHECK(lt_prefill(s, prompt+PREFIX+1, 2) == EIO && lt_position(s) == PREFIX+1);
    CHECK(gpu.prefill_batches == 3 && gpu.prefill_rows == PREFIX && gpu.calls == 3*tiles);
    mode = NORMAL;
    CHECK(!lt_prefill(s, prompt+PREFIX+1, 2) && lt_position(s) == PREFIX+3);
    CHECK(!lt_step(s, prompt[PREFIX+3], out, &next) && lt_position(s) == PREFIX+4);
    CHECK(gpu.prefill_batches == 4 && gpu.prefill_rows == PREFIX+2 && gpu.uploads == tiles);
    CHECK(gpu.completed == 4*projections && gpu.calls == 4*tiles && tokens == 4);
    CHECK(gpu.formats[STORY_Q4] == 4*body && !gpu.selected);
    lt_session_destroy(s);

    /* Mix 530, 529 and 528 in one sequence. Failed selections cannot
     * advance history, publish a bad ID or count a completed step. */
    CHECK(!lt_session_create(&s, qwen, pool));
    CHECK(!story_gpu_enable(&gpu, s, qwen));
    CHECK(!lt_step(s, prompt[0], NULL, &next) && next == LT_MAX_VOCAB - 1);
    mode = FAIL_STEP;
    CHECK(lt_step(s, prompt[1], NULL, &next) == EDOM && next == LT_MAX_VOCAB - 1);
    mode = BAD_SELECTION;
    CHECK(lt_step(s, prompt[1], NULL, &next) == EIO && next == LT_MAX_VOCAB - 1);
    mode = BAD_SEQUENCE;
    CHECK(lt_step(s, prompt[1], NULL, &next) == EIO && next == LT_MAX_VOCAB - 1);
    CHECK(lt_position(s) == 1 && gpu.selected == 1 && gpu.calls == 5*tiles);
    mode = NORMAL;
    CHECK(!lt_prefill(s, prompt + 1, 8189) && lt_position(s) == 8190);
    CHECK(gpu.prefill_batches == 4 + 8192/BATCH && gpu.prefill_rows == PREFIX+2+8189);
    CHECK(!lt_step(s, prompt[8190], out, &next) && next == LT_MAX_VOCAB - 1);
    CHECK(!lt_step(s, prompt[8191], NULL, &next) && !next && lt_position(s) == 8192);
    CHECK(lt_step(s, 0, NULL, &next) == ENOSPC && !next);
    CHECK(lt_prefill(s, prompt, 1) == ENOSPC && lt_position(s) == 8192);
    CHECK(gpu.selected == 2 && gpu.uploads == tiles && tokens == 7);
    CHECK(gpu.completed == 7*projections && gpu.calls == 7*tiles);
    CHECK(gpu.formats[STORY_Q4] == 7*body);
    CHECK(gpu.formats[large ? STORY_Q6_K : STORY_Q8] == 7*(tiles-body));
    lt_session_destroy(s);

    /* Extend a single sequence through sizes 1..65, either head width's
     * 48 KiB rotation boundary, and the new 512-row batch boundary. */
    CHECK(!lt_session_create(&s, qwen, pool));
    CHECK(!story_gpu_enable(&gpu, s, qwen));
    const unsigned extra[] = {95, 96, 97, 191, 192, 193, 511, 512, 513};
    for (unsigned i = 0; i < 65 + sizeof(extra)/sizeof(extra[0]); i++) {
        unsigned n = i < 65 ? i + 1 : extra[i-65];
        unsigned before = gpu.prefill_batches, rows = gpu.prefill_rows;
        size_t pos = lt_position(s);
        CHECK(!lt_prefill(s, prompt + pos, n) && lt_position(s) == pos + n);
        CHECK(gpu.prefill_batches - before == (n + BATCH - 1) / BATCH);
        CHECK(gpu.prefill_rows - rows == n);
    }
    size_t pos = lt_position(s);
    unsigned before = gpu.prefill_batches;
    CHECK(!lt_prefill(s, prompt + pos, 8192 - pos) && lt_position(s) == 8192);
    CHECK(gpu.prefill_batches - before == (8192 - pos + BATCH - 1) / BATCH);
    CHECK(gpu.uploads == tiles && gpu.calls == 7*tiles && gpu.selected == 2);
    lt_session_destroy(s);
    CHECK(!story_gpu_destroy(&gpu) && releases == 1);
    lc_pool_destroy(pool);
    free(data);
    free(vectors);
    free(out);
    free(qwen);
    qwen = NULL;
}

#ifdef __APPLE__
int mock_projection(int number, ...)
#else
long mock_projection(long number, ...)
#endif
{
    va_list args;
    va_start(args, number);
    const float *x = va_arg(args, const float *);
    int result;
    if (number == 527) {
        const void *data = va_arg(args, const void *);
        float *out = va_arg(args, float *);
        size_t n = va_arg(args, size_t);
        size_t k = va_arg(args, size_t);
        uint64_t flags = va_arg(args, uint64_t);
        CHECK(!x && !out);
        result = qwen ? qwen_upload(data, n, k, flags) : transfer(data, n, k, flags);
    } else {
        CHECK(number == 528 || ((number == 529 || number == 530) && qwen));
        const float *rotation = va_arg(args, const float *);
        float *out = number == 528 ? va_arg(args, float *) : NULL;
        uint32_t *winner = number == 530 ? va_arg(args, uint32_t *) : NULL;
        uint64_t rows = number == 529 ? va_arg(args, uint64_t) : 1;
        CHECK(number == 529 || out || winner);
        const struct story_step *s = va_arg(args, const struct story_step *);
        uint64_t pos = va_arg(args, uint64_t);
        uint64_t seq = va_arg(args, uint64_t);
        result = qwen ? qwen_step(x, rotation, out, winner, rows, s, pos, seq) :
                        step(x, rotation, out, s, pos, seq);
    }
    va_end(args);
    return result;
}

static void check_counts(const story_gpu *gpu)
{
    CHECK(gpu->uploads == uploads && gpu->bytes == bytes);
    CHECK(gpu->completed == tokens * PROJECTIONS && gpu->calls == tokens * uploads);
    for (unsigned i = 0; i < 4; i++)
        CHECK(gpu->formats[i] == formats[i] * tokens);
}

static void check_output(unsigned type)
{
    created = uploaded_jobs = tokens = releases = offset = bytes = 0;
    memset(formats, 0, sizeof(formats));
    CHECK(!uploads);
    static float norm[2*LAYERS+1][DIM], expected[LT_VOCAB], got[LT_VOCAB];
    for (unsigned i = 0; i <= 2*LAYERS; i++)
        for (unsigned j = 0; j < DIM; j++)
            norm[i][j] = 1.0f + 0.01f*i;
    for (unsigned i = 0; i < LAYERS; i++) {
        lt_layer *l = &model.layers[i];
        l->q = matrix(LC_Q4_0, DIM, DIM);
        l->k = matrix(LC_Q4_K, DIM, DIM);
        l->v = matrix(LC_Q6_K, DIM, DIM);
        l->o = matrix(LC_Q8_0, DIM, DIM);
        l->gate = matrix(LC_Q4_K, FF, DIM);
        l->up = matrix(LC_Q4_0, FF, DIM);
        l->down = matrix(LC_Q5_0, DIM, FF);
        l->attn_norm = norm[2*i];
        l->ffn_norm = norm[2*i+1];
    }
    model.output = matrix(type, LT_VOCAB, DIM);
    model.output_norm = norm[2*LAYERS];
    model.embedding = model.output;
    lt_session *cpu, *device;
    story_gpu gpu = {0};
    CHECK(!lc_pool_create(&pool, 1, LC_SCALAR));
    CHECK(!lt_session_create(&cpu, &model, pool));
    CHECK(!lt_session_create(&device, &model, pool));
    CHECK(!story_gpu_enable(&gpu, device, &model));

    uint32_t ref, winner = LT_VOCAB;
    mode = BAD_UPLOAD;
    CHECK(lt_step(device, 0, got, &winner) == EIO && winner == LT_VOCAB);
    CHECK(!gpu.uploads && !gpu.calls);
    lt_session_destroy(device);
    CHECK(!story_gpu_destroy(&gpu) && !releases);
    CHECK(!lt_session_create(&device, &model, pool));
    CHECK(!story_gpu_enable(&gpu, device, &model));
    mode = FAIL_TILE;
    CHECK(lt_step(device, 0, got, &winner) == ENOTSUP && winner == LT_VOCAB);
    CHECK(uploaded_jobs == PROJECTIONS - 1 && offset && uploads == 10*LAYERS + 1);
    check_counts(&gpu);
    unsigned tiles = 10 * LAYERS + (type == LC_Q6_K ? 10 : 8);
    mode = FAIL_STEP;
    CHECK(lt_step(device, 0, got, &winner) == ENOTSUP && winner == LT_VOCAB);
    CHECK(uploads == tiles && !tokens);
    check_counts(&gpu);

    static float first[LT_VOCAB];
    for (uint32_t token = 0; token < 2; token++) {
        if (token) {
            mode = BAD_SEQUENCE;
            winner = LT_VOCAB;
            CHECK(lt_step(device, token, got, &winner) == EIO && winner == LT_VOCAB);
            CHECK(lt_session_set_projector(device, project, NULL) == EINVAL);
            check_counts(&gpu);
        }
        mode = NORMAL;
        CHECK(!lt_step(cpu, token, expected, &ref));
        CHECK(!lt_step(device, token, got, &winner) && winner == ref);
        CHECK(tokens == token + 1 && uploads == tiles);
        check_counts(&gpu);
        for (size_t i = 0; i < LT_VOCAB; i++)
            CHECK(fabsf(got[i] - expected[i]) < 0.0002f);
        if (!token)
            memcpy(first, got, sizeof(first));
    }
    CHECK(lt_step(device, 0, got, &winner) == ENOSPC);
    /* A fresh prompt reuses all resident weights and starts with empty KV. */
    lt_session_destroy(device);
    CHECK(!lt_session_create(&device, &model, pool));
    CHECK(!story_gpu_enable(&gpu, device, &model));
    CHECK(!lt_step(device, 0, got, &winner) && !memcmp(first, got, sizeof(first)));
    mode = OVERRIDE;
    CHECK(!lt_step(device, 1, got, &winner) && winner == 123 && got[123] == 1e30f);
    CHECK(tokens == 4 && uploads == tiles);
    check_counts(&gpu);
    lt_session_destroy(device);
    /* A forward-only device must keep the prefix on the same backend. */
    mode = NORMAL;
    CHECK(!lt_session_create(&device, &model, pool));
    CHECK(!story_gpu_enable(&gpu, device, &model));
    CHECK(!lt_prefill(device, (uint32_t[]){0}, 1) && lt_position(device) == 1);
    CHECK(!lt_step(device, 1, got, &winner) && winner == ref);
    for (size_t i = 0; i < LT_VOCAB; i++)
        CHECK(fabsf(got[i] - expected[i]) < 0.0002f);
    CHECK(!gpu.prefill_batches && !gpu.prefill_rows && tokens == 6);
    check_counts(&gpu);
    lt_session_destroy(device);
    mode = FAIL_RELEASE;
    CHECK(story_gpu_destroy(&gpu) == EBUSY && !releases);
    mode = NORMAL;
    CHECK(!story_gpu_destroy(&gpu) && releases == 1 && !gpu.weights && !gpu.uploads);
    CHECK(!story_gpu_destroy(&gpu) && releases == 1);
    lt_session_destroy(cpu);
    lc_pool_destroy(pool);
    for (unsigned i = 0; i < created; i++)
        free((void *)jobs[i].w.data);
}

int main(void)
{
    check_output(LC_Q6_K);
    check_output(LC_Q4_0);
    check_output(LC_Q4_K);
    check_qwen(0);
    check_qwen(1);
    printf("PASS GPU uploads, Qwen2 0.5B and 1.5B layouts, %d-row prefill, 8192 positions, "
           "device selection, retry and release\n", LT_PREFILL_ROWS);
    return 0;
}
