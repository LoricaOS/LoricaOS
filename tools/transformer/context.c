/* One uninterrupted causal sequence, including the transition over each old
 * context boundary. Run the same inputs on CPU and GPU for score comparison. */
#define _POSIX_C_SOURCE 200809L
#include "model.h"
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

#define CHECK(cond) do { if (!(cond)) { \
    fprintf(stderr, "[STORY] FAIL line=%d %s\n", __LINE__, #cond); exit(1); \
} } while (0)

static void record(const char *format, ...) __attribute__((format(printf, 1, 2)));
static void record(const char *format, ...)
{
    char line[384];
    va_list ap;
    va_start(ap, format);
    int n = vsnprintf(line, sizeof(line), format, ap);
    va_end(ap);
    CHECK(n > 0 && (size_t)n < sizeof(line));
    CHECK(write(STDERR_FILENO, line, n) == n);
}

static uint64_t now(void)
{
    struct timespec ts;
    CHECK(!clock_gettime(CLOCK_MONOTONIC, &ts));
    return (uint64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

enum { LENGTH = 8192 };
static uint32_t ids[LENGTH];

/* Fixed token IDs keep a mismatch at one checkpoint from changing the
 * subsequent inputs. Mix Qwen vocabulary pieces below the special-token
 * range with short counting runs, shifted at each checkpoint. */
static void make_input(void)
{
    uint32_t state = 0x291d6f37;
    for (size_t i = 0; i < LENGTH; i++) {
        state = state * 1664525u + 1013904223u;
        ids[i] = state % 151643;
    }
    for (unsigned end = 2048; end <= LENGTH; end *= 2)
        for (unsigned i = end - 24; i < end + 1 && i < LENGTH; i++)
            ids[i] = 15 + i % 10; /* Single digits in Qwen's byte alphabet. */
}

int main(int argc, char **argv)
{
    CHECK(argc <= 2);
    lt_model *m;
    CHECK(!story_load(&m, argc == 2 ? argv[1] : "/usr/share/story/model.gguf"));
    CHECK(m->arch == LT_QWEN2 && m->context == LENGTH && m->vocab == 151936);
    CHECK(m->n_layers == 24 || m->n_layers == 28);
    lc_pool *pool;
    lt_session *s;
    CHECK(!lc_pool_create(&pool, 4, LC_AUTO));
    CHECK(!lt_session_create(&s, m, pool));
    float *scores = malloc(m->vocab * sizeof(float));
    CHECK(scores);
    story_gpu gpu = {0};
#ifdef STORY_REQUIRE_GPU
    CHECK(!story_gpu_enable(&gpu, s, m));
    const char *backend = "gpu";
    float *selection = NULL;
#else
    const char *backend = "cpu";
    float *selection = scores;
#endif
    make_input();
    record("[CONTEXT] layers=%u context=%u backend=%s\n", m->n_layers, m->context, backend);
    uint32_t next = UINT32_MAX;
    for (unsigned end = 2048; end <= LENGTH; end *= 2) {
        size_t pos = lt_position(s);
        CHECK(pos == (end == 2048 ? 0 : end/2 + 1));
        uint64_t start = now();
        CHECK(!lt_prefill(s, ids + pos, end - 1 - pos));
        uint64_t ready = now();
        CHECK(lt_position(s) == end - 1);
#ifdef STORY_REQUIRE_GPU
        /* The one- or two-token gaps at each interval boundary fit within
         * its last batch, for every supported prefill width. */
        CHECK(gpu.prefill_batches == end / LT_PREFILL_ROWS);
#endif
        CHECK(!lt_step(s, ids[end-1], scores, &next));
        uint64_t finish = now();
        CHECK(next < m->vocab && lt_position(s) == end && finish > ready && ready > start);
        record("[CONTEXT] position=%u winner=%u score=%.9g probe0=%.9g probe1=%.9g probe2=%.9g "
               "prefill_ns=%llu step_ns=%llu\n", end, next, scores[next], scores[0], scores[198],
               scores[151645], (unsigned long long)(ready-start), (unsigned long long)(finish-ready));
        if (end < LENGTH) {
            start = now();
            CHECK(!lt_step(s, ids[end], selection, &next));
            finish = now();
            CHECK(next < m->vocab && lt_position(s) == end + 1 && finish > start);
            record("[CONTEXT] position=%u winner=%u step_ns=%llu\n",
                   end + 1, next, (unsigned long long)(finish-start));
        }
    }
    uint32_t last = next;
    CHECK(lt_step(s, ids[0], selection, &next) == ENOSPC && next == last);
    CHECK(lt_step(s, ids[0], scores, &next) == ENOSPC && next == last);
    CHECK(lt_prefill(s, ids, 1) == ENOSPC && lt_position(s) == LENGTH);
#ifdef STORY_REQUIRE_GPU
    CHECK(gpu.uploads == (m->n_layers == 24 ? 310u : 540u));
    CHECK(gpu.bytes == (m->n_layers == 24 ? 345920512u : 928424448u));
    CHECK(gpu.prefill_rows == LENGTH - 5);
    CHECK(gpu.calls == 5*gpu.uploads && gpu.selected == 2);
    CHECK(gpu.completed == 5*(7*m->n_layers + 1));
#endif
    record("[CONTEXT] limit=%zu batches=%u rows=%u scores=%u selected=%u uploads=%u bytes=%zu\n",
           lt_position(s), gpu.prefill_batches, LENGTH-5, 5-gpu.selected, gpu.selected,
           gpu.uploads, gpu.bytes);
    lt_session_destroy(s);
#ifdef STORY_REQUIRE_GPU
    CHECK(!story_gpu_destroy(&gpu));
#endif
    lc_pool_destroy(pool);
    story_free(m);
    free(scores);
    record("[STORY] PASS\n");
    return 0;
}
