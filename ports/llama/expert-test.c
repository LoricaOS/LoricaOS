/* Linux regression for expert.c. Build with the pinned GGML headers, link
 * libggml-cpu, libggml-base, pthread and libm. No model or hardware needed.
 * Real GGML quantizers, CPU dot products and layouts. Only 527, 532, 533 and
 * the threadpool barrier are replaced. Small budgets force replacement. */
#define _GNU_SOURCE
#undef NDEBUG
#include <assert.h>
#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <stdint.h>
#include <unistd.h>
#include "ggml-cpu-impl.h"

static pthread_barrier_t sync_point;
static void sync_workers(struct ggml_threadpool *tp)
{
    (void)tp;
    pthread_barrier_wait(&sync_point);
}
static long mock(int, const void *, const void *, float *, size_t, size_t, uint64_t);
#define ggml_barrier sync_workers
#define syscall mock
#define LORICA_Q4_GPU
#define LORICA_EXPERT_MIB 540
#define LORICA_DENSE_MIB 132
#include "expert.c"

static int fail, delay_failure, fail_upload;
static struct { const char *w; size_t n, k; unsigned kind; } saved[128];
static uint32_t count;

/* Reproduce the packed shader's lane layout. The independent reference
 * below calls GGML's actual vector dot, including its AVX2 reduction. */
static float packed_q4_dot(const unsigned char *w, const block_q8_K *q, size_t k)
{
    float sums[8] = {0}, bias[4] = {0};
    for (size_t b = 0; b < k/256; ++b, w += 144, ++q) {
        ggml_fp16_t d[2];
        memcpy(d, w, sizeof d);
        float scale = ggml_fp16_to_fp32(d[0]) * q->d;
        float minimum = -ggml_fp16_to_fp32(d[1]) * q->d;
        int dot[8] = {0}, sub[4] = {0};
        for (int g = 0; g < 8; ++g) {
            int i = g % 4, s = w[4+i], m = w[8+i], tail = w[12+i];
            s = g < 4 ? s & 63 : ((s >> 2) & 48) | (tail & 15);
            m = g < 4 ? m & 63 : ((m >> 2) & 48) | (tail >> 4);
            sub[g/2] += m * (q->bsums[2*g] + q->bsums[2*g+1]);
            for (int j = 0; j < 32; ++j) {
                int nibble = (w[16+(g/2)*32+j] >> ((g%2)*4)) & 15;
                dot[j/4] += nibble * q->qs[32*g+j] * s;
            }
        }
        for (int i = 0; i < 8; ++i)
            sums[i] = fmaf(scale, dot[i], sums[i]);
        for (int i = 0; i < 4; ++i) {
            bias[i] = fmaf(minimum, sub[i], bias[i]);
        }
    }
    for (int step = 4; step; step /= 2)
        for (int i = 0; i < step; ++i) {
            sums[i] += sums[i+step];
            if (step < 4)
                bias[i] += bias[i+step];
        }
    return sums[0] + bias[0];
}

static float packed_q8_dot(const block_q8_0 *w, const block_q8_0 *x, size_t k)
{
    float sums[8] = {0};
    for (size_t b = 0; b < k/32; ++b) {
        float scale = ggml_fp16_to_fp32(w[b].d) * ggml_fp16_to_fp32(x[b].d);
        for (int lane = 0; lane < 8; ++lane) {
            int dot = 0;
            for (int i = lane*4; i < lane*4 + 4; ++i)
                dot += w[b].qs[i] * x[b].qs[i];
            sums[lane] = fmaf(scale, dot, sums[lane]);
        }
    }
    for (int step = 4; step; step /= 2)
        for (int i = 0; i < step; ++i)
            sums[i] += sums[i+step];
    return sums[0];
}

static void compute(uint32_t i, const void *input, float *y, size_t n, size_t k)
{
    assert(i && i <= count && n == saved[i].n && k == saved[i].k);
    for (size_t r = 0; r < n; ++r) {
        if (saved[i].kind == NV_BF16) {
            /* Reconstruct one warp, including the order of all five
             * shuffle reductions, independently of GGML's vec_dot. */
            float sums[32] = {0};
            const ggml_bf16_t *a = input, *b = (const ggml_bf16_t *)saved[i].w + r*k;
            for (size_t c = 0; c < k; ++c)
                sums[c%32] = fmaf(ggml_bf16_to_fp32(a[c]), ggml_bf16_to_fp32(b[c]), sums[c%32]);
            for (int off = 16; off; off /= 2)
                for (int lane = 0; lane < off; ++lane)
                    sums[lane] += sums[lane+off];
            y[r] = sums[0];
        } else if (saved[i].kind == NV_Q8_0)
            y[r] = packed_q8_dot((const block_q8_0 *)saved[i].w + r*(k/32), input, k);
        else
            y[r] = packed_q4_dot((const unsigned char *)saved[i].w + r*(k/256)*144, input, k);
    }
}

static long mock(int nr, const void *input, const void *w, float *y, size_t n, size_t k, uint64_t desc)
{
    if (nr == 533) {
        assert((k == 0 && desc == 0) || (k >= 2 && k <= 9 && desc));
        const uint8_t *which = (const uint8_t *)(uintptr_t)desc;
        unsigned used[9] = { 0 };
        size_t tokens = k ? k : 1;
        assert(n >= 1 && n <= 8*tokens && input && w && y);
        const uint32_t *handles = w;
        for (unsigned i = 0; i < n; ++i) {
            if (fail && i == n-1) {
                y[i*HIDDEN] = NAN;
                errno = EIO;
                return fail == 1 ? -1 : (long)i;
            }
            float gate[FFN], up[FFN], product[FFN];
            block_q8_K hidden[FFN/256];
            unsigned t = which ? which[i] : 0;
            assert(t < tokens && ++used[t] <= 8);
            const block_q8_K *q = (const block_q8_K *)input + t*(HIDDEN/256);
            compute(handles[i], q, gate, FFN, HIDDEN);
            compute(handles[n+i], q, up, FFN, HIDDEN);
            ggml_vec_swiglu_f32(FFN, product, gate, up);
            ggml_get_type_traits_cpu(GGML_TYPE_Q8_K)->from_float(product, hidden, FFN);
            compute(handles[2*n+i], hidden, y + i*HIDDEN, HIDDEN, FFN);
        }
        return n;
    }
    if (nr == 532) {
        int bf16 = (k == 8192 && n == 64) || (k == 256 && n == 2048);
        int q8 = (n*k == 960*2048 && k >= 2048 && k <= 10240 && k%2048 == 0) ||
                 (n == 960 && k == 256);
        const unsigned tiles = (uint32_t)desc;
        unsigned columns = desc >> 32;
        if (columns) {
            assert((bf16 || q8) && columns >= 2 && columns <= 9);
#ifndef LORICA_Q4_Q8_WINDOW
            assert(bf16);
#endif
        } else {
            columns = 1;
        }
        assert(tiles >= 1 && tiles <= (bf16 || q8 ? 64 : n == 512 ? 16 : 8)/columns && input && w && y);
        const unsigned pairs = tiles*columns;
        assert(bf16 || q8 || (n == 2048 && k == 512) || (n == 512 && k == 2048));
        const uint32_t *handles = w;
        for (unsigned j = 0; j < pairs; ++j) {
            if (fail && !delay_failure && j == pairs - 1) {
                y[j*n] = NAN;
                errno = EIO;
                return fail == 1 ? -1 : (long)j; /* error or short completion */
            }
            size_t pitch = bf16 ? k*2 : q8 ? k/32*sizeof(block_q8_0) : 0;
            const char *x = (const char *)input + (k == 512 ? j*584 : (j/tiles)*pitch);
            compute(handles[j%tiles], x, y + j*n, n, k);
        }
        if (delay_failure)
            --delay_failure;
        return pairs;
    }
    assert(nr == 527);
    uint32_t i = desc >> 32, kind = desc;
    if (!kind) {
        assert(i && i <= count && !w && !input && !y && !n && !k);
        count = 0;
        return 0;
    }
    assert(w && ((kind == 0x204 && input && y) || ((kind == 0x102 || kind == NV_BF16) && !input && !y)));
    kind &= ~0x200u;
    if (!i && kind == NV_Q8_0 && fail_upload) {
        fail_upload = 0;
        y[0] = y[n-1] = NAN; /* a failed upload may have touched the output */
        errno = ENOSPC;
        return -1;
    }
    if (!i) {
        i = ++count;
        assert(i < sizeof saved / sizeof saved[0]);
        saved[i].n = n;
        saved[i].k = k;
        saved[i].kind = kind;
    }
    assert(i <= count && n == saved[i].n && k == saved[i].k && kind == saved[i].kind);
    saved[i].w = w;
    if (input)
        compute(i, input, y, n, k);
    return i;
}

static struct ggml_tensor tensor(enum ggml_type type, int k, int n, int l)
{
    struct ggml_tensor t = { .type = type, .ne = { k, n, l, 1 } };
    t.nb[0] = ggml_type_size(type);
    t.nb[1] = ggml_row_size(type, k);
    t.nb[2] = t.nb[1]*n;
    t.nb[3] = t.nb[2]*l;
    assert(!posix_memalign(&t.data, 64, t.nb[3]));
    return t;
}

static struct ggml_tensor w, x, ids, dst;
static int32_t *routes;
static _Alignas(64) char scratch[64*8192*2];
static struct ggml_tensor weights(int k, int n, int moe, float phase)
{
    struct ggml_tensor w = tensor(moe ? GGML_TYPE_Q4_K : GGML_TYPE_Q8_0, k, n, moe ? EXPERTS : 1);
    w.buffer = ggml_backend_cpu_buffer_from_ptr(w.data, w.nb[3]);
    ggml_backend_buffer_set_usage(w.buffer, GGML_BACKEND_BUFFER_USAGE_WEIGHTS);
    for (int a = 0; a < (moe ? TOP*2 : 1); ++a) {
        float row[10240];
        char *src = (char *)w.data + a*w.nb[2];
        /* A non-divisor of the tile width exposes offset or handle errors. */
        for (int i = 0; i < 7; ++i) {
            for (int j = 0; j < k; ++j)
                row[j] = cosf(j*0.09f + phase + a + i*0.2f);
            ggml_get_type_traits(w.type)->from_float_ref(row, src + i*w.nb[1], k);
        }
        for (int i = 7; i < n; ++i)
            memcpy(src + i*w.nb[1], src + (i%7)*w.nb[1], w.nb[1]);
    }
    return w;
}

static void prepare(int k, int n, int moe)
{
    w = weights(k, n, moe, 0);
    x = tensor(GGML_TYPE_F32, k, moe && k == FFN ? TOP : 1, 1);
    ids = tensor(GGML_TYPE_I32, TOP, 1, 1);
    routes = ids.data;
    dst = tensor(GGML_TYPE_F32, n, moe ? TOP : 1, 1);
    dst.op = moe ? GGML_OP_MUL_MAT_ID : GGML_OP_MUL_MAT;
    dst.src[0] = &w;
    dst.src[1] = &x;
    dst.src[2] = moe ? &ids : NULL;
    for (int i = 0; i < k*x.ne[1]; ++i)
        ((float *)x.data)[i] = sinf(i*0.11f);
}

static void cleanup(void)
{
    ggml_backend_buffer_free(w.buffer);
    free(w.data);
    free(x.data);
    free(ids.data);
    free(dst.data);
}

static struct ggml_cgraph *graph;
static int fused;
static void *run(void *arg)
{
    if (graph)
        assert(lorica_expert_fuse(arg, graph, 0) == fused);
    else
        assert(lorica_expert_forward(arg, &dst) == 1);
    return NULL;
}

static void workers(int base, int nth, int rotate)
{
    pthread_t threads[11];
    struct ggml_compute_params p[11];
    assert(nth >= 1 && nth <= 11);
    for (int t = 0; t < ids.ne[1]; ++t)
        for (int i = 0; i < TOP; ++i)
            routes[t*(ids.nb[1]/sizeof *routes) + (i + rotate + t*3)%TOP] = base + i;
    if (graph)
        for (int i = 0; i < graph->n_nodes; ++i)
            memset(graph->nodes[i]->data, 0xff, graph->nodes[i]->nb[3]);
    else
        memset(dst.data, 0xff, dst.nb[3]);
    assert(!pthread_barrier_init(&sync_point, NULL, nth));
    for (int i = 0; i < nth; ++i) {
        p[i] = (struct ggml_compute_params){ .ith = i, .nth = nth, .wsize = sizeof scratch, .wdata = scratch };
        assert(!pthread_create(&threads[i], NULL, run, &p[i]));
    }
    for (int i = 0; i < nth; ++i)
        pthread_join(threads[i], NULL);
    pthread_barrier_destroy(&sync_point);
}

static void exercise(int base, int nth, int rotate)
{
    workers(base, nth, rotate);
    const struct ggml_type_traits_cpu *t = ggml_get_type_traits_cpu(w.type);
    for (int i = 0; i < dst.ne[1]; ++i) {
        float expected[7];
        _Alignas(64) char quantized[8192*2];
        ggml_get_type_traits_cpu(t->vec_dot_type)->from_float(
            (const float *)x.data + (i % x.ne[1])*x.ne[0], quantized, x.ne[0]);
        for (int j = 0; j < 7; ++j)
            t->vec_dot(w.ne[0], &expected[j], 0, (const char *)w.data + (dst.src[2] ? routes[i] : 0)*w.nb[2] + j*w.nb[1],
                       0, quantized, 0, 1);
        for (int j = 0; j < dst.ne[0]; ++j) {
            float got = ((float *)dst.data)[i*dst.ne[0]+j];
            assert(got == expected[j%7]);
        }
    }
}

/* Use the pinned graph builder and its real use counts. The independent
 * reference materializes all nodes and quantizes the complete SwiGLU row. */
static void reference(const struct ggml_tensor *node, int id, const block_q8_K *q, float *out)
{
    const struct ggml_tensor *weight = node->src[0];
    const char *base = (const char *)weight->data + id*weight->nb[2];
    ggml_vec_dot_t fn = ggml_get_type_traits_cpu(weight->type)->vec_dot;
    for (int i = 0; i < weight->ne[1]; ++i)
        fn(weight->ne[0], out + i, 0, base + i*weight->nb[1], 0, q, 0, 1);
}

static void check_graph(int base, int nth, int rotate)
{
    workers(base, nth, rotate);
    struct ggml_tensor *gate = graph->nodes[2]->src[0], *up = graph->nodes[2]->src[1];
    block_q8_K input[HIDDEN/256], hidden[FFN/256];
    ggml_from_float_t pack = ggml_get_type_traits_cpu(GGML_TYPE_Q8_K)->from_float;
    for (int i = 0; i < TOP*ids.ne[1]; ++i) {
        float a[FFN], b[FFN], product[FFN], output[HIDDEN];
        int t = i/TOP;
        if (i%TOP == 0)
            pack((float *)x.data + t*HIDDEN, input, HIDDEN);
        int id = routes[t*(ids.nb[1]/sizeof *routes) + i%TOP];
        reference(gate, id, input, a);
        reference(up, id, input, b);
        if (fused == 1) {
            assert(!memcmp((float *)gate->data + i*FFN, a, sizeof a));
            assert(!memcmp((float *)up->data + i*FFN, b, sizeof b));
        } else {
            ggml_vec_swiglu_f32(FFN, product, a, b);
            pack(product, hidden, FFN);
            reference(graph->nodes[3], id, hidden, output);
            assert(!memcmp((float *)graph->nodes[3]->data + i*HIDDEN, output, sizeof output));
        }
    }
}

/* Stress both Q4_K shapes with independently varying scales, minima,
 * nibbles and signed Q8_K inputs. Compare every bit with GGML. */
static void exercise_cold(int k)
{
    enum { ROWS = 43 };
    struct ggml_tensor weight = tensor(GGML_TYPE_Q4_K, k, ROWS, 1);
    _Alignas(64) block_q8_K input[HIDDEN/256];
    float row[HIDDEN], expected[ROWS], actual[ROWS];
    uint32_t state = 83;
    for (int i = 0; i < ROWS; ++i) {
        for (int j = 0; j < k; ++j)
            row[j] = sinf(i*0.01f+j*0.09f) * (1+j%7);
        block_q4_K *blocks = (block_q4_K *)((char *)weight.data + i*weight.nb[1]);
        ggml_get_type_traits(weight.type)->from_float_ref(row, blocks, k);
        for (int b = 0; b < k/256; ++b) {
            unsigned char *bytes = (unsigned char *)(blocks+b);
            for (unsigned j = 4; j < sizeof(*blocks); ++j) {
                state = state*1664525u + 1013904223u;
                bytes[j] = state >> 24;
            }
        }
    }
    for (int t = 0; t < 12; ++t) {
        for (int j = 0; j < k; ++j)
            row[j] = t ? cosf(t*0.7f+j*0.01f)*(1+j%11) : 0;
        ggml_get_type_traits_cpu(GGML_TYPE_Q8_K)->from_float(row, input, k);
        dot(&weight, weight.data, input, expected, 0, ROWS);
        memset(actual, 0xff, sizeof actual);
        cold_dot(&weight, weight.data, input, actual, 17, ROWS);
        cold_dot(&weight, weight.data, input, actual, 0, 17);
        assert(!memcmp(actual, expected, sizeof actual));
    }
    free(weight.data);
}

static void exercise_spare(void)
{
    assert(!count && lorica_expert_init());
    struct ggml_tensor weight = weights(HIDDEN, FFN, 1, 0);
    int32_t selected[TOP];
    struct bank *bank = NULL;
    /* Four older visits and two recent ones, surrounded by rotating
     * low-frequency routes. Earlier CPU work has already finished. */
    for (int step = 0; step < 60; ++step) {
        for (int j = 0; j < TOP; ++j)
            selected[j] = 1 + (step*TOP+j) % (EXPERTS-1);
        if (step == 0 || step == 8 || step == 16 || step == 24 || step == 43 || step == 59)
            selected[0] = 0;
        bank = lookup(&weight, selected, 1);
        promote(bank, &weight, selected, 1, 0);
    }
    assert(!count && !bank->resident && !cache.inserts);
    assert(__builtin_popcount((uint32_t)bank->experts[0].recent) == 2);
#ifdef LORICA_Q4_SPARE_EXPERTS
    assert(__builtin_popcountll(bank->experts[0].recent) == 6);
    struct bank probe = *bank;
    probe.cooldown = 1;
    promote(&probe, &weight, selected, 1, 1);
    assert(!count);
    probe = *bank;
    probe.experts[0].recent = (0x1full << 32) | 1; /* only one recent visit */
    promote(&probe, &weight, selected, 1, 1);
    assert(!count);
#endif
    struct bank crowded = *bank;
    promote(bank, &weight, selected, 1, 1);
#ifdef LORICA_Q4_SPARE_EXPERTS
    assert(cache.spare_inserts == 1);
    assert(count == 1 && bank->resident == 1 && bank->cooldown == 4);
    assert(bank->experts[0].handle == 1 && saved[1].w == weight.data);
#else
    assert(!count && !bank->resident);
#endif
    /* The same route cannot consume reserved space or evict even a
     * completely idle resident solely on the strength of old visits. */
    for (unsigned i = 1; i <= SLOTS; ++i) {
        const char *tile = (const char *)weight.data + i*weight.nb[2];
        crowded.experts[i].handle = submit(NULL, tile, NULL, FFN, HIDDEN, NV_Q4_K, 0);
        assert(crowded.experts[i].handle);
        ++crowded.resident;
        if (i >= SLOTS - SLOTS/8) {
            unsigned before = count;
            promote(&crowded, &weight, selected, 1, 1);
            assert(before == count && !cache.evictions && !crowded.experts[0].handle);
        }
    }
    lorica_expert_shutdown();
    assert(!count);
    ggml_backend_buffer_free(weight.buffer);
    free(weight.data);
}

static void exercise_multi(struct ggml_compute_params *p)
{
    struct ggml_tensor *gate = graph->nodes[0], *up = graph->nodes[1];
    const unsigned tokens = ids.ne[1];
    /* Prompt batches use GGML, even at the same width as verification. */
    lorica_expert_window(0);
    assert(!lorica_expert_fuse(p, graph, 0));
    lorica_expert_window(tokens - 1);
    assert(!lorica_expert_fuse(p, graph, 0));
    lorica_expert_window(tokens);
    /* No partial fusion, even when the valid first token could run. */
    assert(!lorica_expert_forward(p, gate));
    up->src[4] = &x;
    assert(!lorica_expert_fuse(p, graph, 0));
    up->src[4] = NULL;
    p->wsize = tokens*ggml_row_size(GGML_TYPE_Q8_K, HIDDEN) - 1;
    assert(!lorica_expert_fuse(p, graph, 0));
    p->wsize = sizeof scratch;
    int last = (tokens-1)*(ids.nb[1]/sizeof *routes) + TOP - 1;
    routes[last] = -1;
    assert(!lorica_expert_fuse(p, graph, 0));
    routes[last] = 0;

    /* Seed the same eight resident experts for all three matrices. */
    for (int m = 0; m < 3; ++m) {
        const struct ggml_tensor *weight = (m == 2 ? graph->nodes[3] : graph->nodes[m])->src[0];
        struct bank *bank = lookup(weight, routes, 1);
        for (int i = 0; i < TOP; ++i) {
            const char *tile = (const char *)weight->data + i*weight->nb[2];
            bank->experts[i].handle = submit(NULL, tile, NULL, weight->ne[1], weight->ne[0], NV_Q4_K, 0);
            assert(bank->experts[i].handle);
            ++bank->resident;
            ++cache.inserts;
        }
    }
    if (tokens > CHAIN_TOKENS) {
        check_graph(0, 11, 3); /* first 72, then 16 routes */
        assert(cache.multi_calls == 2 && cache.multi_tokens == tokens);
        assert(cache.multi_routes == tokens*TOP && cache.multi_max_routes == 72 &&
               cache.multi_max_tokens == 9 && cache.chains == 2);
    } else {
        check_graph(4, 11, 6); /* each token needs a different scatter */
        assert(cache.multi_calls == 1 && cache.multi_tokens == tokens &&
               cache.multi_routes == 4*tokens && plan.hot == 4*tokens && plan.cold == 4*tokens);
        for (unsigned j = 1; j < plan.cold; ++j) {
            unsigned left = plan.cpu[j-1], right = plan.cpu[j];
            assert(plan.ids[left] < plan.ids[right] ||
                   (plan.ids[left] == plan.ids[right] && left < right));
        }
        fail = 2;
        check_graph(0, 4, 1); /* poison a partially written contiguous result */
        assert(cache.error == EIO && cache.multi_calls == 1);
        check_graph(0, 1, 7);
        assert(!plan.hot && plan.cold == TOP*tokens);
    }
}

static void exercise_graph(int full, int tokens)
{
    lorica_expert_window(tokens);
    assert(!count && lorica_expert_init());
    fail = 0;
    prepare(HIDDEN, FFN, 1);
    if (tokens > 1) {
        free(x.data);
        free(ids.data);
        x = tensor(GGML_TYPE_F32, HIDDEN, 1, tokens);
        for (int i = 0; i < tokens*HIDDEN; ++i)
            ((float *)x.data)[i] = sinf(i*0.11f);
        /* Actual argsort top-k is a view into all 256 router IDs. */
        ids = tensor(GGML_TYPE_I32, tokens == 2 ? TOP : EXPERTS, tokens, 1);
        ids.ne[0] = TOP;
        routes = ids.data;
    }
    struct ggml_tensor up_w = weights(HIDDEN, FFN, 1, 1.13f);
    struct ggml_tensor down_w = weights(FFN, HIDDEN, 1, 2.51f);
    struct ggml_context *ctx = ggml_init((struct ggml_init_params){ .mem_size = 2 << 20 });
    struct ggml_tensor *gate = ggml_mul_mat_id(ctx, &w, &x, &ids);
    struct ggml_tensor *up = ggml_mul_mat_id(ctx, &up_w, &x, &ids);
    struct ggml_tensor *glu = ggml_swiglu_split(ctx, gate, up);
    struct ggml_tensor *down = ggml_mul_mat_id(ctx, &down_w, glu, &ids);
    graph = ggml_new_graph(ctx);
    ggml_build_forward_expand(graph, down);
    assert(graph->n_nodes == 4 && graph->nodes[2] == glu && graph->nodes[3] == down);
    struct ggml_compute_params p = { .nth = 1, .wdata = scratch, .wsize = sizeof scratch };
    memset(routes, 0xff, ids.nb[3]);
    for (int t = 0; t < tokens; ++t)
        memset((char *)ids.data + t*ids.nb[1], 0, TOP*sizeof *routes);
    up->src[3] = &x;
    assert(!lorica_expert_fuse(&p, graph, 0));
    up->src[3] = NULL;
    struct ggml_tensor copy = ids;
    up->src[2] = &copy;
    assert(!lorica_expert_fuse(&p, graph, 0));
    up->src[2] = &ids;
    if (!full)
        ggml_set_output(gate); /* externally observed gates must still materialize */
    fused = full ? 3 : 1;
    if (tokens > 1) {
        exercise_multi(&p);
        goto done;
    }
    for (int i = 0; i < 14; ++i)
        check_graph(0, i%4 + 1, i);
    if (full) {
        assert(cache.chains && cache.chain_max == TOP && !cache.expert_calls && !cache.pairs);
    } else {
        assert(cache.expert_max == 2*TOP && cache.pairs == cache.expert_calls && !cache.chains);
    }
    assert(count == (full ? 3 : 2)*TOP);
    if (full) {
        /* Seven resident routes leave a single activation for ten CPU
         * workers. Poison intermediate storage to catch missing tiles. */
        memset(plan.projections, 0xff, sizeof plan.projections);
        memset(plan.intermediate, 0xff, sizeof plan.intermediate);
        check_graph(1, 11, 4);
        assert(plan.hot == 7 && plan.cold == 1);
        unsigned slot = plan.cpu[0];
        assert(plan.packed[slot] == FFN/256);
        for (unsigned half = 0; half < FFN/256; ++half)
            assert(plan.completed[slot][half] == 256/ACT_ROWS);
    }
    check_graph(4, 4, 6);
    assert(plan.hot == (full ? 4 : 8));
    /* Non-contiguous output, mixed hot and cold, partial device result. */
    fail = 2;
    check_graph(4, 4, 7);
    assert(cache.error == EIO);
    check_graph(0, 4, 1);
    assert(!plan.hot);
done:
    lorica_expert_shutdown();
    ggml_free(ctx);
    graph = NULL;
    ggml_backend_buffer_free(up_w.buffer);
    ggml_backend_buffer_free(down_w.buffer);
    free(up_w.data);
    free(down_w.data);
    cleanup();
}

static void dense_columns(int cols)
{
    free(x.data);
    free(dst.data);
    x = tensor(GGML_TYPE_F32, w.ne[0], cols, 1);
    dst = tensor(GGML_TYPE_F32, w.ne[1], cols, 1);
    dst.op = GGML_OP_MUL_MAT;
    dst.src[0] = &w;
    dst.src[1] = &x;
    for (int i = 0; i < w.ne[0]*cols; ++i)
        ((float *)x.data)[i] = cosf(i*0.025f);
}

static void exercise_wide(int rows)
{
    assert(!count && lorica_expert_init());
    struct ggml_compute_params p = { .nth = 1, .wdata = scratch, .wsize = sizeof scratch };
    prepare(HIDDEN, rows, 0);
    fail = 0;
    dense_columns(2);
    lorica_expert_window(2);
    assert(!lorica_expert_forward(&p, &dst)); /* no prefix yet */
    assert(!cache.wide[0].data);
    dense_columns(1);
    lorica_expert_window(0);
    exercise(0, 1, 0);
    const unsigned tiles = rows/DENSE_ROWS;
    assert(count == tiles && cache.wide_inserts == tiles);
    dense_columns(2);
    assert(!lorica_expert_forward(&p, &dst)); /* prompt */
    lorica_expert_window(3);
    assert(!lorica_expert_forward(&p, &dst)); /* unrelated subgraph */
    lorica_expert_window(2);
    p.wsize = 2*ggml_row_size(GGML_TYPE_Q8_0, HIDDEN) - 1;
    assert(!lorica_expert_forward(&p, &dst));
    p.wsize = sizeof scratch;
#if LORICA_Q4_WIDE_VERIFY
    exercise(0, 1, 0);
    assert(cache.wide_tiles == 2*tiles && cache.wide_columns == 2 && cache.wide_windows == 1);
    dense_columns(9);
    lorica_expert_window(9);
    exercise(0, 1, 0);
    assert(cache.wide_tiles == 11*tiles && cache.wide_columns == 11 && cache.wide_windows == 2);
    assert(cache.wide_hits == cache.wide_tiles && cache.wide_tiles == cache.dense_hits);
    assert(!cache.vocab_tiles && !cache.vocab_windows && !cache.vocab_columns);
#ifdef LORICA_Q4_Q8_WINDOW
    assert(cache.dense_calls == 3 && cache.dense_max == (tiles == 8 ? 64 : 60));
    assert(cache.window_calls == (tiles == 8 ? 2 : 3));
#else
    assert(cache.dense_calls == 11);
#endif
#ifdef LORICA_Q4_PROFILE
    const struct projection_profile *m = &profiles[PROF_WIDE_MULTI];
    assert(m->calls == 2 && m->columns == 11 && m->tiles == cache.wide_tiles);
    assert(m->submissions == cache.dense_calls && m->wall >= m->dispatch && m->dispatch);
#endif
    exercise(0, 11, 0);
    /* Shrink the usable prefix. The tail, including every nonresident
     * full tile, must be recomputed by workers from the same weights. */
#ifdef LORICA_Q4_Q8_WINDOW
    uint32_t saved = cache.wide[0].tiles[3];
#endif
    cache.wide[0].tiles[3] = 0;
    uint64_t before = cache.wide_tiles;
    exercise(0, 1, 0);
    assert(cache.wide_tiles == before + 9*3 && cache.wide_inserts == tiles);
    exercise(0, 4, 0);
#ifdef LORICA_Q4_Q8_WINDOW
    for (int cols = 2; cols <= 9; ++cols) {
        uint64_t calls = cache.window_calls, columns = cache.window_columns, pairs = cache.window_tiles;
        dense_columns(cols);
        lorica_expert_window(cols);
        exercise(0, 1, 0);
        assert(cache.window_calls == calls+1 && cache.window_columns == columns+cols);
        assert(cache.window_tiles == pairs+3*cols);
    }
    assert(cache.window_max_columns == 9);
    cache.wide[0].tiles[3] = saved;
    delay_failure = 1;
    const unsigned completed = (64/tiles)*tiles;
#else
    delay_failure = 2;
    const unsigned completed = 2*3;
#endif
    /* Poison the last pair in the next submission after successful work,
     * then require all subsequent windows to use the CPU. */
    before = cache.wide_tiles;
    fail = 2;
    exercise(0, 1, 0);
    assert(cache.error == EIO && cache.wide_tiles == before + completed);
    exercise(0, 4, 0);
    assert(cache.wide_tiles == before + completed);
#else
    assert(!lorica_expert_forward(&p, &dst));
#endif
    cleanup();
    lorica_expert_shutdown();
    assert(!count);
    fail = 0;
}

#include "dflash-gpu-test.h"

#ifdef LORICA_Q4_EXTENDED
static void extended_q8(int k, int rows, int draft_only)
{
    assert(!count && lorica_expert_init());
    prepare(k, rows, 0);
    int tiles = rows / (k == 256 ? 960 : 960*2048/k);
    struct ggml_compute_params p = { .nth = 1, .wdata = scratch, .wsize = sizeof scratch };
    if (draft_only) {
        dense_columns(8);
        lorica_expert_window(8);
        assert(!lorica_expert_forward(&p, &dst));
        lorica_draft_graph(1);
        for (int i = 0; i < tiles; ++i)
            exercise(0, 1, 0);
        assert(draft.uploads == (unsigned)tiles && !cache.extra_inserts);
        exercise(0, 5, 0);
    } else {
        exercise(0, 1, 0);
        assert(cache.extra_inserts == (unsigned)tiles);
        dense_columns(9);
        lorica_expert_window(9);
        p.wsize = 9*ggml_row_size(GGML_TYPE_Q8_0, k)-1;
        assert(!lorica_expert_forward(&p, &dst));
        exercise(0, 11, 0);
        assert(cache.wide_tiles == (unsigned)tiles*9);
        for (int cols = 10; cols <= 64; cols += 27) {
            dense_columns(cols);
            lorica_expert_prefill(cols-1);
            assert(!lorica_expert_forward(&p, &dst));
            lorica_expert_prefill(cols);
            exercise(0, 5, 0);
        }
        assert(cache.prefill_columns == 111 && cache.prefill_tiles == 111u*tiles);
        dense_columns(65);
        lorica_expert_prefill(65);
        p.wsize = sizeof scratch;
        assert(!lorica_expert_forward(&p, &dst));
        dense_columns(19);
        lorica_expert_prefill(19);
        delay_failure = 1;
    }
    fail = 2;
    exercise(0, 3, 0);
    assert(cache.error == EIO);
    uint64_t calls = cache.dense_calls;
    exercise(0, 1, 0);
    assert(cache.dense_calls == calls && count == (unsigned)tiles);
    fail = 0;
    lorica_expert_shutdown();
    cleanup();
}

static void exercise_bf16(int k, int rows)
{
    assert(!count && lorica_expert_init());
    prepare(k, rows, 0);
    ggml_backend_buffer_free(w.buffer);
    free(w.data);
    w = tensor(GGML_TYPE_BF16, k, rows, 1);
    w.buffer = ggml_backend_cpu_buffer_from_ptr(w.data, w.nb[3]);
    ggml_backend_buffer_set_usage(w.buffer, GGML_BACKEND_BUFFER_USAGE_WEIGHTS);
    for (int i = 0; i < k*rows; ++i)
        ((ggml_bf16_t *)w.data)[i] = ggml_fp32_to_bf16(sinf((i%(7*k))*0.15f));
    exercise(0, 4, 0);
    assert(count == 4 && cache.bf16_inserts == 4 && !cache.bf16_hits);
    exercise(0, 1, 0);
    assert(cache.bf16_hits == 4);
    dense_columns(9);
    struct ggml_compute_params p = { .nth = 1, .wdata = scratch, .wsize = sizeof scratch };
    lorica_expert_prefill(9);
    assert(!lorica_expert_forward(&p, &dst));
    lorica_expert_window(9);
    p.wsize = 9*k*2 - 1;
    assert(!lorica_expert_forward(&p, &dst));
    exercise(0, 11, 0);
    assert(cache.bf16_hits == 40 && cache.bf16_calls == 2);
    fail = 2;
    exercise(0, 4, 0);
    assert(cache.error == EIO && cache.bf16_hits == 40);
    exercise(0, 1, 0);
    assert(cache.bf16_calls == 2 && count == 4);
    fail = 0;
    lorica_expert_shutdown();
    cleanup();
}
#endif

static void draft_upload_failure(void)
{
    assert(!count && lorica_expert_init());
    draft_matrix(6144);
    lorica_draft_graph(1);
    exercise(0, 1, 0);
    exercise(0, 1, 0);
    assert(count == 2 && draft.uploads == 2 && draft.layer_tiles == 24);
    uint32_t first = draft.ffn[0], second = draft.ffn[1];
    assert(first && second && first != second);
    /* Complete two resident tiles for all columns before failing the
     * next cold upload. Only successful pairs count toward GPU work. */
    fail_upload = 1;
    exercise(0, 1, 0);
    assert(!fail_upload && cache.error == ENOSPC && count == 2);
    assert(draft.ffn[0] == first && draft.ffn[1] == second && !draft.ffn[2]);
    assert(draft.uploads == 2 && draft.hits == 38 && draft.layer_tiles == 40);
    assert(cache.dense_inserts == 2 && cache.dense_hits == 38);
#ifdef LORICA_Q4_CHECK
    assert(cache.verified[2] == 40 && cache.worst[2] == 0);
#endif
    exercise(0, 4, 0);
    assert(count == 2 && draft.layer_tiles == 40 && cache.dense_hits == 38);
    lorica_expert_shutdown();
    cleanup();
    assert(!count && !cache.error && !draft_active);
}

/* Reuse the target head warmed by main. Limit the resident prefix to
 * three tiles so a draft that incorrectly tries to grow it is visible. */
static void draft_shared_head(void)
{
    assert(cache.output == w.data && cache.tiles[3]);
    uint32_t saved = cache.tiles[3];
    cache.tiles[3] = 0;
    dense_columns(8);
    lorica_draft_graph(1);
    exercise(0, 1, 0);
    assert(!cache.error && !draft.head && !draft.output[0] && !draft.uploads);
    assert(draft.heads == 24 && draft.hits == 24 && !draft.layer_tiles);
    assert(count == TILES && !cache.tiles[3] && cache.dense_inserts == TILES);
    assert(cache.dense_hits == TILES + 24 && !cache.vocab_windows);
#ifdef LORICA_Q4_Q8_WINDOW
    assert(cache.window_calls == 1 && cache.window_columns == 8 && cache.window_tiles == 24);
#endif
    lorica_draft_graph(0);
    cache.tiles[3] = saved;
    dense_columns(1);
}

int main(void)
{
    ggml_cpu_init();
    exercise_cold(HIDDEN);
    exercise_cold(FFN);
    exercise_spare();
#if defined(LORICA_Q4_COLD_VNNI) && defined(__x86_64__)
    printf("expert-test: cold Q4_K VNNI %s\n", q8_vnni_available() ? "passed" : "unavailable");
#endif
    exercise_draft();
#ifdef LORICA_Q4_EXTENDED
    exercise_bf16(8192, 260);
    exercise_bf16(8192, 256);
    exercise_bf16(256, 8192);
    extended_q8(4096, 2048, 0);
    extended_q8(256, 8192, 0);
    extended_q8(8192, 260, 0);
    if (LORICA_Q4_DRAFT_GPU) {
        extended_q8(6144, 2048, 1);
        extended_q8(2048, 2048, 1);
    }
#endif
    if (LORICA_Q4_DRAFT_GPU)
        draft_upload_failure();
    assert(SLOTS == 8 && TILES == 66 && lorica_expert_init());
    prepare(HIDDEN, FFN, 1);
    struct ggml_compute_params p = { .nth = 1, .wdata = scratch, .wsize = sizeof scratch };
    memset(ids.data, 0, ids.nb[3]);
    routes[1] = -1;
    assert(!lorica_expert_forward(&p, &dst));
    routes[1] = 1;
    dst.src[3] = &x;
    assert(!lorica_expert_forward(&p, &dst));
    dst.src[3] = NULL;
    exercise(0, 4, 0);
    exercise(0, 4, 0);
    assert(!count);
    exercise(0, 1, 0);
    exercise(0, 1, 7);
    assert(cache.inserts == 1 && cache.hits == 1 && plan.gpu[0] == 7);
    for (int i = 0; i < 10; ++i)
        exercise(0, 3, i);
    assert(count == TOP && cache.expert_max == TOP && cache.deferred);
    /* Four resident rows split across both ends of the output. */
    exercise(4, 4, 6);
    assert(plan.hot == 4 && plan.gpu[0] == 0 && plan.gpu[1] == 1 &&
           plan.gpu[2] == 6 && plan.gpu[3] == 7);
    for (int i = 0; i < 20; ++i)
        exercise(TOP, 4, 0);
    assert(count == TOP && cache.evictions && cache.inserts == TOP + cache.evictions);
    fail = 1;
    exercise(TOP, 4, 0);
    assert(cache.error == EIO);
    cleanup();
    lorica_expert_shutdown();
    assert(!count && lorica_expert_init());
    fail = 0;
    prepare(FFN, HIDDEN, 1);
    for (int i = 0; i < 14; ++i)
        exercise(0, 4, i);
    assert(cache.expert_max == TOP);
    exercise(4, 4, 6);
    assert(plan.hot == 4);
    /* Non-consecutive down inputs, then an interrupted scatter. */
    fail = 2;
    exercise(4, 4, 5);
    assert(cache.error == EIO);
    cleanup();
    lorica_expert_shutdown();
    assert(!count && lorica_expert_init());
    fail = 0;
    prepare(HIDDEN, DENSE_ROWS*68+17, 0);
    exercise(0, 1, 0);
    assert(count == TILES && cache.dense_inserts == TILES);
    exercise(0, 1, 0);
    assert(cache.dense_hits == TILES && cache.dense_max == 64 && cache.dense_calls == 2);
    if (LORICA_Q4_DRAFT_GPU)
        draft_shared_head();
    exercise(0, 4, 0);
    /* Multiple runs cross the 64-tile launch boundary, the CPU-only tail,
     * and a short completion. Distinct columns catch transposed offsets. */
    for (int cols = 2; cols <= 9; cols += 7) {
        dense_columns(cols);
        struct ggml_compute_params p = {.wdata = scratch, .wsize = 64*34*cols - 1};
        assert(!supported(&p, &dst));
        p.wsize = sizeof scratch;
        assert(supported(&p, &dst));
        const void *original = cache.output;
        cache.output = x.data;
        assert(!supported(&p, &dst)); /* a companion has its own score head */
        cache.output = original;
        uint64_t used = cache.vocab_tiles;
#ifdef LORICA_Q4_Q8_WINDOW
        uint64_t calls = cache.dense_calls, groups = cache.window_calls;
#endif
        exercise(0, 1, 0);
        assert(cache.vocab_tiles - used == TILES*cols);
#ifdef LORICA_Q4_Q8_WINDOW
        assert(cache.dense_calls == calls+cols+1 && cache.window_calls == groups+1);
#endif
        exercise(0, 11, 0);
    }
    assert(cache.vocab_windows >= 2 && cache.vocab_columns >= 11 && !cache.error);
    fail = 2;
    exercise(0, 1, 0);
    assert(cache.error == EIO);
    cleanup();
    lorica_expert_shutdown();
    assert(!count && lorica_expert_init());
    // Alternate two weight matrices with identical shapes and different data.
    // Neither the cached prefix nor the CPU remainder may cross layers.
    fail = 0;
    prepare(HIDDEN, 12288, 0);
    struct ggml_tensor other = weights(HIDDEN, 12288, 0, 2.51f);
    for (int i = 0; i < 4; ++i) {
        exercise(0, 1, 0);
        struct ggml_tensor swap = w; w = other; other = swap;
    }
    assert(cache.wide_inserts == 24 && cache.wide_hits == 24);
    exercise(0, 4, 0);
#if LORICA_Q4_WIDE_VERIFY
    dense_columns(4);
    lorica_expert_window(4);
    exercise(0, 1, 0);
    struct ggml_tensor swap = w; w = other; other = swap;
    exercise(0, 1, 0);
    assert(cache.wide_tiles == 2*4*12 && !cache.error);
    lorica_expert_window(0);
    dense_columns(1);
#endif
    fail = 2;
    exercise(0, 1, 0);
    assert(cache.error == EIO);
    ggml_backend_buffer_free(other.buffer);
    free(other.data);
    cleanup();
    lorica_expert_shutdown();
    exercise_wide(8192);
    exercise_wide(12288);
    assert(!count);
    exercise_graph(0, 1);
#ifndef LORICA_Q4_PAIR_ONLY
    exercise_graph(1, 1);
    exercise_graph(1, 2);
    exercise_graph(1, 11);
#endif
    assert(!count);
    puts("expert-test: ok");
}
