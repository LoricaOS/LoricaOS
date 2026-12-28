/* GGML Q4_0 stores 32 weights per block. Bytes 0..1 hold a signed binary16
 * scale, bytes 2..17 hold weights 0..15 low and weights 16..31 high. */
#include "kernels.h"
#include "quant.h"

/* Also handles the final partial block in both SIMD paths. Its unused
 * nibbles need not be zero and the activation has no padding. */
static float scalar_block(const float *a, const uint8_t *block, size_t len, float sum)
{
    float d = lc_block_scale(block);
    for (size_t i = 0; i < len; i++) {
        int q = (block[2 + (i & 15)] >> (i < 16 ? 0 : 4)) & 15;
        sum += a[i] * (d * (q - 8));
    }
    return sum;
}

void lc_q4_scalar(const float *a, const void *b, float *c, size_t m, size_t n, size_t k)
{
    for (size_t row = 0; row < m; row++) {
        const uint8_t *p = b;
        for (size_t col = 0; col < n; col++) {
            float sum = 0;
            for (size_t i = 0; i < k; i += 32, p += 18)
                sum = scalar_block(a + row*k + i, p, k - i < 32 ? k - i : 32, sum);
            c[row*n + col] = sum;
        }
    }
}

#ifdef __x86_64__
#include <immintrin.h>

#define AVX2 __attribute__((target("avx2,fma,f16c")))
#define AVX512 __attribute__((target("avx512f,avx512bw,fma,f16c,avx2")))

static inline AVX2 __m256 unpack8(__m128i q, __m256 scale)
{
    return _mm256_mul_ps(_mm256_cvtepi32_ps(_mm256_cvtepi8_epi32(q)), scale);
}

static inline AVX2 float sum8(__m256 v)
{
    __m128 f = _mm_add_ps(_mm256_castps256_ps128(v), _mm256_extractf128_ps(v, 1));
    f = _mm_add_ps(f, _mm_movehl_ps(f, f));
    return _mm_cvtss_f32(_mm_add_ss(f, _mm_movehdup_ps(f)));
}

/* Decode each packed weight once for two activation rows when available.
 * The single-row case is the usual matrix-vector product during decode. */
AVX2 void lc_q4_avx2(const float *a, const void *b, float *c, size_t m, size_t n, size_t k)
{
    const __m128i mask = _mm_set1_epi8(15), bias = _mm_set1_epi8(8);
    for (size_t row = 0; row < m; row += 2) {
        const float *x = a + row*k;
        const uint8_t *p = b;
        int pair = row + 1 < m;
        for (size_t col = 0; col < n; col++) {
            __m256 u = _mm256_setzero_ps(), v = u, s = u, t = u;
            size_t i = 0;
            for (; k - i >= 32; i += 32, p += 18) {
                __m256 d = _mm256_set1_ps(_cvtsh_ss(scale_bits(p)));
                __m128i q = _mm_loadu_si128((const __m128i *)(p + 2));
                __m128i lo = _mm_sub_epi8(_mm_and_si128(q, mask), bias);
                __m128i hi = _mm_sub_epi8(_mm_and_si128(_mm_srli_epi16(q, 4), mask), bias);
                for (size_t j = i; j < i + 16; j += 8) {
                    __m256 l = unpack8(lo, d), h = unpack8(hi, d);
                    u = _mm256_fmadd_ps(_mm256_loadu_ps(x + j), l, u);
                    v = _mm256_fmadd_ps(_mm256_loadu_ps(x + j + 16), h, v);
                    if (pair) {
                        s = _mm256_fmadd_ps(_mm256_loadu_ps(x + k + j), l, s);
                        t = _mm256_fmadd_ps(_mm256_loadu_ps(x + k + j + 16), h, t);
                    }
                    lo = _mm_srli_si128(lo, 8);
                    hi = _mm_srli_si128(hi, 8);
                }
            }
            float y = sum8(_mm256_add_ps(u, v));
            float z = pair ? sum8(_mm256_add_ps(s, t)) : 0;
            if (i < k) {
                y = scalar_block(x + i, p, k - i, y);
                if (pair) z = scalar_block(x + k + i, p, k - i, z);
                p += 18;
            }
            c[row*n + col] = y;
            if (pair) c[(row+1)*n + col] = z;
        }
    }
}

AVX512 void lc_q4_avx512(const float *a, const void *b, float *c, size_t m, size_t n, size_t k)
{
    const __m128i mask = _mm_set1_epi8(15), bias = _mm_set1_epi8(8);
    for (size_t row = 0; row < m; row += 2) {
        const float *x = a + row*k;
        const uint8_t *p = b;
        int pair = row + 1 < m;
        for (size_t col = 0; col < n; col++) {
            __m512 u = _mm512_setzero_ps(), v = u, s = u, t = u;
            size_t i = 0;
            for (; k - i >= 32; i += 32, p += 18) {
                __m512 d = _mm512_set1_ps(_cvtsh_ss(scale_bits(p)));
                __m128i q = _mm_loadu_si128((const __m128i *)(p + 2));
                __m128i lo = _mm_sub_epi8(_mm_and_si128(q, mask), bias);
                __m128i hi = _mm_sub_epi8(_mm_and_si128(_mm_srli_epi16(q, 4), mask), bias);
                __m512 l = _mm512_mul_ps(_mm512_cvtepi32_ps(_mm512_cvtepi8_epi32(lo)), d);
                __m512 h = _mm512_mul_ps(_mm512_cvtepi32_ps(_mm512_cvtepi8_epi32(hi)), d);
                u = _mm512_fmadd_ps(_mm512_loadu_ps(x + i), l, u);
                v = _mm512_fmadd_ps(_mm512_loadu_ps(x + i + 16), h, v);
                if (pair) {
                    s = _mm512_fmadd_ps(_mm512_loadu_ps(x + k + i), l, s);
                    t = _mm512_fmadd_ps(_mm512_loadu_ps(x + k + i + 16), h, t);
                }
            }
            float y = _mm512_reduce_add_ps(_mm512_add_ps(u, v));
            float z = pair ? _mm512_reduce_add_ps(_mm512_add_ps(s, t)) : 0;
            if (i < k) {
                y = scalar_block(x + i, p, k - i, y);
                if (pair) z = scalar_block(x + k + i, p, k - i, z);
                p += 18;
            }
            c[row*n + col] = y;
            if (pair) c[(row+1)*n + col] = z;
        }
    }
}
#endif
