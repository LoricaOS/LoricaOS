#include "compute.h"
#include "kernels.h"

#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdlib.h>
#ifdef __x86_64__
#include <cpuid.h>
#endif

struct product {
    const float *a;
    const void *b;
    float *c;
    size_t m, n, k, packed_stride;
    unsigned type;
};

struct worker {
    pthread_t thread;
    lc_pool *pool;
    unsigned index;
};

struct lc_pool {
    lc_fp32_fn *fp32;
    lc_packed_fn *q4, *q8;
    enum lc_backend backend;
    unsigned threads;
    pthread_mutex_t lock;
    pthread_cond_t ready, done;
    _Atomic uint64_t generation;
    int stopping;
    _Atomic unsigned pending;
    struct product job;
    struct worker workers[];
};

static enum lc_backend detect(void)
{
#ifdef __x86_64__
    unsigned a, b, c, d, state;
    const unsigned required = bit_XSAVE | bit_OSXSAVE | bit_AVX | bit_FMA | bit_F16C;
    if (!__get_cpuid(1, &a, &b, &c, &d) || (c & required) != required)
        return LC_SCALAR;
    __asm__ volatile("xgetbv" : "=a"(state), "=d"(d) : "c"(0));
    if ((state & 6) != 6 || !__get_cpuid_count(7, 0, &a, &b, &c, &d) ||
        !(b & bit_AVX2))
        return LC_SCALAR;
    const unsigned wide = bit_AVX512F | bit_AVX512BW;
    if ((state & 0xe0) == 0xe0 && (b & wide) == wide)
        return LC_AVX512;
    return LC_AVX2;
#else
    return LC_SCALAR;
#endif
}

static void execute(lc_pool *pool, const struct product *j, unsigned index)
{
    /* Split by output rows for batched work. A single-token projection
     * can still occupy the full pool by splitting its output columns. */
    int columns = j->m < pool->threads && j->n > j->m;
    size_t total = columns ? j->n : j->m;
    size_t chunk = total / pool->threads, extra = total % pool->threads;
    size_t first = index * chunk + (index < extra ? index : extra);
    size_t count = chunk + (index < extra);
    if (!count)
        return;
    size_t row = columns ? 0 : first;
    size_t col = columns ? first : 0;
    size_t rows = columns ? 1 : count;
    size_t cols = columns ? count : j->n;
    for (size_t i = row; i < (columns ? j->m : row + count); i += rows) {
        const float *a = j->a + i * j->k;
        float *c = j->c + i * j->n + col;
        if (j->packed_stride) {
            const unsigned char *w = j->b;
            w += col * j->packed_stride;
            if (j->type == LC_Q4_0)
                pool->q4(a, w, c, rows, cols, j->k);
            else if (j->type == LC_Q8_0)
                pool->q8(a, w, c, rows, cols, j->k);
            else
                lc_qk_gemm(pool->backend, j->type, a, w, c, rows, cols, j->k);
        } else {
            const float *b = j->b;
            pool->fp32(a, b + col, c, rows, cols, j->k, j->n);
        }
    }
}

/* Consecutive products often arrive within a few microseconds of the
 * previous barrier. Give them a short window before parking. Both sides
 * still recheck the predicate under the lock before sleeping. */
static void wait_for_next(lc_pool *pool, uint64_t seen)
{
#ifdef __x86_64__
    for (unsigned i = 0; i < 4096; i++) {
        if (atomic_load_explicit(&pool->generation, memory_order_relaxed) != seen)
            break;
        __asm__ volatile("pause");
    }
#else
    (void)pool;
    (void)seen;
#endif
}

static void *worker_main(void *arg)
{
    struct worker *self = arg;
    lc_pool *pool = self->pool;
    uint64_t seen = 0;
    pthread_mutex_lock(&pool->lock);
    for (;;) {
        while (!pool->stopping && seen == pool->generation)
            pthread_cond_wait(&pool->ready, &pool->lock);
        if (pool->stopping)
            break;
        seen = pool->generation;
        pthread_mutex_unlock(&pool->lock);
        execute(pool, &pool->job, self->index);
        pthread_mutex_lock(&pool->lock);
        if (!--pool->pending)
            pthread_cond_signal(&pool->done);
        pthread_mutex_unlock(&pool->lock);
        wait_for_next(pool, seen);
        pthread_mutex_lock(&pool->lock);
    }
    pthread_mutex_unlock(&pool->lock);
    return NULL;
}

void lc_pool_destroy(lc_pool *pool)
{
    if (!pool)
        return;
    pthread_mutex_lock(&pool->lock);
    pool->stopping = 1;
    pthread_cond_broadcast(&pool->ready);
    pthread_mutex_unlock(&pool->lock);
    for (unsigned i = 1; i < pool->threads; i++)
        pthread_join(pool->workers[i - 1].thread, NULL);
    pthread_cond_destroy(&pool->done);
    pthread_cond_destroy(&pool->ready);
    pthread_mutex_destroy(&pool->lock);
    free(pool);
}

int lc_pool_create(lc_pool **out, unsigned threads, enum lc_backend backend)
{
    if (!out)
        return EINVAL;
    *out = NULL;
    if (!threads || (unsigned)backend > LC_AVX512)
        return EINVAL;
    enum lc_backend best = detect();
    if (backend == LC_AUTO)
        backend = best;
    if (backend > best)
        return ENOTSUP;
    size_t bytes;
    if (__builtin_mul_overflow(threads - 1, sizeof(struct worker), &bytes) ||
        __builtin_add_overflow(bytes, sizeof(lc_pool), &bytes))
        return EOVERFLOW;
    lc_pool *pool = calloc(1, bytes);
    if (!pool)
        return ENOMEM;
    pool->threads = 1;
    atomic_init(&pool->generation, 0);
    atomic_init(&pool->pending, 0);
    pool->backend = backend;
    pool->fp32 = lc_fp32_scalar;
    pool->q4 = lc_q4_scalar;
    pool->q8 = lc_q8_scalar;
#ifdef __x86_64__
    if (backend == LC_AVX2) {
        pool->fp32 = lc_fp32_avx2;
        pool->q4 = lc_q4_avx2;
        pool->q8 = lc_q8_avx2;
    } else if (backend == LC_AVX512) {
        pool->fp32 = lc_fp32_avx512;
        pool->q4 = lc_q4_avx512;
        pool->q8 = lc_q8_avx512;
    }
#endif
    int err = pthread_mutex_init(&pool->lock, NULL);
    if (err)
        goto fail;
    if ((err = pthread_cond_init(&pool->ready, NULL)))
        goto destroy_lock;
    if ((err = pthread_cond_init(&pool->done, NULL)))
        goto destroy_ready;
    for (unsigned i = 1; i < threads; i++) {
        struct worker *w = &pool->workers[i - 1];
        w->pool = pool;
        w->index = i;
        err = pthread_create(&w->thread, NULL, worker_main, w);
        if (err) {
            lc_pool_destroy(pool);
            return err;
        }
        pool->threads++;
    }
    *out = pool;
    return 0;

destroy_ready:
    pthread_cond_destroy(&pool->ready);
destroy_lock:
    pthread_mutex_destroy(&pool->lock);
fail:
    free(pool);
    return err;
}

enum lc_backend lc_pool_backend(const lc_pool *pool)
{
    return pool->backend;
}

size_t lc_row_bytes(unsigned type, size_t k)
{
    if (!k || k > PTRDIFF_MAX / sizeof(float))
        return 0;
    switch (type) {
    case LC_Q4_0: return k % 32 ? 0 : k / 32 * 18;
    case LC_Q5_0: return k % 32 ? 0 : k / 32 * 22;
    case LC_Q8_0: return k % 32 ? 0 : k / 32 * 34;
    case LC_Q4_K: return k % 256 ? 0 : k / 256 * 144;
    case LC_Q6_K: return k % 256 ? 0 : k / 256 * 210;
    default: return 0;
    }
}

static int submit(lc_pool *pool, const float *a, const void *b, float *c,
                  size_t m, size_t n, size_t k, unsigned type)
{
    if (!pool || !a || !b || !c || !m || !n || !k)
        return EINVAL;
    if (k > PTRDIFF_MAX / sizeof(float) / m ||
        n > PTRDIFF_MAX / sizeof(float) / m)
        return EOVERFLOW;
    /* The original Q4_0/Q8_0 calls allow a padded final block. */
    size_t cols = type == LC_Q4_0 || type == LC_Q8_0 ? (k + 31) & ~(size_t)31 : k;
    size_t stride = type ? lc_row_bytes(type, cols) : k * sizeof(float);
    if (!stride)
        return EINVAL;
    if (n > PTRDIFF_MAX / stride)
        return EOVERFLOW;
    size_t output = m * n * sizeof(float);
    if (lc_overlaps(c, output, a, m * k * sizeof(float)) ||
        lc_overlaps(c, output, b, n * stride))
        return EINVAL;
    struct product job = {a, b, c, m, n, k, type ? stride : 0, type};
    if (pool->threads == 1) {
        execute(pool, &job, 0);
        return 0;
    }
    pthread_mutex_lock(&pool->lock);
    pool->job = job;
    pool->pending = pool->threads - 1;
    pool->generation++;
    pthread_cond_broadcast(&pool->ready);
    pthread_mutex_unlock(&pool->lock);
    execute(pool, &job, 0);
#ifdef __x86_64__
    for (unsigned i = 0; i < 4096; i++) {
        if (!atomic_load_explicit(&pool->pending, memory_order_relaxed))
            break;
        __asm__ volatile("pause");
    }
#endif
    pthread_mutex_lock(&pool->lock);
    while (pool->pending)
        pthread_cond_wait(&pool->done, &pool->lock);
    pthread_mutex_unlock(&pool->lock);
    return 0;
}

int lc_gemm(lc_pool *pool, const float *a, const float *b, float *c,
            size_t m, size_t n, size_t k)
{
    return submit(pool, a, b, c, m, n, k, 0);
}

int lc_gemm_q4(lc_pool *pool, const float *a, const void *b, float *c,
               size_t m, size_t n, size_t k)
{
    return submit(pool, a, b, c, m, n, k, LC_Q4_0);
}

int lc_gemm_q8(lc_pool *pool, const float *a, const void *b, float *c,
               size_t m, size_t n, size_t k)
{
    return submit(pool, a, b, c, m, n, k, LC_Q8_0);
}

int lc_gemm_quant(lc_pool *pool, unsigned type, const float *a, const void *weights,
                  float *c, size_t m, size_t n, size_t k)
{
    if (!type || k % 32)
        return EINVAL;
    return submit(pool, a, weights, c, m, n, k, type);
}
