#ifndef LORICA_Q8_COLUMNS_H
#define LORICA_Q8_COLUMNS_H

/* Short draft windows need precisely the same reductions as single-row
 * GGML AVX2. Reuse each weight block while updating independent columns. */
#include <immintrin.h>
#include "ggml-cpu-impl.h"
#include "ggml-quants.h"

#define DRAFT_VNNI __attribute__((target("avx2,fma,f16c,avx512vl,avx512vnni,prefer-vector-width=256")))

DRAFT_VNNI static inline __attribute__((always_inline))
void q8_columns(int64_t begin, int64_t end, int cols, int64_t blocks,
                const block_q8_0 *a, int64_t lda, const block_q8_0 *b, int64_t ldb, float *out, int64_t ldc)
{
    for (int64_t row = begin; row < end; ++row) {
        __m256 acc[9] = {0};
        for (int64_t i = 0; i < blocks; ++i) {
            const block_q8_0 *w = a + row*lda + i;
            const __m256i x = _mm256_loadu_si256((const __m256i *)w->qs);
            const __m256i mag = _mm256_sign_epi8(x, x);
            const float d = _cvtsh_ss(w->d);
            for (int c = 0; c < cols; ++c) {
                const block_q8_0 *in = b + c*ldb + i;
                const __m256i y = _mm256_loadu_si256((const __m256i *)in->qs);
                const __m256i v = _mm256_dpbusd_epi32(_mm256_setzero_si256(), mag, _mm256_sign_epi8(y, x));
                const __m256 scale = _mm256_set1_ps(d * _cvtsh_ss(in->d));
                acc[c] = _mm256_fmadd_ps(scale, _mm256_cvtepi32_ps(v), acc[c]);
            }
        }
        for (int c = 0; c < cols; ++c) {
            __m128 s = _mm_add_ps(_mm256_extractf128_ps(acc[c], 1), _mm256_castps256_ps128(acc[c]));
            s = _mm_add_ps(s, _mm_movehl_ps(s, s));
            out[c*ldc+row] = _mm_cvtss_f32(_mm_add_ss(s, _mm_movehdup_ps(s)));
        }
    }
}

DRAFT_VNNI static bool q8_vnni_rows(int64_t lo, int64_t hi, int64_t n, int64_t k,
                                  const void *a, int64_t lda, const void *b, int64_t ldb, void *out, int64_t ldc)
{
#define Q8_CASE(N) case N: q8_columns(lo, hi, N, k, a, lda, b, ldb, out, ldc); return true
    switch (n) {
        Q8_CASE(1); Q8_CASE(2); Q8_CASE(3); Q8_CASE(4); Q8_CASE(5);
        Q8_CASE(6); Q8_CASE(7); Q8_CASE(8); Q8_CASE(9);
        default: return false;
    }
#undef Q8_CASE
}
#undef DRAFT_VNNI

static inline int q8_vnni_available(void)
{
    /* GCC's x86 CPU feature mask also accounts for OSXSAVE and XCR0.
     * Do not enter the targeted function before checking that mask. */
    return __builtin_cpu_supports("avx2") && __builtin_cpu_supports("fma") &&
           __builtin_cpu_supports("f16c") && __builtin_cpu_supports("avx512vl") &&
           __builtin_cpu_supports("avx512vnni");
}

static inline bool q8_verify(const struct ggml_compute_params *p,
                             int64_t m, int64_t n, int64_t k,
                             const void *a, int64_t lda, const void *b, int64_t ldb,
                             void *out, int64_t ldc, int ta, int tb, int tc)
{
    if (ta != GGML_TYPE_Q8_0 || tb != GGML_TYPE_Q8_0 || tc != GGML_TYPE_F32 ||
        n < 1 || n > 9 || m <= 0 || k <= 0 || lda < k || ldb < k || ldc < m ||
        !q8_vnni_available())
        return false;
    return q8_vnni_rows(p->ith*m / p->nth, (p->ith+1)*m / p->nth, n, k,
                        a, lda, b, ldb, out, ldc);
}
#endif
