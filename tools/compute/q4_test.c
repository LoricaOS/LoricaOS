// cc -O3 -pthread -Iuser/lib/compute user/lib/compute/*.c tools/compute/q4_test.c -o q4_test
#include "compute.h"
#include <errno.h>
#include <stdint.h>
#include <stdio.h>

/* One scale magnitude per output column, including both binary16 subnormal
 * limits and the largest finite value. Flip its sign every block. The dot
 * products stay below 2^24 units of the scale's least significant bit, so
 * even a different SIMD reduction order must produce an exact answer. */
static const struct { uint16_t bits; float value; } scales[] = {
    {0x8001, -0x1p-24f}, {0x03ff, 1023 * 0x1p-24f}, {0x0400, 0x1p-14f},
    {0x8000, -0.f}, {0x2900, 0.0390625f}, {0xbc01, -1.0009765625f}, {0x7bff, 65504.f}
};

static int check(lc_pool *pool, unsigned m, unsigned k)
{
    enum { N = sizeof(scales) / sizeof(*scales) };
    unsigned blocks = (k + 31) / 32;
    uint8_t storage[1 + N * blocks * 18], *p = storage + 1;
    float input[1 + m*k], *a = input + 1, output[2 + m*N];
    int expected[5*N] = {0};
    for (unsigned i = 0; i < m*k; i++) a[i] = (int)(i % 5) - 2;
    for (unsigned i = 0; i < 2 + m*N; i++) output[i] = -123.5f;
    for (unsigned col = 0; col < N; col++) {
        for (unsigned b = 0; b < blocks; b++, p += 18) {
            uint16_t bits = scales[col].bits ^ ((b & 1) << 15);
            p[0] = bits;
            p[1] = bits >> 8;
            for (unsigned j = 0; j < 16; j++) {
                int low = (col + 3*j + b) % 16;
                int high = (col + 7*j + 5*b + 4) % 16;
                p[2+j] = low | (high << 4);
                unsigned i = b*32 + j;
                for (unsigned r = 0; r < m; r++) {
                    int term = 0;
                    if (i < k) term += (int)a[r*k+i] * (low - 8);
                    if (i+16 < k) term += (int)a[r*k+i+16] * (high - 8);
                    expected[r*N+col] += (b & 1) ? -term : term;
                }
            }
        }
    }
    if (lc_gemm_q4(pool, a, storage + 1, output + 1, m, N, k) ||
        output[0] != -123.5f || output[1 + m*N] != -123.5f)
        return 1;
    for (unsigned i = 0; i < m*N; i++) {
        float want = expected[i] * scales[i % N].value;
        if (output[i+1] != want) {
            fprintf(stderr, "m=%u k=%u index=%u expected %g, got %g\n", m, k, i, want, output[i+1]);
            return 1;
        }
    }
    return 0;
}

int lc_q4_test(void)
{
    const char *names[] = {"auto", "scalar", "avx2", "avx512"};
    for (enum lc_backend backend = LC_SCALAR; backend <= LC_AVX512; backend++) {
        lc_pool *pool;
        int rc = lc_pool_create(&pool, 1, backend);
        if (rc == ENOTSUP && backend != LC_SCALAR) continue;
        if (rc) return 1;
        rc = lc_pool_backend(pool) != backend;
        for (unsigned m = 1; m <= 5 && !rc; m++)
            for (unsigned k = 1; k <= 289 && !rc; k++)
                rc = check(pool, m, k);
        lc_pool_destroy(pool);
        if (rc) return 1;
        fprintf(stderr, "[COMPUTE] q4-tail backend=%s products=1445\n", names[backend]);
    }
    return 0;
}

#ifndef LC_TEST_EMBEDDED
int main(void) { return lc_q4_test(); }
#endif
