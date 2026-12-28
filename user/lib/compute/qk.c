/* GGML K-quant blocks each cover 256 weights. Read fields as bytes so an
 * unaligned buffer is valid, including after a 210-byte Q6_K block. */
#include "compute.h"
#include "kernels.h"
#include "quant.h"

#include <errno.h>

/* Some Q4_K_M files use Q5_0 for projections too narrow for K blocks.
 * Q5_0 packs one high bit per element before the 16 paired nibbles. */
static inline __attribute__((always_inline)) void unpack_q5(const uint8_t *p, float *out)
{
    float d = lc_block_scale(p);
    for (unsigned i = 0; i < 32; i++) {
        int lo = (p[6 + i % 16] >> (i / 16 * 4)) & 15;
        int hi = (p[2 + i / 8] >> (i % 8)) & 1;
        out[i] = d * ((lo | (hi << 4)) - 16);
    }
}

/* Eight 32-value groups. The first eight bytes of metadata hold the
 * low six bits of four scales and four minima. Their top bits complete
 * the eight four-bit fields stored in the final four bytes. */
static inline __attribute__((always_inline)) void unpack_q4k(const uint8_t *p, float *out)
{
    float d = lc_block_scale(p), dmin = lc_block_scale(p + 2);
    const uint8_t *s = p + 4;
    for (unsigned g = 0; g < 8; g++) {
        unsigned scale, min;
        if (g < 4) {
            scale = s[g] & 63;
            min = s[g + 4] & 63;
        } else {
            scale = (s[g + 4] & 15) | ((s[g - 4] >> 6) << 4);
            min = (s[g + 4] >> 4) | ((s[g] >> 6) << 4);
        }
        float mul = d * scale, sub = dmin * min;
        const uint8_t *q = p + 16 + (g / 2) * 32;
        unsigned shift = (g % 2) * 4;
        for (unsigned j = 0; j < 32; j++)
            out[g * 32 + j] = mul * ((q[j] >> shift) & 15) - sub;
    }
}

/* Each half of Q6_K interleaves four sets of 32 values. The low nibbles
 * alternate between two banks, the high two bits share a single bank.
 * The scale changes every 16 values, with no minimum term. */
static inline __attribute__((always_inline)) void unpack_q6k(const uint8_t *p, float *out)
{
    float d = lc_block_scale(p + 208);
    for (unsigned g = 0; g < 16; g++) {
        const uint8_t *low = p + (g / 8) * 64 + (g % 4) * 16;
        const uint8_t *high = p + 128 + (g / 8) * 32 + (g % 2) * 16;
        unsigned lo_shift = (g / 4 % 2) * 4, hi_shift = (g / 2 % 4) * 2;
        float mul = d * (int8_t)p[192 + g];
        for (unsigned j = 0; j < 16; j++) {
            int lo = (low[j] >> lo_shift) & 15;
            int hi = (high[j] >> hi_shift) & 3;
            out[g * 16 + j] = mul * ((lo | (hi << 4)) - 32);
        }
    }
}

int lc_dequantize(unsigned type, const void *row, float *out, size_t k)
{
    size_t bytes = lc_row_bytes(type, k);
    if (!row || !out || !bytes || lc_overlaps(row, bytes, out, k * sizeof(float)))
        return EINVAL;

    const uint8_t *p = row;
    switch (type) {
    case LC_Q5_0:
        for (size_t i = 0; i < k; i += 32, p += 22)
            unpack_q5(p, out + i);
        break;
    case LC_Q4_0:
        for (size_t i = 0; i < k; i += 32, p += 18) {
            float d = lc_block_scale(p);
            for (unsigned j = 0; j < 16; j++) {
                out[i + j] = d * ((p[2 + j] & 15) - 8);
                out[i + j + 16] = d * ((p[2 + j] >> 4) - 8);
            }
        }
        break;
    case LC_Q8_0:
        for (size_t i = 0; i < k; i += 32, p += 34) {
            float d = lc_block_scale(p);
            for (unsigned j = 0; j < 32; j++)
                out[i + j] = d * (int8_t)p[2 + j];
        }
        break;
    case LC_Q4_K:
        for (size_t i = 0; i < k; i += 256, p += 144)
            unpack_q4k(p, out + i);
        break;
    case LC_Q6_K:
        for (size_t i = 0; i < k; i += 256, p += 210)
            unpack_q6k(p, out + i);
        break;
    default: return EINVAL;
    }
    return 0;
}

typedef float dot_fn(const float *x, const float *w, unsigned count, float sum);

static inline float dot(const float *x, const float *w, unsigned count, float sum)
{
    for (unsigned i = 0; i < count; i++)
        sum += x[i] * w[i];
    return sum;
}

#ifdef __x86_64__
#include <immintrin.h>
#define AVX2 __attribute__((target("avx2,fma,f16c")))
#define AVX512 __attribute__((target("avx512f,avx512bw,fma,f16c,avx2")))

static inline AVX2 float dot_avx2(const float *x, const float *w, unsigned count, float sum)
{
    __m256 acc[4] = {0};
    for (unsigned i = 0; i < count; i += 32)
        for (unsigned j = 0; j < 4; j++)
            acc[j] = _mm256_fmadd_ps(_mm256_loadu_ps(x + i + 8*j),
                                     _mm256_loadu_ps(w + i + 8*j), acc[j]);
    __m256 y = _mm256_add_ps(_mm256_add_ps(acc[0], acc[1]), _mm256_add_ps(acc[2], acc[3]));
    __m128 f = _mm_add_ps(_mm256_castps256_ps128(y), _mm256_extractf128_ps(y, 1));
    f = _mm_add_ps(f, _mm_movehl_ps(f, f));
    return sum + _mm_cvtss_f32(_mm_add_ss(f, _mm_movehdup_ps(f)));
}

static inline AVX512 float dot_avx512(const float *x, const float *w, unsigned count, float sum)
{
    __m512 a = _mm512_setzero_ps(), b = a;
    for (unsigned i = 0; i < count; i += 32) {
        a = _mm512_fmadd_ps(_mm512_loadu_ps(x + i), _mm512_loadu_ps(w + i), a);
        b = _mm512_fmadd_ps(_mm512_loadu_ps(x + i + 16), _mm512_loadu_ps(w + i + 16), b);
    }
    return sum + _mm512_reduce_add_ps(_mm512_add_ps(a, b));
}
#endif

/* Decode once per block for the entire batch. No expanded model or row-
 * sized allocation is needed, including in the single-token path. */
static inline __attribute__((always_inline)) void
product(unsigned type, const float *a, const uint8_t *weights, float *c,
        size_t m, size_t n, size_t k, dot_fn *accumulate)
{
    float block[256];
    unsigned count = type == LC_Q5_0 ? 32 : 256;
    for (size_t j = 0; j < n; j++) {
        for (size_t i = 0; i < k; i += count) {
            if (type == LC_Q5_0) {
                unpack_q5(weights, block);
                weights += 22;
            } else if (type == LC_Q4_K) {
                unpack_q4k(weights, block);
                weights += 144;
            } else {
                unpack_q6k(weights, block);
                weights += 210;
            }
            for (size_t r = 0; r < m; r++) {
                const float *x = a + r*k + i;
                float y = i ? c[r*n + j] : 0;
                c[r*n + j] = accumulate(x, block, count, y);
            }
        }
    }
}

#ifdef __x86_64__
/* Inline the decoder into each target so the compiler can vectorize the
 * packed byte operations with that target's instruction set too. */
static AVX2 void avx2(unsigned type, const float *a, const uint8_t *w, float *c,
                      size_t m, size_t n, size_t k)
{
    product(type, a, w, c, m, n, k, dot_avx2);
}

static AVX512 void avx512(unsigned type, const float *a, const uint8_t *w, float *c,
                          size_t m, size_t n, size_t k)
{
    product(type, a, w, c, m, n, k, dot_avx512);
}
#endif

void lc_qk_gemm(enum lc_backend backend, unsigned type, const float *a, const uint8_t *w,
                float *c, size_t m, size_t n, size_t k)
{
#ifdef __x86_64__
    if (backend == LC_AVX512) {
        avx512(type, a, w, c, m, n, k);
        return;
    }
    if (backend == LC_AVX2) {
        avx2(type, a, w, c, m, n, k);
        return;
    }
#else
    (void)backend;
#endif
    product(type, a, w, c, m, n, k, dot);
}
