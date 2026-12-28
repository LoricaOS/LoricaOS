/* One causal Llama or Qwen2 step. Each session owns the keys and values for one
 * sequence. The model's packed weights remain shared and read-only. */
#include "shape.h"

#include <errno.h>
#include <stdlib.h>

struct lt_session {
    const lt_model *model;
    lc_pool *pool;
    lt_project_fn *project;
    lt_forward_fn *forward;
    lt_prefill_fn *prefill;
    lt_select_fn *select;
    void *opaque;
    size_t position;
    /* Keep the working set off the caller's stack. Only the KV cache scales
     * with layer count and context length. K and V are adjacent per token. */
    float norm[LT_MAX_DIM], query[LT_MAX_DIM], context[LT_MAX_DIM];
    float delta[LT_MAX_DIM], scores[LT_CONTEXT];
    float gate[LT_MAX_FF], up[LT_MAX_FF];
    float *cache;
    float *rotation;
    float x[]; /* Packed embeddings followed by their narrower RoPE rows. */
};

static int valid(lt_matrix matrix, size_t cols)
{
    return matrix.data && lc_row_bytes(matrix.type, cols);
}

int lt_session_create(lt_session **out, const lt_model *m, lc_pool *pool)
{
    if (!out)
        return EINVAL;
    *out = NULL;
    if (!m || !pool || !lt_valid_shape(m) || !m->output_norm ||
        !valid(m->embedding, m->dim) || !valid(m->output, m->dim))
        return EINVAL;
    for (size_t i = 0; i < m->n_layers; i++) {
        const lt_layer *l = &m->layers[i];
        if (!l->attn_norm || !l->ffn_norm || !valid(l->q, m->dim) || !valid(l->k, m->dim) ||
            !valid(l->v, m->dim) || !valid(l->o, m->dim) || !valid(l->gate, m->dim) ||
            !valid(l->up, m->dim) || !valid(l->down, m->ff) ||
            (m->arch == LT_QWEN2 && (!l->q_bias || !l->k_bias || !l->v_bias)))
            return EINVAL;
    }

    size_t rows = m->context < LT_PREFILL_ROWS ? m->context : LT_PREFILL_ROWS;
    size_t inputs = rows * (m->dim + m->head_dim);
    lt_session *s = malloc(sizeof(*s) + inputs * sizeof(float));
    if (!s)
        return ENOMEM;
    s->model = m;
    s->pool = pool;
    s->project = NULL;
    s->forward = NULL;
    s->prefill = NULL;
    s->select = NULL;
    s->opaque = NULL;
    s->position = 0;
    s->cache = NULL;
    s->rotation = s->x + rows * m->dim;
    *out = s;
    return 0;
}

void lt_session_destroy(lt_session *s)
{
    if (s)
        free(s->cache);
    free(s);
}

size_t lt_position(const lt_session *s)
{
    return s ? s->position : 0;
}

int lt_session_set_projector(lt_session *s, lt_project_fn *fn, void *opaque)
{
    if (!s || s->forward)
        return EINVAL;
    s->project = fn;
    s->opaque = opaque;
    return 0;
}

int lt_session_set_forward(lt_session *s, lt_forward_fn *fn, void *opaque)
{
    return lt_session_set_decoder(s, fn, NULL, NULL, opaque);
}

int lt_session_set_decoder(lt_session *s, lt_forward_fn *forward,
                           lt_prefill_fn *prefill, lt_select_fn *select, void *opaque)
{
    if (!s || !forward || s->position || s->project)
        return EINVAL;
    s->forward = forward;
    s->prefill = prefill;
    s->select = select;
    s->opaque = opaque;
    return 0;
}

static int project(lt_session *s, lt_matrix w, const float *x, float *out,
                   size_t rows, size_t cols)
{
    if (s->project) {
        int err = s->project(s->opaque, w.type, w.data, x, out, rows, cols);
        if (err != ENOTSUP)
            return err;
    }
    return lc_gemm_quant(s->pool, w.type, x, w.data, out, 1, rows, cols);
}

static void rmsnorm(const lt_model *m, const float *x, const float *weight, float *out)
{
    double squares = 0;
    for (size_t i = 0; i < m->dim; i++)
        squares += (double)x[i] * x[i];
    float scale = 1.0f / sqrtf((float)(squares / m->dim) + m->eps);
    for (size_t i = 0; i < m->dim; i++)
        out[i] = (x[i] * scale) * weight[i];
}

/* GGUF stores Llama pairs adjacently. Qwen2 pairs the two halves of
 * each head. Both use the same interleaved cosine/sine table. */
static void rotate(const lt_model *m, float *x, size_t width, const float *rotation)
{
    size_t gap = m->arch == LT_QWEN2 ? m->head_dim / 2 : 1;
    for (size_t h = 0; h < width; h += m->head_dim) {
        for (size_t i = 0; i < m->head_dim; i += 2) {
            size_t j = h + (m->arch == LT_QWEN2 ? i / 2 : i);
            float a = x[j], b = x[j + gap];
            float c = rotation[i], s = rotation[i + 1];
            x[j] = a * c - b * s;
            x[j + gap] = a * s + b * c;
        }
    }
}

static void attention(lt_session *s, const float *cache)
{
    const lt_model *m = s->model;
    float *scores = s->scores;
    float scale = 1.0f / sqrtf(m->head_dim);
    size_t kv = m->kv_heads * m->head_dim, group = m->heads / m->kv_heads;
    for (size_t head = 0; head < m->heads; head++) {
        size_t h = head * m->head_dim;
        size_t shared = (head / group) * m->head_dim;
        float peak = -INFINITY;
        for (size_t t = 0; t <= s->position; t++) {
            const float *k = cache + t * 2 * kv + shared;
            float dot = 0;
            for (size_t i = 0; i < m->head_dim; i++)
                dot += s->query[h + i] * k[i];
            scores[t] = dot * scale;
            if (scores[t] > peak)
                peak = scores[t];
        }
        float total = 0;
        for (size_t t = 0; t <= s->position; t++) {
            scores[t] = expf(scores[t] - peak);
            total += scores[t];
        }
        for (size_t i = 0; i < m->head_dim; i++)
            s->context[h + i] = 0;
        for (size_t t = 0; t <= s->position; t++) {
            const float *v = cache + (2*t + 1) * kv + shared;
            float p = scores[t] / total;
            for (size_t i = 0; i < m->head_dim; i++)
                s->context[h + i] += p * v[i];
        }
    }
}

static int cpu_forward(lt_session *s, float *logits)
{
    const lt_model *m = s->model;
    const size_t dim = m->dim, ff = m->ff, kv = m->kv_heads * m->head_dim;
    /* A whole-token backend owns its own history. Allocate host KV only
     * once the caller actually selects the CPU path. */
    if (!s->cache) {
        size_t floats = 2 * (size_t)m->n_layers * m->context * kv;
        s->cache = malloc(floats * sizeof(float));
        if (!s->cache)
            return ENOMEM;
    }
    int err;
    for (size_t layer = 0; layer < m->n_layers; layer++) {
        const lt_layer *l = &m->layers[layer];
        float *cache = s->cache + layer * m->context * 2 * kv;
        float *key = cache + s->position * 2 * kv;
        float *value = key + kv;
        rmsnorm(m, s->x, l->attn_norm, s->norm);
        if ((err = project(s, l->q, s->norm, s->query, dim, dim)) ||
            (err = project(s, l->k, s->norm, key, kv, dim)) ||
            (err = project(s, l->v, s->norm, value, kv, dim)))
            return err;
        if (m->arch == LT_QWEN2) {
            for (size_t i = 0; i < dim; i++)
                s->query[i] += l->q_bias[i];
            for (size_t i = 0; i < kv; i++) {
                key[i] += l->k_bias[i];
                value[i] += l->v_bias[i];
            }
        }
        rotate(m, s->query, dim, s->rotation);
        rotate(m, key, kv, s->rotation);
        attention(s, cache);
        if ((err = project(s, l->o, s->context, s->delta, dim, dim)))
            return err;
        for (size_t i = 0; i < dim; i++)
            s->x[i] += s->delta[i];

        rmsnorm(m, s->x, l->ffn_norm, s->norm);
        if ((err = project(s, l->gate, s->norm, s->gate, ff, dim)) ||
            (err = project(s, l->up, s->norm, s->up, ff, dim)))
            return err;
        for (size_t i = 0; i < ff; i++)
            s->gate[i] = (s->gate[i] / (1.0f + expf(-s->gate[i]))) * s->up[i];
        if ((err = project(s, l->down, s->gate, s->delta, dim, ff)))
            return err;
        for (size_t i = 0; i < dim; i++)
            s->x[i] += s->delta[i];
    }

    if (!logits) {
        /* Preserve detection of invalid activations without projecting
         * every prompt token onto the vocabulary. */
        for (size_t i = 0; i < dim; i++)
            if (!isfinite(s->x[i]))
                return EDOM;
        return 0;
    }
    rmsnorm(m, s->x, m->output_norm, s->norm);
    return project(s, m->output, s->norm, logits, m->vocab, dim);
}

static int prepare_input(lt_session *s, uint32_t token, size_t row)
{
    const lt_model *m = s->model;
    float *x = s->x + row * m->dim;
    float *rotation = s->rotation + row * m->head_dim;
    size_t stride = lc_row_bytes(m->embedding.type, m->dim);
    int err = lc_dequantize(m->embedding.type, m->embedding.data + token * stride, x, m->dim);
    if (err)
        return err;
    for (size_t i = 0; i < m->dim; i++)
        if (!isfinite(x[i]))
            return EDOM;
    for (size_t i = 0; i < m->head_dim; i += 2) {
        float angle = (s->position + row) * powf(m->rope_base, -(float)i / m->head_dim);
        rotation[i] = cosf(angle);
        rotation[i + 1] = sinf(angle);
    }
    return 0;
}

int lt_prefill(lt_session *s, const uint32_t *tokens, size_t count)
{
    if (!s || (count && !tokens))
        return EINVAL;
    if (count > s->model->context - s->position)
        return ENOSPC;
    for (size_t i = 0; i < count; i++)
        if (tokens[i] >= s->model->vocab)
            return EINVAL;
    if (!count)
        return 0;

    /* Older whole-token devices own their KV cache too. Keep it there. */
    if (s->forward && !s->prefill) {
        float *scores = malloc(s->model->vocab * sizeof(float));
        if (!scores)
            return ENOMEM;
        int err = 0;
        for (size_t i = 0; i < count && !err; i++) {
            uint32_t next;
            err = lt_step(s, tokens[i], scores, &next);
        }
        free(scores);
        return err;
    }
    while (count) {
        size_t rows = s->prefill ? LT_PREFILL_ROWS : 1;
        if (rows > count)
            rows = count;
        for (size_t i = 0; i < rows; i++) {
            int err = prepare_input(s, tokens[i], i);
            if (err)
                return err;
        }
        int err = s->prefill ? s->prefill(s->opaque, s->x, s->rotation, rows, s->position)
                             : cpu_forward(s, NULL);
        if (err)
            return err;
        s->position += rows;
        tokens += rows;
        count -= rows;
    }
    return 0;
}

int lt_step(lt_session *s, uint32_t token, float *logits, uint32_t *next)
{
    if (!s || token >= s->model->vocab || (!logits && !s->select) || !next)
        return EINVAL;
    const lt_model *m = s->model;
    if (s->position >= m->context)
        return ENOSPC;
    int err = prepare_input(s, token, 0);
    if (err)
        return err;
    uint32_t best = 0;
    if (!logits) {
        best = UINT32_MAX;
        err = s->select(s->opaque, s->x, s->rotation, &best, s->position);
        if (err)
            return err;
        if (best >= m->vocab)
            return EIO;
    } else {
        err = s->forward ? s->forward(s->opaque, s->x, s->rotation, logits, s->position)
                         : cpu_forward(s, logits);
        if (err)
            return err;
        for (uint32_t i = 0; i < m->vocab; i++) {
            if (!isfinite(logits[i]))
                return EDOM;
            if (logits[i] > logits[best])
                best = i;
        }
    }
    /* A failed step can retry the same slot, replacing its K/V. */
    s->position++;
    *next = best;
    return 0;
}
