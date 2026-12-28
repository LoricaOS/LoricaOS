/* Upload each matrix tile once. The kernel keeps weights, intermediate
 * activations and the entire sequence's KV cache on the GPU. */
#define _GNU_SOURCE
#include "model.h"
#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <unistd.h>

enum { LIMIT = 2 << 20, MAX_TILES = 4096, SYS_PROJECTION = 527, SYS_STEP = 528,
       SYS_PREFILL = 529, SYS_SELECT = 530 };

/* Aegis x86-64 descriptor. Llama consumes the original 304-byte prefix.
 * Qwen2 variants 1 and 2 have 49 and 57 norm pointers respectively,
 * followed immediately by the Q/K/V bias triples for that shape. */
struct story_step {
    uint32_t dim, ff, heads, layers, context, count;
    float eps;
    uint32_t variant;
    const uint32_t *handles;
    const float *vectors[5*LT_MAX_LAYERS + 1];
};
_Static_assert(offsetof(struct story_step, variant) == 28 &&
               offsetof(struct story_step, vectors) == 40 &&
               offsetof(struct story_step, vectors[49]) == 432 &&
               offsetof(struct story_step, vectors[121]) == 1008 &&
               sizeof(struct story_step) == 1168,
               "story step ABI");

struct story_weights {
    struct story_step step;
    uint32_t handles[MAX_TILES];
    unsigned formats[STORY_FORMATS];
    uint64_t sequence;
};

static long transfer(const void *data, size_t n, size_t k, uint64_t flags)
{
#ifdef STORY_AEGIS
    return syscall(SYS_PROJECTION, (const float *)NULL, data, (float *)NULL, n, k, flags);
#else
    (void)data; (void)n; (void)k; (void)flags;
    errno = ENODEV;
    return -1;
#endif
}

/* Stage one transposed FP32 tile for Q5_0 or Q8_0, using the actual width
 * of the final tile for its row stride. Other formats stay packed. */
static int expand(float *dense, uint32_t type, const uint8_t *src, size_t stride,
                  size_t n, size_t k)
{
    float row[LT_MAX_FF];
    for (size_t i = 0; i < n; i++) {
        int err = lc_dequantize(type, src + i*stride, row, k);
        if (err)
            return err;
        for (size_t j = 0; j < k; j++)
            dense[j*n + i] = row[j];
    }
    return 0;
}

static int upload(story_gpu *gpu, lt_matrix w, size_t n, size_t k, unsigned *index)
{
    size_t stride = lc_row_bytes(w.type, k);
    if (!stride || !w.data || !n || n > gpu->model->vocab || !k || k > LT_MAX_FF)
        return EINVAL;
    unsigned format;
    switch (w.type) {
    case LC_Q4_0: format = STORY_Q4; break;
    case LC_Q4_K: format = STORY_Q4_K; break;
    case LC_Q6_K: format = STORY_Q6_K; break;
    case LC_Q5_0: format = STORY_FP32; break;
    case LC_Q8_0: format = gpu->model->arch == LT_QWEN2 ? STORY_Q8 : STORY_FP32; break;
    default: return EINVAL;
    }

    size_t row_bytes = format == STORY_FP32 ? k*sizeof(float) : stride;
    size_t tile = LIMIT / row_bytes;
    if (tile > 4096)
        tile = 4096;
    /* Aegis aligns resident tiles to 256 bytes. A 952-byte Qwen Q8_0
     * row needs a multiple of 32 rows to avoid a gap between uploads,
     * allowing the decoder to launch the whole output matrix at once.
     * Keep the original upload layout for 8- and 64-row kernels. */
    tile -= tile % (LT_PREFILL_ROWS == 512 && format == STORY_Q8 ? 32 : 16);
    for (size_t first = 0; first < n; first += tile) {
        /* A retry after an interrupted upload resumes at the first missing
         * handle. The model is immutable and the order is fixed by the ABI. */
        if ((*index)++ < gpu->uploads)
            continue;
        if (gpu->uploads >= MAX_TILES)
            return ENOSPC;
        size_t width = n - first < tile ? n - first : tile;
        const uint8_t *src = w.data + first*stride;
        const void *data = src;
        float *dense = NULL;
        if (format == STORY_FP32) {
            dense = malloc(width*row_bytes);
            if (!dense)
                return ENOMEM;
            int err = expand(dense, w.type, src, stride, width, k);
            if (err) {
                free(dense);
                return err;
            }
            data = dense;
        }
        long result = transfer(data, width, k, format);
        int err = result < 0 ? errno : 0;
        free(dense);
        if (result <= 0 || result > INT_MAX)
            return err ? err : EIO;
        gpu->weights->handles[gpu->uploads++] = (uint32_t)result;
        gpu->weights->formats[format]++;
        gpu->bytes += width*row_bytes;
    }
    return 0;
}

static int prepare(story_gpu *gpu)
{
    const lt_model *m = gpu->model;
    struct story_step *step = &gpu->weights->step;
    const float **norms = step->vectors;
    const float **biases = norms + 2*m->n_layers + 1;
    unsigned index = 0;
    size_t dim = m->dim, ff = m->ff, kv = m->kv_heads * m->head_dim;
    int err;
    for (size_t i = 0; i < m->n_layers; i++) {
        const lt_layer *l = &m->layers[i];
        norms[2*i] = l->attn_norm;
        norms[2*i+1] = l->ffn_norm;
        if (m->arch == LT_QWEN2) {
            biases[3*i] = l->q_bias;
            biases[3*i+1] = l->k_bias;
            biases[3*i+2] = l->v_bias;
        }
        if ((err = upload(gpu, l->q, dim, dim, &index)) ||
            (err = upload(gpu, l->k, kv, dim, &index)) ||
            (err = upload(gpu, l->v, kv, dim, &index)) ||
            (err = upload(gpu, l->o, dim, dim, &index)) ||
            (err = upload(gpu, l->gate, ff, dim, &index)) ||
            (err = upload(gpu, l->up, ff, dim, &index)) ||
            (err = upload(gpu, l->down, dim, ff, &index)))
            return err;
    }
    norms[2*m->n_layers] = m->output_norm;
    if ((err = upload(gpu, m->output, m->vocab, dim, &index)))
        return err;
    step->count = index;
    return 0;
}

static int submit(story_gpu *gpu, const float *embedding, const float *rotation,
                  float *logits, uint32_t *winner, size_t rows, size_t position)
{
    struct story_weights *w = gpu->weights;
    if (!w->step.count) {
        int err = prepare(gpu);
        if (err)
            return err;
    }
#ifdef STORY_AEGIS
    const struct story_step *step = position ? NULL : &w->step;
    uint64_t sequence = position ? w->sequence : 0;
    long result;
    if (winner)
        result = syscall(SYS_SELECT, embedding, rotation, winner, step,
                         (uint64_t)position, sequence);
    else if (logits)
        result = syscall(SYS_STEP, embedding, rotation, logits, step,
                         (uint64_t)position, sequence);
    else
        result = syscall(SYS_PREFILL, embedding, rotation, (uint64_t)rows, step,
                         (uint64_t)position, sequence);
    if (result < 0)
        return errno ? errno : EIO;
    if (!result || result > INT_MAX || (position && (uint64_t)result != sequence))
        return EIO;
    if (winner && *winner >= gpu->model->vocab)
        return EIO;
    w->sequence = (uint64_t)result;
    if (!logits && !winner) {
        gpu->prefill_batches++;
        gpu->prefill_rows += rows;
        return 0;
    }
    if (winner)
        gpu->selected++;
    gpu->completed += 7*w->step.layers + 1;
    gpu->calls += w->step.count;
    for (unsigned i = 0; i < STORY_FORMATS; i++)
        gpu->formats[i] += w->formats[i];
    return 0;
#else
    (void)embedding; (void)rotation; (void)logits; (void)winner; (void)rows; (void)position;
    return ENODEV;
#endif
}

static int forward(void *opaque, const float *embedding, const float *rotation,
                   float *logits, size_t position)
{
    return submit(opaque, embedding, rotation, logits, NULL, 1, position);
}

static int greedy(void *opaque, const float *embedding, const float *rotation,
                  uint32_t *winner, size_t position)
{
    return submit(opaque, embedding, rotation, NULL, winner, 1, position);
}

static int prefill(void *opaque, const float *embedding, const float *rotation,
                   size_t rows, size_t position)
{
    story_gpu *gpu = opaque;
    const lt_model *m = gpu->model;
    if (!rows || rows > LT_PREFILL_ROWS)
        return EINVAL;
    /* The batch kernel accepts packed Q4_0 layers with the model's native head. */
    if (m->arch != LT_QWEN2 || m->output.type != (m->n_layers == 28 ? LC_Q6_K : LC_Q8_0))
        return ENOTSUP;
    for (size_t i = 0; i < m->n_layers; i++) {
        const lt_layer *l = &m->layers[i];
        if (l->q.type != LC_Q4_0 || l->k.type != LC_Q4_0 || l->v.type != LC_Q4_0 ||
            l->o.type != LC_Q4_0 || l->gate.type != LC_Q4_0 || l->up.type != LC_Q4_0 ||
            l->down.type != LC_Q4_0)
            return ENOTSUP;
    }
    return submit(gpu, embedding, rotation, NULL, NULL, rows, position);
}

int story_gpu_enable(story_gpu *gpu, lt_session *s, const lt_model *m)
{
    if (!gpu || !s || !m || !m->n_layers || m->n_layers > LT_MAX_LAYERS ||
        (gpu->model && gpu->model != m))
        return EINVAL;
    if (!gpu->weights) {
        struct story_weights *w = calloc(1, sizeof(*w));
        if (!w)
            return ENOMEM;
        w->step = (struct story_step){
            .dim = m->dim, .ff = m->ff, .heads = m->heads, .layers = m->n_layers,
            .context = m->context, .eps = m->eps, .handles = w->handles,
            .variant = m->arch == LT_QWEN2 ? (m->n_layers == 28 ? 2 : 1) : 0,
        };
        gpu->weights = w;
        gpu->model = m;
    }
    return lt_session_set_decoder(s, forward, m->arch == LT_QWEN2 ? prefill : NULL, greedy, gpu);
}

int story_gpu_destroy(story_gpu *gpu)
{
    if (gpu->uploads) {
        long result = transfer(NULL, 0, 0, (uint64_t)gpu->weights->handles[0] << 32);
        if (result)
            return result < 0 && errno ? errno : EIO;
    }
    free(gpu->weights);
    *gpu = (story_gpu){0};
    return 0;
}
