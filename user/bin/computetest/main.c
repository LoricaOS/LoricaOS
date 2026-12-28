/* Boot-time and host checks for LoricaOS's userspace CPU compute library. */
#define _POSIX_C_SOURCE 200809L
#include "compute.h"
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr, "[COMPUTE] FAIL line=%d %s\n", __LINE__, #x); exit(1); \
} } while (0)

static const char *const names[] = {"auto", "scalar", "avx2", "avx512"};
int lc_q4_test(void);
int lc_q8_test(void);
int lc_qk_test(void);
int lc_fp32_test(void);

static uint32_t mix(uint32_t x)
{
    x *= 0x27d4eb2du;
    return (x ^ (x >> 16)) * 0x7feb352du;
}

static int sample(unsigned seed, unsigned i)
{
    return (int)(mix(i + seed) >> 28) - 8;
}

/* Each logical weight has an independent signed integer reference. Scales
 * alternate between 1/8 and -1/4. Pad the last block with nonzero bytes. */
static void fill(float *a, float *b, uint8_t *w, size_t m, size_t n, size_t k)
{
    for (size_t i = 0; i < m*k; i++)
        a[i] = sample(107, i) * 0.125f;
    for (size_t i = 0; i < n*k; i++)
        b[i] = sample(321, i) * 0.125f;
    for (size_t j = 0; j < n; j++) {
        for (size_t p = 0; p < k; p += 32, w += 18) {
            w[0] = 0;
            w[1] = (j + p/32) % 2 ? 0xb4 : 0x30;
            memset(w + 2, 0xff, 16);
            for (size_t t = 0; t < 32 && p+t < k; t++) {
                unsigned q = 8 + sample(581, j*k+p+t);
                uint8_t *byte = w + 2 + (t % 16);
                *byte = t < 16 ? ((*byte & 0xf0) | q) : ((*byte & 15) | (q << 4));
            }
        }
    }
}

static uint32_t check_shape(lc_pool *pool, size_t m, size_t n, size_t k, uint32_t hash)
{
    float *a = malloc(m*k*sizeof(float)), *b = malloc(k*n*sizeof(float));
    size_t bytes = n*((k+31)/32)*18;
    uint8_t *storage = malloc(bytes + 1);
    float *out = malloc((m*n + 2)*sizeof(float));
    CHECK(a && b && out && storage);
    uint8_t *w = storage + 1;
    fill(a, b, w, m, n, k);
    for (unsigned packed = 0; packed < 2; packed++) {
        float *c = out + 1;
        for (size_t i = 0; i < m*n + 2; i++)
            out[i] = 123456.0f;
        int err = packed ? lc_gemm_q4(pool,a,w,c,m,n,k) : lc_gemm(pool,a,b,c,m,n,k);
        CHECK(!err && out[0] == 123456.0f && out[m*n + 1] == 123456.0f);
        for (size_t i = 0; i < m; i++) {
            for (size_t j = 0; j < n; j++) {
                int sum = 0;
                for (size_t p = 0; p < k; p++) {
                    int x = sample(107, i*k+p);
                    int y = packed ? sample(581, j*k+p) * ((j+p/32) % 2 ? -2 : 1)
                                   : sample(321, p*n+j);
                    sum += x*y;
                }
                if (c[i*n+j] != sum / 64.0f) {
                    fprintf(stderr, "[COMPUTE] FAIL %s %zux%zux%zu at %zu,%zu got=%g expected=%g\n",
                            packed ? "q4" : "fp32", m,n,k,i,j,(double)c[i*n+j],sum / 64.0);
                    exit(1);
                }
                hash = (hash ^ (uint32_t)sum) * 16777619u;
            }
        }
    }
    free(a); free(b); free(storage); free(out);
    return hash;
}

#ifdef LC_MODEL_TEST
/* The optional private build supplies the extracted first 16 rows of
 * stories15M blk.0.attn_q.weight. Exact answers are in units of 2^-17. */
static void check_model(lc_pool *pool)
{
    static const int expected[] = {
        -39342, 692471, 133672, 779219, -172689, -35834, -564915, 240460,
        -183131, 72865, 307128, 41749, -17416, -501669, -707843, -114507,
    };
    _Static_assert(sizeof(nv_q4_weights) == 2592, "Q4_0 sample");
    float a[288], c[16];
    for (int p = 0; p < 288; p++)
        a[p] = (17*p + 3)%13 - 6;
    CHECK(!lc_gemm_q4(pool,a,nv_q4_weights,c,1,16,288));
    for (int i = 0; i < 16; i++)
        CHECK(c[i] == expected[i] * 0x1p-17f);
}
#endif

static uint64_t now_ns(void)
{
    struct timespec ts;
    CHECK(!clock_gettime(CLOCK_MONOTONIC, &ts));
    return (uint64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

static void bench(lc_pool *pool, unsigned threads)
{
    enum { M = 128, N = 512, K = 512 };
    float *a = malloc(M*K*sizeof(float)), *b = malloc(K*N*sizeof(float));
    uint8_t *w = malloc(N*K/32*18);
    float *c = malloc(M*N*sizeof(float));
    CHECK(a && b && w && c);
    fill(a, b, w, M, N, K);
    for (unsigned packed = 0; packed < 2; packed++) {
        uint64_t times[5];
        for (int r = -1; r < 5; r++) {
            uint64_t start = now_ns();
            CHECK(!(packed ? lc_gemm_q4(pool,a,w,c,M,N,K) : lc_gemm(pool,a,b,c,M,N,K)));
            uint64_t elapsed = now_ns() - start;
            if (r >= 0) {
                int pos = r;
                while (pos && times[pos - 1] > elapsed) {
                    times[pos] = times[pos - 1];
                    pos--;
                }
                times[pos] = elapsed;
            }
        }
        uint32_t hash = 2166136261u;
        for (size_t i = 0; i < M*N; i++) {
            uint32_t bits;
            memcpy(&bits, c+i, sizeof(bits));
            hash = (hash ^ bits) * 16777619u;
        }
        /* Recompute every timed output outside the timed interval. */
        for (int i = 0; i < M; i++) {
            for (int j = 0; j < N; j++) {
                int sum = 0;
                for (int p = 0; p < K; p++) {
                    int y = packed ? sample(581, j*K+p) * ((j+p/32) % 2 ? -2 : 1)
                                   : sample(321, p*N+j);
                    sum += sample(107, i*K+p) * y;
                }
                CHECK(c[i*N+j] == sum / 64.0f);
            }
        }
        CHECK(times[2] > 0);
        fprintf(stderr, "[COMPUTE] bench %s %u %s ns=%llu hash=%08x\n",
                names[lc_pool_backend(pool)], threads, packed ? "q4" : "fp32",
                (unsigned long long)times[2],hash);
    }
    free(a); free(b); free(w); free(c);
}

int main(int argc, char **argv)
{
    int timing = argc == 2 && !strcmp(argv[1], "--bench");
#ifdef LC_BENCH_DEFAULT
    timing = 1;
#endif
    lc_pool *pool = NULL;
    CHECK(lc_pool_create(&pool,0,LC_AUTO) == EINVAL && !pool);
    CHECK(!lc_pool_create(&pool,1,LC_AUTO));
    enum lc_backend best = lc_pool_backend(pool);
    fprintf(stderr, "[COMPUTE] auto=%s\n", names[best]);
    float buf[8] = {1,2,3,4};
    CHECK(lc_gemm(pool,buf,buf,buf+1,1,1,2) == EINVAL);
    CHECK(lc_gemm(pool,buf,buf,buf+4,0,1,2) == EINVAL);
    CHECK(lc_gemm_q4(pool,buf,buf,buf+4,1,SIZE_MAX,32) == EOVERFLOW);
    CHECK(lc_gemm(pool,buf,buf,buf+4,SIZE_MAX,2,1) == EOVERFLOW);
    CHECK(!lc_gemm(pool,buf,buf,buf+4,1,1,4) && buf[4] == 30);
    lc_pool_destroy(pool);

    static const unsigned shapes[][3] = {
        {1,1,1}, {1,67,33}, {2,35,63}, {3,19,67}, {7,1,32}, {4,31,97},
        {37,29,35}, {17,135,137}, {1,521,288}, {3,2,17}, {9,32,64}
    };
    for (enum lc_backend id = LC_SCALAR; id <= LC_AVX512; id++) {
        if (id > best) {
            CHECK(lc_pool_create(&pool,1,id) == ENOTSUP && !pool);
            continue;
        }
        for (unsigned threads = 1; threads <= 4; threads += 3) {
            CHECK(!lc_pool_create(&pool,threads,id) && lc_pool_backend(pool) == id);
            uint32_t hash = 2166136261u;
            for (size_t s = 0; s < sizeof(shapes)/sizeof(shapes[0]); s++)
                hash = check_shape(pool,shapes[s][0],shapes[s][1],shapes[s][2],hash);
#ifdef LC_MODEL_TEST
            check_model(pool);
            fprintf(stderr,"[COMPUTE] stories15M backend=%s threads=%u outputs=16\n",names[id],threads);
#endif
            fprintf(stderr, "[COMPUTE] checked backend=%s threads=%u hash=%08x\n",
                    names[id],threads,hash);
            if (timing)
                bench(pool,threads);
            lc_pool_destroy(pool);
        }
    }
    CHECK(!lc_q4_test());
    CHECK(!lc_q8_test());
    CHECK(!lc_qk_test());
    CHECK(!lc_fp32_test());
    fprintf(stderr, "[COMPUTE] PASS best=%s\n",names[best]);
    return 0;
}
