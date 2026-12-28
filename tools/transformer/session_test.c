/* Synthetic two-channel model. Only layer 0 contributes a residual. Zero
 * queries and keys give uniform attention over the entire causal prefix. */
#include "transformer.h"
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr, "session test failure at %d: %s\n", __LINE__, #x); exit(1); \
} } while (0)

enum { DIM = 32, FF = 96, LAYERS = 3, CONTEXT = 135,
       Q4_ROW = DIM / 32 * 18, Q8_ROW = DIM / 32 * 34 };

static void unit_q4(uint8_t *row, unsigned i)
{
    row[1] = 0x3c;  /* binary16 1.0 */
    memset(row + 2, 0x88, 16);
    row[2 + i] = 0x89;
}

struct probe {
    const lt_model *model;
    unsigned calls;
    int error;
};

/* Leave every projection except the last on the CPU. The final projection
 * injects an error or a distinct winner to catch accidental CPU retries. */
static int probe_project(void *opaque, uint32_t type, const void *weights,
                         const float *x, float *out, size_t rows, size_t cols)
{
    struct probe *p = opaque;
    unsigned pos = p->calls++;
    CHECK(x && out);
    if (pos < 7 * LAYERS) {
        unsigned op = pos % 7;
        const lt_layer *l = &p->model->layers[pos / 7];
        const lt_matrix matrices[] = {l->q, l->k, l->v, l->o, l->gate, l->up, l->down};
        CHECK(weights == matrices[op].data && type == LC_Q4_0);
        CHECK(cols == (op == 6 ? FF : DIM));
        CHECK(rows == ((op == 4 || op == 5) ? FF : DIM));
        return ENOTSUP;
    }
    CHECK(pos == 7 * LAYERS && type == LC_Q8_0 && weights == p->model->output.data);
    CHECK(cols == DIM && rows == LT_VOCAB);
    if (p->error)
        return p->error;
    memset(out, 0, rows * sizeof(*out));
    out[11] = 10;
    return 0;
}

/* Four query heads share two KV heads. Put bias into lanes 1 and 5 of
 * each 8-wide head, a split-half pair at frequency 1e6^(-1/4). At t=1
 * the old key is unrotated, while the new key rotates with the query. */
static int grouped_project(void *opaque, uint32_t type, const void *weights,
                           const float *x, float *out, size_t rows, size_t cols)
{
    struct probe *p = opaque;
    unsigned op = p->calls % 8, pos = p->calls++ / 8;
    CHECK(type == LC_Q4_0 && weights && pos < 2);
    CHECK(cols == (op == 6 ? FF : DIM));
    memset(out, 0, rows * sizeof(*out));
    if (op == 1 || op == 2)
        CHECK(rows == 16);
    if (op == 2 && !pos) {
        out[0] = 2;
        out[8] = 4;
    }
    if (op == 3) {
        double theta = pow(1e6, -0.25);
        for (unsigned head = 0; head < 4; head++) {
            unsigned group = head / 2;
            double a = head + 1, b = 0.5*a, u = group ? -1 : 1, v = 3*u;
            double earlier = (a*cos(theta) - b*sin(theta))*u + (a*sin(theta) + b*cos(theta))*v;
            double weight = pos ? 1 / (1 + exp((a*u + b*v - earlier)/sqrt(8))) : 1;
            double expected = 10 + group + (group + 1)*2*weight;
            CHECK(fabs(x[head*8] - expected) < 2e-6);
            for (unsigned j = 1; j < 8; j++)
                CHECK(x[head*8+j] == 0);
        }
    }
    if (op == 7) {
        CHECK(rows == p->model->vocab);
        out[rows-1] = 1;
    }
    return 0;
}

static void check_grouped(lc_pool *pool)
{
    static lt_model m = {
        .arch = LT_QWEN2, .dim = DIM, .ff = FF, .context = 2, .n_layers = 1,
        .heads = 4, .kv_heads = 2, .head_dim = 8, .eps = 1e-6f,
        .vocab = LT_MAX_VOCAB, .rope_base = 1e6f,
    };
    static uint8_t embeddings[LT_MAX_VOCAB * Q4_ROW];
    static float logits[LT_MAX_VOCAB];
    float q[DIM] = {0}, k[16] = {0}, v[16] = {0}, norm[DIM];
    for (unsigned i = 0; i < DIM; i++)
        norm[i] = 1;
    for (unsigned h = 0; h < 4; h++) {
        q[8*h+1] = h + 1;
        q[8*h+5] = 0.5f*(h + 1);
    }
    k[1] = 1; k[5] = 3; k[9] = -1; k[13] = -3;
    v[0] = 10; v[8] = 11;
    m.embedding = m.output = (lt_matrix){embeddings, LC_Q4_0};
    m.output_norm = norm;
    lt_layer *l = &m.layers[0];
    l->q = l->k = l->v = l->o = l->gate = l->up = l->down = m.embedding;
    l->attn_norm = l->ffn_norm = norm;
    l->q_bias = q;
    l->k_bias = k;
    lt_session *s;
    CHECK(lt_session_create(&s, &m, pool) == EINVAL && !s);
    l->v_bias = v;
    m.kv_heads = 3;
    CHECK(lt_session_create(&s, &m, pool) == EINVAL && !s);
    m.kv_heads = 2;
    CHECK(!lt_session_create(&s, &m, pool));
    struct probe p = {&m, 0, 0};
    CHECK(!lt_session_set_projector(s, grouped_project, &p));
    uint32_t next;
    CHECK(!lt_step(s, m.vocab-1, logits, &next) && next == m.vocab-1);
    CHECK(!lt_step(s, next, logits, &next) && next == m.vocab-1 && p.calls == 16);
    lt_session_destroy(s);

    CHECK(!lt_session_create(&s, &m, pool));
    p.calls = 0;
    CHECK(!lt_session_set_projector(s, grouped_project, &p));
    CHECK(!lt_prefill(s, &next, 1) && p.calls == 7 && lt_position(s) == 1);
    p.calls++;  /* Skip the absent vocabulary projection in the probe. */
    CHECK(!lt_step(s, next, logits, &next) && next == m.vocab-1 && p.calls == 16);
    lt_session_destroy(s);
}

/* No prefix row should reach the output matrix. Interrupt the third row
 * after its attention projections, then retry at the reported position. */
static int prefix_project(void *opaque, uint32_t type, const void *weights,
                          const float *x, float *out, size_t rows, size_t cols)
{
    unsigned *calls = opaque;
    CHECK(type == LC_Q4_0 && weights && x && out && rows != LT_VOCAB && cols);
    return ++*calls == 2*LAYERS*7 + 4 ? EIO : ENOTSUP;
}

static void check_prefill(const lt_model *m, lc_pool *pool)
{
    lt_session *regular, *prefix;
    CHECK(!lt_session_create(&regular, m, pool));
    CHECK(!lt_session_create(&prefix, m, pool));
    unsigned calls = 0;
    CHECK(!lt_session_set_projector(prefix, prefix_project, &calls));
    uint32_t ids[CONTEXT] = {0,1,0,1,1,0,0,1,0,1,1,1,1,0,1,0,0};
    CHECK(!lt_prefill(prefix, NULL, 0));
    CHECK(lt_prefill(prefix, NULL, 1) == EINVAL);
    CHECK(lt_prefill(prefix, ids, CONTEXT + 1) == ENOSPC);
    CHECK(lt_prefill(prefix, (uint32_t[]){0,1,LT_VOCAB}, 3) == EINVAL);
    CHECK(lt_prefill(prefix, (uint32_t[]){2}, 1) == EDOM);
    CHECK(!lt_position(prefix) && !calls);
    CHECK(lt_prefill(prefix, ids, 17) == EIO && lt_position(prefix) == 2);
    CHECK(!lt_prefill(prefix, ids+2, 15) && lt_position(prefix) == 17);
    CHECK(calls == 17*LAYERS*7 + 4);
    CHECK(!lt_session_set_projector(prefix, NULL, NULL));
    static float want[LT_VOCAB], got[LT_VOCAB];
    uint32_t winner, ref;
    for (unsigned i = 0; i < 17; i++)
        CHECK(!lt_step(regular, ids[i], want, &ref));
    CHECK(!lt_step(regular, 1, want, &ref));
    CHECK(!lt_step(prefix, 1, got, &winner) && winner == ref);
    CHECK(!memcmp(want, got, sizeof(got)));
    CHECK(!lt_prefill(prefix, ids, CONTEXT - 18) && lt_position(prefix) == CONTEXT);
    CHECK(lt_prefill(prefix, ids, 1) == ENOSPC && lt_position(prefix) == CONTEXT);
    lt_session_destroy(prefix);
    lt_session_destroy(regular);
}

int main(void)
{
    static lt_model model = {
        .dim = DIM, .ff = FF, .context = CONTEXT, .n_layers = LAYERS,
        .heads = 2, .kv_heads = 2, .head_dim = DIM / 2, .eps = 1e-5f,
        .vocab = LT_VOCAB, .rope_base = 10000,
    };
    static uint8_t embedding[LT_VOCAB * Q4_ROW], output[LT_VOCAB * Q8_ROW];
    static uint8_t first[DIM * Q4_ROW], zero[FF * Q4_ROW];
    static float norm[DIM], logits[LT_VOCAB];
    unit_q4(first, 0);
    for (unsigned i = 0; i < 2; i++) {
        unit_q4(embedding + i * Q4_ROW, i);
        uint8_t *row = output + (9 + i) * Q8_ROW;
        row[1] = 0x3c;
        row[2 + i] = 1;
    }
    embedding[2 * Q4_ROW + 1] = 0x7e;  /* NaN */
    for (unsigned i = 0; i < DIM; i++)
        norm[i] = 1;
    model.embedding = (lt_matrix){embedding, LC_Q4_0};
    model.output = (lt_matrix){output, LC_Q8_0};
    model.output_norm = norm;
    for (unsigned i = 0; i < LAYERS; i++) {
        lt_layer *l = &model.layers[i];
        l->attn_norm = l->ffn_norm = norm;
        l->q = l->k = l->gate = l->up = l->down = (lt_matrix){zero, LC_Q4_0};
        l->v = l->o = (lt_matrix){i ? zero : first, LC_Q4_0};
    }

    lc_pool *pool;
    lt_session *s, *fresh;
    CHECK(!lc_pool_create(&pool, 4, LC_AUTO));
    check_prefill(&model, pool);
    check_grouped(pool);
    model.heads++;
    CHECK(lt_session_create(&s, &model, pool) == EINVAL && !s);
    model.heads--;
    model.layers[0].down.type = LC_Q4_K;
    CHECK(lt_session_create(&s, &model, pool) == EINVAL && !s);
    model.layers[0].down.type = LC_Q4_0;
    CHECK(!lt_session_create(&s, &model, pool));
    CHECK(!lt_session_create(&fresh, &model, pool));
    uint32_t next;
    CHECK(!lt_step(s, 0, logits, &next) && next == 9);
    CHECK(!lt_step(fresh, 1, logits, &next) && next == 10 && logits[9] == 0);
    CHECK(lt_step(s, LT_VOCAB, logits, &next) == EINVAL && next == 10);
    CHECK(lt_step(s, 2, logits, &next) == EDOM && next == 10);

    struct probe probe = {&model, 0, EIO};
    CHECK(!lt_session_set_projector(s, probe_project, &probe));
    CHECK(lt_step(s, 0, logits, &next) == EIO && next == 10);
    CHECK(probe.calls == LAYERS * 7 + 1);
    CHECK(!lt_session_set_projector(s, NULL, NULL));

    /* Each following token contributes channel 1 only. The cached channel
     * 0 contribution must decay as 1 / length, excluding failed steps.
     * The common output RMS factor cancels in the ratio of logits. */
    float value = 1.0f / sqrtf(1.0f / DIM + model.eps);
    for (unsigned length = 2; length <= CONTEXT; length++) {
        CHECK(!lt_step(s, 1, logits, &next));
        CHECK(next == (value > length ? 9u : 10u));
        CHECK(fabsf(logits[9] / logits[10] - value / length) < 1e-5f);
    }
    CHECK(lt_step(s, 1, logits, &next) == ENOSPC && next == 10);
    probe.calls = probe.error = 0;
    CHECK(!lt_session_set_projector(fresh, probe_project, &probe));
    CHECK(!lt_step(fresh, 1, logits, &next) && next == 11 && logits[11] == 10);
    CHECK(probe.calls == LAYERS * 7 + 1);
    lt_session_destroy(fresh);
    lt_session_destroy(s);
    lc_pool_destroy(pool);
    puts("PASS prefix logits parity and retry, session isolation, grouped attention, QKV bias and RoPE");
    return 0;
}
