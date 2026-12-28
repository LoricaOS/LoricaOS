#define _GNU_SOURCE 1
#include "compute.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <unistd.h>

/* Put the last float of each matrix right before an inaccessible page.
 * A masked or scalar instruction that reads a whole vector will fault. */
struct matrix {
    void *base;
    size_t length;
    float *data;
};

static struct matrix guarded(size_t count)
{
    size_t page = sysconf(_SC_PAGESIZE);
    size_t bytes = count * sizeof(float);
    size_t size = (bytes + page - 1) / page * page;
    char *base = mmap(NULL, size + page, PROT_READ | PROT_WRITE,
                      MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (base == MAP_FAILED || mprotect(base + size, page, PROT_NONE)) {
        perror("FP32 guard page");
        exit(1);
    }
    return (struct matrix){base, size + page, (float *)(base + size - bytes)};
}

static int check(lc_pool *pool, size_t m, size_t n, size_t k)
{
    struct matrix a = guarded(m*k), b = guarded(k*n), c = guarded(m*n);
    /* Dyadic fractions keep every intermediate sum exactly representable. */
    for (size_t i = 0; i < m*k; ++i)
        a.data[i] = ((int)((i*41 + i/12) % 67) - 32) / 8.f;
    for (size_t i = 0; i < k*n; ++i)
        b.data[i] = ((int)((i*19 + i/13) % 71) - 31) / 16.f;
    for (size_t i = 0; i < m*n; ++i)
        c.data[i] = -987654.f;

    int err = lc_gemm(pool, a.data, b.data, c.data, m, n, k);
    if (err)
        fprintf(stderr, "lc_gemm(%zu,%zu,%zu) returned %d\n", m, n, k, err);
    for (size_t i = 0; !err && i < m; ++i) {
        for (size_t j = 0; j < n; ++j) {
            double sum = 0;
            for (size_t p = 0; p < k; ++p)
                sum += (double)a.data[i*k+p] * b.data[p*n+j];
            if (c.data[i*n+j] != sum) {
                fprintf(stderr, "FP32 (%zu,%zu,%zu) [%zu,%zu] expected %g, got %g\n",
                        m, n, k, i, j, sum, c.data[i*n+j]);
                err = 1;
                break;
            }
        }
    }
    munmap(a.base, a.length);
    munmap(b.base, b.length);
    munmap(c.base, c.length);
    return err;
}

int lc_fp32_test(void)
{
    const char *names[] = {"auto", "scalar", "avx2", "avx512"};
    for (enum lc_backend backend = LC_SCALAR; backend <= LC_AVX512; ++backend) {
        lc_pool *pool;
        int rc = lc_pool_create(&pool, 1, backend);
        if (rc == ENOTSUP && backend != LC_SCALAR) continue;
        if (rc) return 1;
        rc = lc_pool_backend(pool) != backend;
        for (size_t n = 1; !rc && n <= 35; ++n)
            rc = check(pool, 1, n, 31) || check(pool, 4, n, 13) || check(pool, 7, n, 15);
        if (!rc)
            rc = check(pool, 5, 143, 257) || check(pool, 17, 259, 199);
        lc_pool_destroy(pool);
        if (rc || lc_pool_create(&pool, 4, backend)) return 1;
        rc = lc_pool_backend(pool) != backend;
        /* Unequal column slices retain the full original B row stride. */
        for (size_t n = 1; !rc && n <= 35; ++n)
            rc = check(pool, 2, 4*n + 1, 33);
        if (!rc)
            rc = check(pool, 1, 519, 129) || check(pool, 17, 1, 129);
        lc_pool_destroy(pool);
        if (rc) return 1;
        fprintf(stderr, "[COMPUTE] fp32-guard backend=%s products=144\n", names[backend]);
    }
    return 0;
}

#ifndef LC_TEST_EMBEDDED
int main(void) { return lc_fp32_test(); }
#endif
