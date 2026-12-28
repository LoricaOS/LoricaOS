/* GGML Q8_0 weight rows. Each 32 signed bytes share a binary16 scale.
 * A partial final block is stored in full, but the input has no padding. */
#include "kernels.h"
#include "quant.h"

static float add_tail(const float *x, const uint8_t *p, size_t len, float sum)
{
    float scale = lc_block_scale(p);
    for (size_t i = 0; i < len; i++)
        sum += x[i] * (scale * (int8_t)p[i + 2]);
    return sum;
}

void lc_q8_scalar(const float *a, const void *b, float *c, size_t m, size_t n, size_t k)
{
    for (size_t r = 0; r < m; r++) {
        const uint8_t *p = b;
        for (size_t j = 0; j < n; j++) {
            float y = 0;
            for (size_t i = 0; i < k; i += 32, p += 34)
                y = add_tail(a + r*k + i, p, k-i < 32 ? k-i : 32, y);
            c[r*n + j] = y;
        }
    }
}

#ifdef __x86_64__
#include <immintrin.h>

__attribute__((target("avx2,fma,f16c")))
void lc_q8_avx2(const float *a, const void *b, float *c, size_t m, size_t n, size_t k)
{
    for (size_t r = 0; r < m; r++) {
        const float *x = a + r*k;
        const uint8_t *p = b;
        for (size_t j = 0; j < n; j++) {
            __m256 acc[4] = {0};
            size_t i = 0;
            for (; k-i >= 32; i += 32, p += 34) {
                __m256 d = _mm256_set1_ps(_cvtsh_ss(scale_bits(p)));
                for (int v = 0; v < 4; v++) {
                    __m128i bytes = _mm_loadl_epi64((const __m128i *)(p + 2 + 8*v));
                    __m256 q = _mm256_cvtepi32_ps(_mm256_cvtepi8_epi32(bytes));
                    __m256 input = _mm256_loadu_ps(x + i + 8*v);
                    acc[v] = _mm256_fmadd_ps(input, _mm256_mul_ps(q, d), acc[v]);
                }
            }
            __m256 sum = _mm256_add_ps(_mm256_add_ps(acc[0], acc[1]),
                                      _mm256_add_ps(acc[2], acc[3]));
            __m128 f = _mm_add_ps(_mm256_castps256_ps128(sum), _mm256_extractf128_ps(sum, 1));
            f = _mm_add_ps(f, _mm_movehl_ps(f, f));
            float y = _mm_cvtss_f32(_mm_add_ss(f, _mm_movehdup_ps(f)));
            if (i < k) {
                y = add_tail(x + i, p, k-i, y);
                p += 34;
            }
            c[r*n + j] = y;
        }
    }
}

__attribute__((target("avx512f,avx512bw,fma,f16c,avx2")))
void lc_q8_avx512(const float *a, const void *b, float *c, size_t m, size_t n, size_t k)
{
    for (size_t r = 0; r < m; r++) {
        const float *x = a + r*k;
        const uint8_t *p = b;
        for (size_t j = 0; j < n; j++) {
            __m512 lo = _mm512_setzero_ps(), hi = lo;
            size_t i = 0;
            for (; k-i >= 32; i += 32, p += 34) {
                __m512 d = _mm512_set1_ps(_cvtsh_ss(scale_bits(p)));
                __m128i l = _mm_loadu_si128((const __m128i *)(p + 2));
                __m128i h = _mm_loadu_si128((const __m128i *)(p + 18));
                __m512 ql = _mm512_cvtepi32_ps(_mm512_cvtepi8_epi32(l));
                __m512 qh = _mm512_cvtepi32_ps(_mm512_cvtepi8_epi32(h));
                lo = _mm512_fmadd_ps(_mm512_loadu_ps(x + i), _mm512_mul_ps(ql, d), lo);
                hi = _mm512_fmadd_ps(_mm512_loadu_ps(x + i + 16), _mm512_mul_ps(qh, d), hi);
            }
            float y = _mm512_reduce_add_ps(_mm512_add_ps(lo, hi));
            if (i < k) {
                y = add_tail(x + i, p, k-i, y);
                p += 34;
            }
            c[r*n + j] = y;
        }
    }
}
#endif
