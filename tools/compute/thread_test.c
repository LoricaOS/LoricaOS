/* Host test. Compile this file alone with -pthread. Keep the real pool and
 * scheduler, injecting only a thread creation failure and probe kernels. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>

enum { TEAM = 4, M = 7, N = 11, K = 256, STRIDE = 144 };

static pthread_t team[TEAM];
static unsigned created, joined, fail_at;

static int create_worker(pthread_t *id, const pthread_attr_t *attr,
                         void *(*start)(void *), void *arg)
{
    if (created + 1 == fail_at)
        return EAGAIN;
    assert(created < TEAM - 1);
    int err = pthread_create(id, attr, start, arg);
    if (!err)
        team[++created] = *id;
    return err;
}

static int join_worker(pthread_t id, void **result)
{
    int err = pthread_join(id, result);
    assert(!err);
    ++joined;
    return err;
}

#define pthread_create create_worker
#define pthread_join join_worker
#define lc_fp32_avx2 lc_fp32_scalar
#define lc_fp32_avx512 lc_fp32_scalar
#define lc_q4_avx2 lc_q4_scalar
#define lc_q4_avx512 lc_q4_scalar
#define lc_q8_avx2 lc_q8_scalar
#define lc_q8_avx512 lc_q8_scalar
#define lc_q8_scalar lc_q4_scalar
#include "../../user/lib/compute/compute.c"

void lc_qk_gemm(enum lc_backend backend, unsigned type, const float *a, const uint8_t *w,
                float *c, size_t m, size_t n, size_t k)
{
    assert(backend == LC_SCALAR && type == LC_Q4_K);
    lc_q4_scalar(a, w, c, m, n, k);
}

static float lhs[M*K], rhs[K*N], output[M*N];
static unsigned char weights[N*STRIDE];
static size_t rows, cols;
static int packed;
static pthread_mutex_t probe = PTHREAD_MUTEX_INITIALIZER;
static unsigned active;

/* Check the original strides and mark every output exactly once. The lock
 * makes duplicate or overlapping partitions a deterministic test failure. */
static void record(const float *a, const void *b, float *c,
                   size_t m, size_t n, size_t k, size_t ldb)
{
    assert(!pthread_mutex_lock(&probe));
    unsigned id = 0;
    while (id <= created && !pthread_equal(team[id], pthread_self()))
        ++id;
    assert(id <= created);
    active |= 1u << id;

    assert(k == K && m && n);
    assert(c >= output && c < output + rows * cols);
    size_t row = (c - output) / cols, col = (c - output) % cols;
    assert(row + m <= rows && col + n <= cols);
    if (rows == M)
        assert(n == cols);
    else
        assert(m == 1);
    assert(a == lhs + row * K);
    if (packed) {
        assert(!ldb && b == weights + col * STRIDE);
    } else {
        assert(ldb == cols && b == rhs + col);
    }
    for (size_t i = 0; i < m * n; ++i) {
        assert(c[i] == 0);
        c[i] = 1 + id;
    }
    assert(!pthread_mutex_unlock(&probe));
}

void lc_fp32_scalar(const float *a, const float *b, float *c,
                    size_t m, size_t n, size_t k, size_t ldb)
{
    record(a, b, c, m, n, k, ldb);
}

void lc_q4_scalar(const float *a, const void *b, float *c,
                  size_t m, size_t n, size_t k)
{
    record(a, b, c, m, n, k, 0);
}

static void job(lc_pool *pool, size_t m, size_t n, unsigned type, unsigned participants)
{
    rows = m;
    cols = n;
    packed = type != 0;
    active = 0;
    memset(output, 0, sizeof output);
    int err = type ? lc_gemm_quant(pool, type, lhs, weights, output, m, n, K)
                   : lc_gemm(pool, lhs, rhs, output, m, n, K);
    assert(!err);
    assert(active == (1u << participants) - 1);
    for (size_t i = 0; i < M * N; ++i)
        assert((output[i] != 0) == (i < m * n));
    assert(!joined);
}

int main(void)
{
    team[0] = pthread_self();
    lc_pool marker, *pool;
    for (fail_at = 1; fail_at < TEAM; ++fail_at) {
        created = joined = 0;
        pool = &marker;
        assert(lc_pool_create(&pool, TEAM, LC_SCALAR) == EAGAIN);
        assert(!pool && created == fail_at - 1 && joined == created);
    }

    fail_at = created = joined = 0;
    assert(!lc_pool_create(&pool, 1, LC_SCALAR));
    job(pool, M, N, 0, 1);
    lc_pool_destroy(pool);
    assert(!created && !joined);

    assert(!lc_pool_create(&pool, TEAM, LC_SCALAR));
    assert(created == TEAM - 1);
    unsigned types[] = {0, LC_Q4_0, LC_Q4_K};
    for (int i = 0; i < 100; ++i) {
        job(pool, M, N, types[i % 3], TEAM);     /* uneven row split */
        job(pool, 1, N, types[i % 3], TEAM);     /* single-row column split */
        job(pool, 2, N, types[i % 3], TEAM);     /* column split with row offsets */
        job(pool, 2, 2, types[i % 3], 2);        /* two idle workers */
        active = 0;
        assert(lc_gemm(pool, lhs, rhs, output, 0, N, K) == EINVAL);
        assert(!active);
    }
    lc_pool_destroy(pool);
    assert(created == TEAM - 1 && joined == created);
    puts("PASS compute thread reuse, FP32/Q4_0/Q4_K partitions and partial creation failures");
    return 0;
}
