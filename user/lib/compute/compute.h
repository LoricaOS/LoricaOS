#ifndef LORICA_COMPUTE_H
#define LORICA_COMPUTE_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct lc_pool lc_pool;
enum lc_backend { LC_AUTO, LC_SCALAR, LC_AVX2, LC_AVX512 };

/* Error returns are positive errno values. AUTO selects the widest backend
 * supported by both the processor and the OS. An explicit unsupported
 * request returns ENOTSUP. The thread count includes the submitting thread.
 * Use one submitter per pool and destroy only after the final call returns. */
int lc_pool_create(lc_pool **out, unsigned threads, enum lc_backend backend);
enum lc_backend lc_pool_backend(const lc_pool *pool);
void lc_pool_destroy(lc_pool *pool);

/* Synchronous row-major products of contiguous, nonempty matrices.
 * C[M,N] must be writable and disjoint from both inputs.
 * FP32: A[M,K] times B[K,N].
 * Q4_0: A[M,K] times transpose(W[N,K]). Each W row is ceil(K/32)
 * little-endian 18-byte blocks (binary16 scale, 16 low/high nibble pairs).
 * Q8_0: same shape, 34-byte blocks (binary16 scale, 32 signed bytes).
 * Missing positions in the last block are ignored. */
int lc_gemm(lc_pool *pool, const float *a, const float *b, float *c,
            size_t m, size_t n, size_t k);
int lc_gemm_q4(lc_pool *pool, const float *a, const void *weights, float *c,
               size_t m, size_t n, size_t k);
int lc_gemm_q8(lc_pool *pool, const float *a, const void *weights, float *c,
               size_t m, size_t n, size_t k);

/* GGML tensor type IDs. These calls require whole blocks in each row
 * (32 weights for Q4_0/Q5_0/Q8_0, 256 for Q4_K/Q6_K). Packed bytes may
 * be unaligned. Use each tensor's own type in mixed-precision files. */
enum lc_quant { LC_Q4_0 = 2, LC_Q5_0 = 6, LC_Q8_0 = 8, LC_Q4_K = 12, LC_Q6_K = 14 };

/* Byte length of one packed row, or zero for an unsupported type or K. */
size_t lc_row_bytes(unsigned type, size_t k);
/* Decode a row to K floats. Input and output must be disjoint. */
int lc_dequantize(unsigned type, const void *row, float *out, size_t k);
/* C[M,N] = A[M,K] times transpose(W[N,K]). Supply N contiguous packed
 * rows of lc_row_bytes(type, k) bytes. The output must be disjoint. */
int lc_gemm_quant(lc_pool *pool, unsigned type, const float *a, const void *weights,
                  float *c, size_t m, size_t n, size_t k);

#ifdef __cplusplus
}
#endif
#endif
