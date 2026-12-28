/* Time a complete pretokenized request through its first decoded piece.
 * Each request starts with an empty KV cache. Only weights are reused. */
#define _POSIX_C_SOURCE 200809L
#include "model.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define CHECK(cond) do { if (!(cond)) { \
    fprintf(stderr, "[STORY] FAIL line=%d %s\n", __LINE__, #cond); exit(1); \
} } while (0)

static uint64_t now(void)
{
    struct timespec t;
    CHECK(!clock_gettime(CLOCK_MONOTONIC, &t));
    return (uint64_t)t.tv_sec * 1000000000 + t.tv_nsec;
}

static void request(const lt_model *m, lc_pool *pool, story_gpu *gpu,
                    const char *label, const uint32_t *ids, size_t n, unsigned steps)
{
    uint32_t tokens[32];
    CHECK(n && steps && steps <= 32 && n-1+steps <= m->context);
    story_gpu before = *gpu;
    lt_session *s;
    uint64_t start = now();
    CHECK(!lt_session_create(&s, m, pool));
    CHECK(!story_gpu_enable(gpu, s, m));
    CHECK(!lt_prefill(s, ids, n-1));
    uint64_t pref = now();
    CHECK(!lt_step(s, ids[n-1], NULL, tokens));
    char piece[1024];
    size_t bytes;
    CHECK(tokens[0] < m->vocab && tokens[0] != m->eos);
    CHECK(!lt_decode(m, tokens[0], 0, piece, sizeof(piece), &bytes) && bytes);
    uint64_t first = now();
    for (unsigned i = 1; i < steps; i++) {
        CHECK(!lt_step(s, tokens[i-1], NULL, tokens+i));
        CHECK(tokens[i] < m->vocab);
    }
    uint64_t end = steps == 1 ? first : now();
    CHECK(pref > start && first > pref && (steps == 1 || end > first));
    CHECK(lt_position(s) == n-1+steps);
    CHECK(gpu->prefill_rows-before.prefill_rows == n-1);
    CHECK(gpu->prefill_batches-before.prefill_batches == (n+LT_PREFILL_ROWS-2)/LT_PREFILL_ROWS);
    CHECK(gpu->selected-before.selected == steps && gpu->calls-before.calls == gpu->uploads*steps);
    CHECK(gpu->uploads == (m->n_layers == 28 ? 540u : 310u));
    char list[288];
    size_t len = 0;
    for (unsigned i = 0; i < steps; i++) {
        int added = snprintf(list+len, sizeof(list)-len, "%s%u", i ? "," : "", tokens[i]);
        CHECK(added > 0 && (size_t)added < sizeof(list)-len);
        len += added;
    }
    char line[512];
    int w = snprintf(line, sizeof(line), "[TTFT] %s n=%zu uploads=%u prefix_ns=%llu "
                     "first_ns=%llu rest_ns=%llu ids=%s\n", label, n, gpu->uploads-before.uploads,
                     (unsigned long long)(pref-start), (unsigned long long)(first-start),
                     (unsigned long long)(end-first), list);
    CHECK(w > 0 && (size_t)w < sizeof(line) && write(STDERR_FILENO, line, w) == w);
    lt_session_destroy(s);
}

int main(void)
{
    lt_model *m;
    CHECK(!story_load(&m, "/usr/share/story/model.gguf"));
    CHECK(m->arch == LT_QWEN2 && m->context == 8192);
    lc_pool *pool;
    CHECK(!lc_pool_create(&pool, 4, LC_AUTO));
    story_gpu gpu = {0};
    static char prompt[16000];
    static uint32_t ferry[LT_CONTEXT], ids[LT_CONTEXT];
    size_t length = 0, n, small;
    for (int i = 1; i <= 100; i++) {
        int k = snprintf(prompt+length, sizeof(prompt)-length,
            "Day %03d. The ferry carried %d passengers and %d bicycles across the bay.\n",
            i, 65+(i*43)%31, 10+(i*13)%17);
        CHECK(k > 0 && (size_t)k < sizeof(prompt)-length);
        length += k;
    }
    const char end[] = "Write a numbered list of the passenger and bicycle totals for each of the first ten days.";
    CHECK(sizeof(end) <= sizeof(prompt)-length);
    memcpy(prompt+length, end, sizeof(end));
    CHECK(!lt_encode_chat(m, prompt, ferry, &n) && n == 2247);
    CHECK(!lt_encode_chat(m, "List the first five prime numbers.", ids, &small) && small == 36);
    fprintf(stderr, "[TTFT] layers=%u batch=%u\n", m->n_layers, (unsigned)LT_PREFILL_ROWS);
    request(m, pool, &gpu, "cold", ferry, n, 32);
    for (unsigned i = 0; i < 3; i++)
        request(m, pool, &gpu, "short", ids, small, 32);
    request(m, pool, &gpu, "warm", ferry, n, 32);

    /* Repeat a body span, retaining the chat header and the final question.
     * At the context limit there is room for exactly one prediction. */
    size_t extra = m->context-n;
    memcpy(ids, ferry, 64*sizeof(*ids));
    for (size_t i = 0; i < extra; i++)
        ids[64+i] = ferry[64 + i%2048];
    memcpy(ids+extra+64, ferry+64, (n-64)*sizeof(*ids));
    request(m, pool, &gpu, "limit", ids, m->context, 1);
    CHECK(!story_gpu_destroy(&gpu));
    lc_pool_destroy(pool);
    story_free(m);
    fprintf(stderr, "[STORY] PASS\n");
    return 0;
}
