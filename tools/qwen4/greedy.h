#ifndef LORICA_GREEDY_H
#define LORICA_GREEDY_H

#include <math.h>
#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
#include <immintrin.h>

/* The target vocabulary is nearly a MiB of logits. Reduce values in
 * parallel, then locate the first matching token to preserve tie order.
 * Reject *any* nonfinite logit, even in a lane that later gets replaced. */
__attribute__((target("avx2")))
static int greedy_avx2(const float *x, int n)
{
    const __m256i exp = _mm256_set1_epi32(0x7f800000);
    __m256i invalid = _mm256_setzero_si256();
    __m256 vmax = _mm256_set1_ps(-INFINITY);
    int end = n & ~7;
    for (int i = 0; i < end; i += 8) {
        __m256 v = _mm256_loadu_ps(x + i);
        __m256i e = _mm256_and_si256(exp, _mm256_castps_si256(v));
        invalid = _mm256_or_si256(invalid, _mm256_cmpeq_epi32(e, exp));
        vmax = _mm256_max_ps(vmax, v);
    }
    if (!_mm256_testz_si256(invalid, invalid))
        return -1;
    float lanes[8];
    _mm256_storeu_ps(lanes, vmax);
    float best = lanes[0];
    for (int i = 1; i < 8; ++i)
        if (lanes[i] > best)
            best = lanes[i];
    int tail = -1;
    for (int i = end; i < n; ++i) {
        if (!isfinite(x[i]))
            return -1;
        if (x[i] > best) {
            best = x[i];
            tail = i;
        }
    }
    if (tail >= 0)
        return tail;
    vmax = _mm256_set1_ps(best);
    for (int i = 0; i < end; i += 8) {
        unsigned matches = _mm256_movemask_ps(_mm256_cmp_ps(_mm256_loadu_ps(x + i), vmax, _CMP_EQ_OQ));
        if (matches)
            return i + __builtin_ctz(matches);
    }
    return -1;
}
#endif

static int greedy_token(const float *x, int n)
{
    if (!x || n <= 0)
        return -1;
#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
    if (n >= 32 && __builtin_cpu_supports("avx2"))
        return greedy_avx2(x, n);
#endif
    int best = 0;
    for (int i = 0; i < n; ++i) {
        if (!isfinite(x[i]))
            return -1;
        if (x[i] > x[best])
            best = i;
    }
    return best;
}

#endif
