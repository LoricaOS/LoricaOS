/* Match the AVX2 reference for independent Q8_0 column reductions.
 * Compile using the same includes and GGML libraries as expert-test.c. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "ggml-cpu.h"
#include "../../ports/llama/q8-columns.h"

static unsigned seed = 928471;
static unsigned random_bits(void)
{
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return seed;
}

int main(void)
{
    enum { ROWS = 113, K = 64, LDA = K+1, LDB = K+2, LDC = ROWS+3 };
    static block_q8_0 a[ROWS*LDA], b[9*LDB];
    static float result[9*LDC], reference[9*LDC];
    struct ggml_compute_params p = { .nth = 11 };
    ggml_cpu_init();
    ggml_vec_dot_t dot = ggml_get_type_traits_cpu(GGML_TYPE_Q8_0)->vec_dot;
    for (int i = 0; i < ROWS*LDA; ++i) {
        a[i].d = 0x1000 + (random_bits() & 4095);
        for (int j = 0; j < 32; ++j)
            a[i].qs[j] = (int8_t)random_bits();
    }
    for (int i = 0; i < 9*LDB; ++i) {
        b[i].d = 0x2000 + (random_bits() & 4095);
        for (int j = 0; j < 32; ++j)
            b[i].qs[j] = (int)(random_bits()%255)-127;
    }
#define VERIFY(n, type) q8_verify(&p, ROWS, n, K, a, LDA, b, LDB, result, LDC, GGML_TYPE_Q8_0, type, GGML_TYPE_F32)
    assert(!VERIFY(1, GGML_TYPE_Q8_0) && !VERIFY(10, GGML_TYPE_Q8_0));
    assert(!VERIFY(2, GGML_TYPE_F32));
    if (!q8_vnni_available()) {
        assert(!VERIFY(2, GGML_TYPE_Q8_0));
        puts("q8-columns: fallback only, AVX512VL/VNNI unavailable");
        return 0;
    }
    for (int n = 2; n <= 9; ++n) {
        memset(result, 0xff, sizeof result);
        memset(reference, 0xff, sizeof reference);
        for (int c = 0; c < n; ++c)
            for (int r = 0; r < ROWS; ++r)
                dot(32*K, reference+c*LDC+r, 0, a+r*LDA, 0, b+c*LDB, 0, 1);
        for (p.ith = 0; p.ith < p.nth; ++p.ith)
            assert(VERIFY(n, GGML_TYPE_Q8_0));
        assert(!memcmp(reference, result, sizeof result));
    }
    puts("q8-columns: 2..9 columns, padded strides, 11 shards matched GGML");
    return 0;
}
