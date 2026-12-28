/* Dedicated Aegis inference image. Fill 1 GiB before reading any tile back. */
#define _GNU_SOURCE
#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <unistd.h>

enum { SYS_PROJECTION = 527, FP32 = 1, TILES = 512, N = 4096, K = 128 };
static float b[K][N], x[K], out[N];
static uint32_t handles[TILES];
_Static_assert(sizeof(b) == (2u << 20) && TILES * sizeof(b) == (1u << 30),
               "capacity test must fill exactly 1 GiB");

#define CHECK(condition) do { if (!(condition)) { \
    fprintf(stderr, "[STORY] FAIL capacity line=%d tile=%u errno=%d %s\n", \
            __LINE__, tile, errno, #condition); \
    return 1; \
} } while (0)

static long project(const float *input, const void *weights, float *result, uint32_t handle)
{
    uint64_t flags = FP32 | ((uint64_t)handle << 32);
    return syscall(SYS_PROJECTION, input, weights, result, (size_t)N, (size_t)K, flags);
}

int main(void)
{
    /* Exactly representable integer sums identify both the resident tile
     * and its output column. The interior rows all contribute too. */
    x[0] = N;
    for (unsigned i = 1; i < K; i++) {
        x[i] = 1;
        for (unsigned j = 0; j < N; j++)
            b[i][j] = i == K - 1 ? j + 1 : i;
    }
    unsigned tile;
    for (tile = 0; tile <= TILES; tile++) {
        for (unsigned j = 0; j < N; j++)
            b[0][j] = tile + 1;
        long id = project(NULL, b, NULL, 0);
        if (tile == TILES) {
            CHECK(id == -1 && errno == ENOSPC);
            break;
        }
        CHECK(id > 0 && id <= INT_MAX);
        handles[tile] = (uint32_t)id;
    }
    for (tile = 0; tile < TILES; tile++) {
        CHECK(project(x, NULL, out, handles[tile]) == handles[tile]);
        for (unsigned j = 0; j < N; j++) {
            unsigned expected = (tile + 1)*N + j + 1 + (K - 2)*(K - 1)/2;
            if (out[j] != (float)expected) {
                fprintf(stderr, "[STORY] FAIL capacity tile=%u column=%u expected=%u actual=%g\n",
                        tile, j, expected, out[j]);
                return 1;
            }
        }
    }
    CHECK(!syscall(SYS_PROJECTION, (const float *)NULL, (const void *)NULL,
                   (float *)NULL, (size_t)0, (size_t)0, (uint64_t)handles[0] << 32));
    CHECK(project(x, NULL, out, handles[TILES - 1]) == -1 && errno == ENOENT);
    fprintf(stderr, "[STORY] capacity bytes=%zu tiles=%u checked=%u overflow=ENOSPC stale=ENOENT\n",
            TILES * sizeof(b), TILES, TILES * N);
    fprintf(stderr, "[STORY] PASS\n");
    return 0;
}
