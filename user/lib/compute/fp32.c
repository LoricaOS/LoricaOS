/* Row-major C = A * B. The dispatcher validates extents and selects the
 * instruction set after checking CPU support and OS vector state. */
#include "kernels.h"

void lc_fp32_scalar(const float *a, const float *b, float *c,
                    size_t m, size_t n, size_t k, size_t ldb)
{
    for (size_t i = 0; i < m; ++i) {
        float *row = c + i * n;
        for (size_t j = 0; j < n; ++j)
            row[j] = 0;
        for (size_t p = 0; p < k; ++p) {
            float x = a[i * k + p];
            for (size_t j = 0; j < n; ++j)
                row[j] += x * b[p * ldb + j];
        }
    }
}

#ifdef __x86_64__
#include <immintrin.h>

#define AVX2   __attribute__((target("avx2,fma")))
#define AVX512 __attribute__((target("avx512f,fma")))

/* QEMU TCG may read beyond a page for the memory operand of vfmaddss
 * or vmaskmovps. Keep partial-vector reads scalar, and both inputs to
 * the FMA in registers. */
AVX2 static inline float scalar_fma(float a, float b, float sum)
{
    __asm__("vfmadd231ss %2, %1, %0" : "+x"(sum) : "x"(a), "x"(b));
    return sum;
}

/* Specialize both widths from the same loop. Four rows share two
 * contiguous B vectors and eight independent accumulators. The final
 * one to three rows use a one-row specialization. A 128x128 panel
 * keeps the active B data bounded when K is large. */
#define FP32_KERNEL(name, isa, vec, prefix, width)                                        \
isa static inline __attribute__((always_inline))                                          \
void name##_rows(const float *a, const float *b, float *c, size_t rows,                   \
                 size_t n, size_t k, size_t ldb, size_t cols, size_t depth, int first)    \
{                                                                                         \
    size_t j = 0;                                                                         \
    for (; j + 2 * width <= cols; j += 2 * width) {                                       \
        vec lo[4], hi[4];                                                                 \
        for (size_t r = 0; r < rows; ++r) {                                               \
            lo[r] = first ? prefix##_setzero_ps() : prefix##_loadu_ps(c + r*n + j);       \
            hi[r] = first ? prefix##_setzero_ps() : prefix##_loadu_ps(c + r*n + j + width);\
        }                                                                                 \
        for (size_t p = 0; p < depth; ++p) {                                              \
            vec b0 = prefix##_loadu_ps(b + p*ldb + j);                                    \
            vec b1 = prefix##_loadu_ps(b + p*ldb + j + width);                            \
            for (size_t r = 0; r < rows; ++r) {                                           \
                vec x = prefix##_set1_ps(a[r*k + p]);                                     \
                lo[r] = prefix##_fmadd_ps(x, b0, lo[r]);                                  \
                hi[r] = prefix##_fmadd_ps(x, b1, hi[r]);                                  \
            }                                                                             \
        }                                                                                 \
        for (size_t r = 0; r < rows; ++r) {                                               \
            prefix##_storeu_ps(c + r*n + j, lo[r]);                                       \
            prefix##_storeu_ps(c + r*n + j + width, hi[r]);                               \
        }                                                                                 \
    }                                                                                     \
    if (j + width <= cols) {                                                              \
        vec sum[4];                                                                       \
        for (size_t r = 0; r < rows; ++r)                                                 \
            sum[r] = first ? prefix##_setzero_ps() : prefix##_loadu_ps(c + r*n + j);      \
        for (size_t p = 0; p < depth; ++p) {                                              \
            vec y = prefix##_loadu_ps(b + p*ldb + j);                                     \
            for (size_t r = 0; r < rows; ++r)                                             \
                sum[r] = prefix##_fmadd_ps(prefix##_set1_ps(a[r*k + p]), y, sum[r]);      \
        }                                                                                 \
        for (size_t r = 0; r < rows; ++r)                                                 \
            prefix##_storeu_ps(c + r*n + j, sum[r]);                                      \
        j += width;                                                                       \
    }                                                                                     \
    for (; j < cols; ++j) {                                                               \
        float sum[4];                                                                     \
        for (size_t r = 0; r < rows; ++r)                                                 \
            sum[r] = first ? 0 : c[r*n + j];                                              \
        for (size_t p = 0; p < depth; ++p)                                                \
            for (size_t r = 0; r < rows; ++r)                                             \
                sum[r] = scalar_fma(a[r*k + p], b[p*ldb + j], sum[r]);                \
        for (size_t r = 0; r < rows; ++r)                                                 \
            c[r*n + j] = sum[r];                                                          \
    }                                                                                     \
}                                                                                         \
                                                                                          \
isa void name(const float *a, const float *b, float *c,                                   \
              size_t m, size_t n, size_t k, size_t ldb)                                   \
{                                                                                         \
    if (!k) {                                                                             \
        lc_fp32_scalar(a, b, c, m, n, k, ldb);                                            \
        return;                                                                           \
    }                                                                                     \
    for (size_t j = 0; j < n; j += 128) {                                                 \
        size_t cols = n - j < 128 ? n - j : 128;                                          \
        for (size_t p = 0; p < k; p += 128) {                                             \
            size_t depth = k - p < 128 ? k - p : 128;                                     \
            size_t i = 0;                                                                 \
            for (; i + 4 <= m; i += 4)                                                    \
                name##_rows(a + i*k + p, b + p*ldb + j, c + i*n + j, 4,                   \
                            n, k, ldb, cols, depth, p == 0);                              \
            for (; i < m; ++i)                                                            \
                name##_rows(a + i*k + p, b + p*ldb + j, c + i*n + j, 1,                   \
                            n, k, ldb, cols, depth, p == 0);                              \
        }                                                                                 \
    }                                                                                     \
}

FP32_KERNEL(lc_fp32_avx2, AVX2, __m256, _mm256, 8)
FP32_KERNEL(lc_fp32_avx512, AVX512, __m512, _mm512, 16)
#endif
