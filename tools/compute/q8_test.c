#include "compute.h"
#include <errno.h>
#include <stdint.h>
#include <stdio.h>

/* One exact power of two per column. Alternating the sign per block keeps
 * reference sums integral and independent of the SIMD reduction order. */
static const struct { uint16_t bits; float value; } scales[] = {
    {0x0001, 0x1p-24f}, {0x0400, 0x1p-14f}, {0x8000, -0.f},
    {0x3000, 0.125f}, {0xbc00, -1.f}, {0x7800, 32768.f}, {0x4000, 2.f}
};

static int check(lc_pool *pool, unsigned m, unsigned k)
{
    enum { N = sizeof(scales) / sizeof(*scales) };
    unsigned blocks = (k + 31) / 32;
    uint8_t storage[1 + N * blocks * 34], *p = storage + 1;
    float input[1 + m*k], *a = input + 1, output[2 + m*N];
    int expected[5*N] = {0};
    for (unsigned i = 0; i < m*k; i++)
        a[i] = (int)(i % 7) - 3;
    for (unsigned i = 0; i < 2 + m*N; i++)
        output[i] = -123.5f;
    for (unsigned col = 0; col < N; col++) {
        for (unsigned b = 0; b < blocks; b++, p += 34) {
            uint16_t bits = scales[col].bits ^ ((b & 1) << 15);
            p[0] = bits;
            p[1] = bits >> 8;
            for (unsigned j = 0; j < 32; j++) {
                unsigned i = b*32 + j;
                /* Includes -128 and 127. Poison unused tail positions. */
                int q = (int)((i*17 + col*53) & 255) - 128;
                p[2+j] = i < k ? (uint8_t)q : 0x7f;
                if (i >= k) continue;
                for (unsigned r = 0; r < m; r++)
                    expected[r*N+col] += (int)a[r*k+i] * ((b & 1) ? -q : q);
            }
        }
    }
    if (lc_gemm_q8(pool, a, storage + 1, output + 1, m, N, k) ||
        output[0] != -123.5f || output[1 + m*N] != -123.5f)
        return 1;
    for (unsigned i = 0; i < m*N; i++) {
        float want = expected[i] * scales[i % N].value;
        if (output[i+1] != want) {
            fprintf(stderr, "q8 m=%u k=%u index=%u expected %g, got %g\n", m, k, i, want, output[i+1]);
            return 1;
        }
    }
    return 0;
}

int lc_q8_test(void)
{
    const char *names[] = {"auto", "scalar", "avx2", "avx512"};
    for (enum lc_backend backend = LC_SCALAR; backend <= LC_AVX512; backend++) {
        lc_pool *pool;
        int rc = lc_pool_create(&pool, 4, backend);
        if (rc == ENOTSUP && backend != LC_SCALAR) continue;
        if (rc) return 1;
        rc = lc_pool_backend(pool) != backend;
        for (unsigned m = 1; m <= 5 && !rc; m++)
            for (unsigned k = 1; k <= 289 && !rc; k++)
                rc = check(pool, m, k);
        lc_pool_destroy(pool);
        if (rc) return 1;
        fprintf(stderr, "[COMPUTE] q8-tail backend=%s products=1445\n", names[backend]);
    }
    return 0;
}

#ifndef LC_TEST_EMBEDDED
int main(void) { return lc_q8_test(); }
#endif
