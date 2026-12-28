#ifndef LORICA_COMPUTE_KERNELS_H
#define LORICA_COMPUTE_KERNELS_H

#include "compute.h"
#include <stdint.h>

/* Compare start addresses before subtracting to avoid wrapped end pointers. */
static inline int lc_overlaps(const void *x, size_t nx, const void *y, size_t ny)
{
    uintptr_t a = (uintptr_t)x, b = (uintptr_t)y;
    return a <= b ? b - a < nx : a - b < ny;
}

/* The column split passes a subrange of B with its original row stride.
 * Quantized formats store each output column in a contiguous weight row. */
typedef void lc_fp32_fn(const float *a, const float *b, float *c,
                        size_t m, size_t n, size_t k, size_t ldb);
typedef void lc_packed_fn(const float *a, const void *b, float *c,
                          size_t m, size_t n, size_t k);
lc_fp32_fn lc_fp32_scalar;
lc_packed_fn lc_q4_scalar, lc_q8_scalar;
/* Q5_0, Q4_K and Q6_K products with complete blocks validated by submit. */
void lc_qk_gemm(enum lc_backend backend, unsigned type, const float *a, const uint8_t *w,
                float *c, size_t m, size_t n, size_t k);
#ifdef __x86_64__
lc_fp32_fn lc_fp32_avx2, lc_fp32_avx512;
lc_packed_fn lc_q4_avx2, lc_q4_avx512, lc_q8_avx2, lc_q8_avx512;
#endif

#endif
