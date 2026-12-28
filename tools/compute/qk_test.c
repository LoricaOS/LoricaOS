/* Generate the integer weights and their exact answers before packing GGML
 * bytes. The decoder and matmul must each match this independent reference. */
#include "compute.h"
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr, "[COMPUTE] FAIL quant line=%d %s\n", __LINE__, #x); \
    exit(1); \
} } while (0)

struct format {
    unsigned type, bytes, width;
};

static const struct format formats[] = {
    {2, 18, 32}, {6, 22, 32}, {8, 34, 32}, {12, 144, 256}, {14, 210, 256}
};

/* Each scale has exact binary16 value +/-1/16. All sums are representable
 * in binary32 even with the extreme signed group scales of Q6_K. */
static void pack(struct format fmt, unsigned seed, uint8_t *p, float *expected)
{
    float d = seed & 1 ? -0.0625f : 0.0625f;
    memset(p, 0, fmt.bytes);
    p[fmt.type == LC_Q6_K ? 209 : 1] = seed & 1 ? 0xac : 0x2c;
    unsigned scales[8], mins[8];
    if (fmt.type == LC_Q4_K) {
        p[3] = 0x28;  /* dmin = 1/32 */
        for (unsigned j = 0; j < 8; j++) {
            scales[j] = (19*j + 7*seed) & 63;
            mins[j] = (11*j + 29*seed) & 63;
        }
        for (unsigned j = 0; j < 4; j++) {
            p[4+j] = scales[j] | ((scales[j+4] >> 4) << 6);
            p[8+j] = mins[j] | ((mins[j+4] >> 4) << 6);
            p[12+j] = (scales[j+4] & 15) | (mins[j+4] << 4);
        }
    }
    for (unsigned i = 0; i < fmt.width; i++) {
        int q = (i*53 + seed*71 + i/31) & 255;
        if (fmt.type == LC_Q4_K) {
            unsigned g = i/32;
            expected[i] = d * scales[g] * (q & 15) - mins[g] * 0.03125f;
            p[16 + i/64*32 + i%32] |= (q & 15) << (g % 2 * 4);
        } else if (fmt.type == LC_Q6_K) {
            unsigned g = i/16;
            int scale = (int)((g * 71 + seed * 29) & 255) - 128;
            expected[i] = d * scale * ((q & 63) - 32);
            p[192 + g] = (uint8_t)scale;
            p[i/128*64 + i%64] |= (q & 15) << (i/64 % 2 * 4);
            p[128 + i/128*32 + i%32] |= ((q >> 4) & 3) << (i/32 % 4 * 2);
        } else if (fmt.type == LC_Q8_0) {
            expected[i] = d * (q - 128);
            p[2+i] = (uint8_t)(q - 128);
        } else {
            int five = fmt.type == LC_Q5_0;
            expected[i] = d * (five ? (q & 31) - 16 : (q & 15) - 8);
            if (five)
                p[2 + i/8] |= ((q >> 4) & 1) << (i % 8);
            p[fmt.bytes - 16 + i%16] |= (q & 15) << (i/16*4);
        }
    }
}

static void check(lc_pool *pool, struct format fmt, unsigned k, unsigned m)
{
    enum { N = 7 };
    size_t stride = fmt.bytes * (k / fmt.width);
    CHECK(lc_row_bytes(fmt.type, k) == stride);
    /* Exercise unaligned reads and a final block ending at the allocation. */
    uint8_t *w = malloc(1 + N * stride);
    float *a = malloc(m*k*sizeof(float)), *row = malloc(k*sizeof(float));
    float *decoded = malloc(k*sizeof(float));
    float out[2 + 5*N], want[5*N];
    CHECK(w && a && row && decoded);
    for (unsigned i = 0; i < m*k; i++)
        a[i] = (int)((i * 7 + i / 17) % 3) - 1;
    for (unsigned j = 0; j < N; j++) {
        uint8_t *p = w + 1 + j * stride;
        for (unsigned b = 0; b < k / fmt.width; b++)
            pack(fmt, j*31 + b, p + b*fmt.bytes, row + b*fmt.width);
        CHECK(!lc_dequantize(fmt.type, p, decoded, k));
        for (unsigned t = 0; t < k; t++)
            CHECK(decoded[t] == row[t]);
        for (unsigned r = 0; r < m; r++) {
            double sum = 0;
            for (unsigned t = 0; t < k; t++)
                sum += a[r*k+t] * row[t];
            want[r*N+j] = (float)sum;
        }
    }
    for (unsigned i = 0; i < 2 + m*N; i++)
        out[i] = -123.456f;
    CHECK(!lc_gemm_quant(pool, fmt.type, a, w+1, out+1, m, N, k));
    CHECK(out[0] == -123.456f && out[m*N+1] == -123.456f);
    for (unsigned i = 0; i < m*N; i++)
        CHECK(out[1+i] == want[i]);
    CHECK(lc_gemm_quant(pool, fmt.type, a, w+1, a, m, N, k) == EINVAL);
    CHECK(lc_gemm_quant(pool, fmt.type, a, w+1, out+1, m, SIZE_MAX, k) == EOVERFLOW);
    CHECK(lc_dequantize(fmt.type, row, row, k) == EINVAL);
    free(decoded);
    free(row);
    free(a);
    free(w);
}

int lc_qk_test(void)
{
    const char *names[] = {"auto", "scalar", "avx2", "avx512"};
    static const unsigned rows[] = {1, 2, 5};
    for (enum lc_backend backend = LC_SCALAR; backend <= LC_AVX512; backend++) {
        unsigned products = 0;
        for (unsigned threads = 1; threads <= 4; threads += 3) {
            lc_pool *pool;
            int err = lc_pool_create(&pool, threads, backend);
            if (err == ENOTSUP && threads == 1 && backend != LC_SCALAR)
                break;
            CHECK(!err && lc_pool_backend(pool) == backend);
            /* Keep buffers disjoint and large enough to expose accidental
             * acceptance of a dense matrix or a padded final block. */
            float input[256] = {0}, packed[256] = {0}, output[256] = {42};
            CHECK(!lc_row_bytes(0, 256) && !lc_row_bytes(99, 256));
            CHECK(lc_gemm_quant(pool, 0, input, packed, output, 1, 1, 256) == EINVAL);
            CHECK(lc_gemm_quant(pool, 99, input, packed, output, 1, 1, 256) == EINVAL);
            CHECK(lc_dequantize(99, packed, output, 256) == EINVAL);
            for (unsigned f = 0; f < sizeof(formats)/sizeof(*formats); f++) {
                struct format fmt = formats[f];
                unsigned bad = fmt.width == 256 ? 32 : 31;
                CHECK(!lc_row_bytes(fmt.type, bad) && !lc_row_bytes(fmt.type, 0));
                CHECK(!lc_row_bytes(fmt.type, SIZE_MAX - 255));
                CHECK(lc_dequantize(fmt.type, packed, output, bad) == EINVAL);
                CHECK(lc_gemm_quant(pool, fmt.type, input, packed, output, 1, 1, bad) == EINVAL);
                unsigned cols[] = {fmt.width, fmt.width == 256 ? 768 : 1376, 2048};
                for (unsigned j = 0; j < 3; j++)
                    for (unsigned r = 0; r < 3; r++) {
                        check(pool, fmt, cols[j], rows[r]);
                        products++;
                    }
            }
            CHECK(output[0] == 42);
            lc_pool_destroy(pool);
        }
        if (products)
            fprintf(stderr, "[COMPUTE] quant backend=%s products=%u\n", names[backend], products);
    }
    return 0;
}

#ifndef LC_TEST_EMBEDDED
int main(void) { return lc_qk_test(); }
#endif
