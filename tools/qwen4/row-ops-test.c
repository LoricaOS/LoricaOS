/* Exercise the actual pinned GGML graph operators, including threadpool
 * workers with no rows and both sides of the short-list cutoff. */
#undef NDEBUG
#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "ggml.h"
#include "ggml-cpu.h"

static void run(struct ggml_context *ctx, struct ggml_tensor *out)
{
    memset(out->data, 0x55, ggml_nbytes(out));
    struct ggml_cgraph *g = ggml_new_graph(ctx);
    ggml_build_forward_expand(g, out);
    assert(ggml_graph_compute_with_ctx(ctx, g, 11) == GGML_STATUS_SUCCESS);
}

static void rows(int picks, int group)
{
    enum { batches = 5, tail = 1 };
    struct ggml_context *ctx = ggml_init((struct ggml_init_params){ .mem_size = 8 << 20 });
    assert(ctx);
    int groups = (batches + group-1)/group, cells = 2*picks + group*tail + 3;
    struct ggml_tensor *top = ggml_new_tensor_2d(ctx, GGML_TYPE_I32, picks, batches);
    struct ggml_tensor *score = ggml_new_tensor_2d(ctx, GGML_TYPE_F32, picks, batches);
    struct ggml_tensor *blocks = ggml_new_tensor_2d(ctx, GGML_TYPE_I32, 2, picks);
    struct ggml_tensor *extra = ggml_new_tensor_2d(ctx, GGML_TYPE_I32, tail, batches);
    for (int r = 0; r < batches; ++r) {
        ((int32_t *)extra->data)[r] = 2*picks + r;
        for (int i = 0; i < picks; ++i) {
            ((int32_t *)top->data)[r*picks+i] = picks-1-i;
            ((float *)score->data)[r*picks+i] = i%5 == r%5 ? -INFINITY : 0.125f;
        }
    }
    for (int i = 0; i < 2*picks; ++i)
        ((int32_t *)blocks->data)[i] = 2*picks-1-i;
    struct ggml_tensor *args[] = { top, score, blocks, extra };
    int32_t params[] = { 2*picks + batches, group };
    for (int mask = 0; mask < 2; ++mask) {
        struct ggml_tensor *out = ggml_custom_4d(ctx, mask ? GGML_TYPE_F32 : GGML_TYPE_I32,
                cells, mask ? groups*group : groups, 1, 1, args, 4,
                NULL, GGML_N_TASKS_MAX, "ggml_internal_top_k_rows");
        memcpy(&out->op_params[GGML_INTERNAL_OP_PARAMS], params, sizeof params);
        run(ctx, out);
        for (int r = 0; r < out->ne[1]; ++r) {
            int g = mask ? r/group : r;
            int end = (g+1)*group;
            if (end > batches)
                end = batches;
            int j = 0;
            for (int i = 0; i < picks; ++i) {
                int live = r < batches && i%5 != r%5;
                /* An ungrouped row keeps a hole for masked picks. A
                 * group eliminates a pick if all its rows masked it. */
                if (group > 1 && end == g*group+1 && i%5 == (g*group)%5)
                    continue;
                for (int b = 0; b < 2; ++b, ++j) {
                    if (mask)
                        assert(((float *)out->data)[r*cells+j] == (live ? 0.0f : -INFINITY));
                    else
                        assert(((int32_t *)out->data)[r*cells+j] ==
                               (group == 1 && !live ? -1 : 2*picks-1-2*i-b));
                }
            }
            for (int b = 0; j < cells; ++b, ++j) {
                int owner = g*group+b;
                int valid = b < group && owner < batches;
                if (mask)
                    assert(((float *)out->data)[r*cells+j] == (valid && owner == r ? 0.f : -INFINITY));
                else
                    assert(((int32_t *)out->data)[r*cells+j] == (valid ? 2*picks+owner : -1));
            }
        }
    }
    ggml_free(ctx);
}

static void broadcast(int width)
{
    struct ggml_context *ctx = ggml_init((struct ggml_init_params){ .mem_size = 4 << 20 });
    assert(ctx);
    struct ggml_tensor *a = ggml_new_tensor_3d(ctx, GGML_TYPE_F32, width, 3, 2);
    for (int i = 0; i < 6*width; ++i)
        ((float *)a->data)[i] = i-1.5f;
    struct ggml_tensor *out = ggml_repeat_4d(ctx, a, 128*width, 6, 6, 2);
    run(ctx, out);
    for (int z = 0; z < 12; ++z)
        for (int y = 0; y < 6; ++y)
            for (int x = 0; x < 128*width; ++x)
                assert(((float *)out->data)[(z*6+y)*128*width+x] ==
                       ((float *)a->data)[(z%2*3+y%3)*width+x%width]);
    ggml_free(ctx);
}

static void residual(void)
{
    enum { dim = 2051, streams = 4, tokens = 3 };
    struct ggml_context *ctx = ggml_init((struct ggml_init_params){ .mem_size = 4 << 20 });
    struct ggml_tensor *x = ggml_new_tensor_2d(ctx, GGML_TYPE_F32, dim, tokens);
    struct ggml_tensor *r = ggml_new_tensor_3d(ctx, GGML_TYPE_F32, dim, streams, tokens);
    struct ggml_tensor *w = ggml_new_tensor_2d(ctx, GGML_TYPE_F32, streams, tokens);
    float *in = x->data, *res = r->data, *weight = w->data;
    for (int i = 0; i < dim*tokens; ++i)
        in[i] = i%dim == 0 ? 0x1.000002p0f : (i%49 - 23)*0.37f;
    for (int i = 0; i < streams*tokens; ++i)
        weight[i] = i == 0 ? 0x1.fffffcp-1f : (i - 3)*0.21f;
    for (int i = 0; i < dim*streams*tokens; ++i)
        res[i] = i == 0 ? -1.0f : (i%13 - 5)*0.13f;
    struct ggml_tensor *out = ggml_dsv4_hc_post(ctx, x, r, w, NULL);
    run(ctx, out);
    assert(fmaf(in[0], weight[0], res[0]) != 0 && ((float *)out->data)[0] == 0);
    for (int i = 0; i < dim*streams*tokens; ++i) {
        volatile float product = in[i/(dim*streams)*dim + i%dim]*weight[i/dim];
        assert(((float *)out->data)[i] == product + res[i]);
    }
    ggml_free(ctx);
}

static void scatter(enum ggml_type type)
{
    enum { vocab = 1999, rows = 911, cols = 8 };
    struct ggml_context *ctx = ggml_init((struct ggml_init_params){ .mem_size = 4 << 20 });
    struct ggml_tensor *x = ggml_new_tensor_3d(ctx, GGML_TYPE_F32, 1, rows, cols);
    struct ggml_tensor *indices = ggml_new_tensor_1d(ctx, type, rows);
    struct ggml_tensor *logits = ggml_new_tensor_3d(ctx, GGML_TYPE_F32, 1, vocab, cols);
    for (int i = 0; i < rows; ++i) {
        int index = 2*(rows-i)-1;
        if (type == GGML_TYPE_I64)
            ((int64_t *)indices->data)[i] = index;
        else
            ((int32_t *)indices->data)[i] = index;
    }
    for (int i = 0; i < rows*cols; ++i)
        ((float *)x->data)[i] = i-0.5f;
    struct ggml_tensor *out = ggml_set_rows(ctx, ggml_fill(ctx, logits, -INFINITY), x, indices);
    run(ctx, out);
    for (int c = 0; c < cols; ++c)
        for (int i = 0; i < vocab; ++i) {
            float expected = i%2 && i < rows*2 ? c*rows + rows-1-i/2-0.5f : -INFINITY;
            assert(((float *)out->data)[c*vocab+i] == expected);
        }
    ggml_free(ctx);
}

int main(void)
{
    ggml_cpu_init();
    residual();
    scatter(GGML_TYPE_I32);
    scatter(GGML_TYPE_I64);
    broadcast(1);
    broadcast(3);
    for (int count = 255; count <= 257; ++count) {
        rows(count, 1);
        rows(count, 2);
        rows(count, 4);
    }
    puts("row-ops: residual rounding, sparse logits, repeats, lists and masks match");
}
