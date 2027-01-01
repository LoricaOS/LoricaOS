/* Qwen4-35B-A3B projections for Aegis. Worker zero owns the
 * projection handles. Other GGML workers concurrently dot disjoint rows in
 * RAM. Scaled operands and unsupported layouts stay with GGML. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "expert.h"
#include "ggml-cpu.h"
#include "ggml-cpu-impl.h"
#include "ggml-quants.h"
#include "ggml-backend.h"
#include "vec.h"
#include "q8-columns.h"

#include <errno.h>
#include <inttypes.h>
#include <stdatomic.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>

#ifndef LORICA_EXPERT_MIB
#define LORICA_EXPERT_MIB 4608
#endif
#ifndef LORICA_DENSE_MIB
#define LORICA_DENSE_MIB 544
#endif
#ifndef LORICA_Q4_WIDE_VERIFY
#define LORICA_Q4_WIDE_VERIFY 1
#endif

enum {
    SYS_PROJECTION = 527, SYS_BATCH = 532, SYS_CHAIN = 533, NV_Q4_K = 0x102, NV_Q8_0 = 4,
    NV_BF16 = 5, BF16_TILES = 4,
    HIDDEN = 2048, FFN = 512, EXPERTS = 256, TOP = 8, BANKS = 40 * 3,
    CHAIN_TOKENS = 9, CHAIN_ROUTES = CHAIN_TOKENS * TOP, MAX_PREFILL = 64,
    EXPERT_BYTES = HIDDEN * FFN / 256 * 144,
    SLOTS = ((uint64_t)LORICA_EXPERT_MIB << 20) / EXPERT_BYTES / BANKS,
    DENSE_ROWS = 960, DENSE_BATCH = 64, DENSE_BYTES = DENSE_ROWS * HIDDEN / 32 * 34,
    // The model has 30 QKV+gate and 10 attention Q matrices. Only
    // complete 960-row tiles are uploaded. Reserve room for the drafter.
    DENSE_LIMIT = (LORICA_DENSE_MIB << 20) / DENSE_BYTES,
    TILES = DENSE_LIMIT < 248320 / DENSE_ROWS ? DENSE_LIMIT : 248320 / DENSE_ROWS,
    WIDE_TILES = 12288 / DENSE_ROWS,
#ifdef LORICA_Q4_EXTENDED
    // The PLE key projection is also 2048 x 8192. Each layer adds an
    // attention output and both halves of the Q8 HC projection.
    WIDE_LAYERS = 41 + 3*40, KEY_TILES = 8192 / DENSE_ROWS,
    EXTRA_TILES = 40 * (2048/480 + 260/240), SHORT_LIMIT = 40 * (8192/960),
    DRAFT_TILES = 160, POOL_MIB = 2560, BF16_LAYERS = 82,
#else
    WIDE_LAYERS = 40, KEY_TILES = 0, EXTRA_TILES = 0, SHORT_LIMIT = 0, DRAFT_TILES = 70, POOL_MIB = 1536, BF16_LAYERS = 0,
#endif
    WIDE_LIMIT = 30 * WIDE_TILES + 10 * (8192 / DENSE_ROWS) + KEY_TILES,
};
_Static_assert(DENSE_BYTES <= (2 << 20), "Aegis projection upload limit");
_Static_assert(SLOTS * BANKS <= 8192 && TILES <= 4096, "Aegis projection handle limit");
_Static_assert(LORICA_EXPERT_MIB <= 4608 &&
               (uint64_t)(TILES + WIDE_LIMIT + EXTRA_TILES + DRAFT_TILES + SHORT_LIMIT/8)*DENSE_BYTES <=
                   ((uint64_t)(POOL_MIB - BF16_LAYERS*BF16_TILES) << 20),
               "Aegis heap limits");

struct wide_matrix {
    const void *data;
    uint32_t tiles[WIDE_TILES];
};

struct expert {
    uint32_t handle;
    /* Bit j records a use j decoder steps ago. Only spare admission
     * considers the older half of the extended history. */
#ifdef LORICA_Q4_SPARE_EXPERTS
    uint64_t recent;
#else
    uint32_t recent;
#endif
};

struct bank {
    const void *data;
    struct expert experts[EXPERTS];
    unsigned resident;
    unsigned cooldown;
};

static struct {
    int enabled, error, window, prompt;
    uint64_t prompt_calls, prompt_routes, prompt_tokens;
    unsigned prompt_max;
    uint32_t lease;
    struct bank banks[BANKS];
    const void *output;
    struct wide_matrix wide[WIDE_LAYERS];
    struct wide_matrix bf16[BF16_LAYERS ? BF16_LAYERS : 1];
    uint64_t bf16_calls, bf16_hits, bf16_inserts;
    uint64_t wide_hits, wide_inserts, extra_hits, extra_inserts;
    uint64_t short_hits, short_inserts;
    uint64_t wide_windows, wide_columns, wide_tiles;
    uint64_t prefill_windows, prefill_columns, prefill_tiles;
#ifdef LORICA_Q4_Q8_WINDOW
    uint64_t window_calls, window_columns, window_tiles;
    unsigned window_max_columns;
#endif
    uint64_t vocab_windows, vocab_columns, vocab_tiles;
    uint32_t tiles[TILES ? TILES : 1];
    uint64_t routes, hits, inserts, evictions, dense_hits, dense_inserts;
    uint64_t expert_calls, dense_calls, deferred, pairs, chains, chained;
    uint64_t cold_routes, spare_inserts;
    unsigned expert_max, dense_max, chain_max;
    uint64_t multi_calls, multi_routes, multi_tokens;
    unsigned multi_max_tokens, multi_max_routes;
#ifdef LORICA_Q4_CHECK
    float worst[4];
    unsigned verified[4];
#endif
} cache;

static void draft_stats(void);
static void draft_clear(void);

/* Only coordinator zero submits and records times. Measure synchronous
 * syscall duration separately from the whole coordinator operation, which
 * also includes packing, worker synchronization and CPU work. No extra
 * barriers. CPU workers may still be running when the coordinator exits. */
#ifdef LORICA_Q4_PROFILE
enum profile_kind {
    PROF_Q4, PROF_CHAIN, PROF_CHAIN_MULTI, PROF_VOCAB, PROF_VOCAB_MULTI,
    PROF_WIDE, PROF_WIDE_MULTI, PROF_DRAFT, PROF_COUNT
};
static struct projection_profile {
    uint64_t calls, columns, tiles, wall, submissions, dispatch, start;
} profiles[PROF_COUNT], *active_profile;

static uint64_t profile_now(void)
{
    struct timespec t;
    return clock_gettime(CLOCK_MONOTONIC, &t) ? 0 :
        (uint64_t)t.tv_sec * 1000000000 + t.tv_nsec;
}

static void profile_begin(enum profile_kind kind)
{
    active_profile = &profiles[kind];
    active_profile->start = profile_now();
}

static void profile_end(unsigned columns)
{
    if (columns) {
        ++active_profile->calls;
        active_profile->columns += columns;
        active_profile->wall += profile_now() - active_profile->start;
    }
    active_profile = NULL;
}

static void profile_submit(uint64_t start, unsigned tiles)
{
    if (active_profile) {
        ++active_profile->submissions;
        active_profile->tiles += tiles;
        active_profile->dispatch += profile_now() - start;
    }
}

static void profile_stats(void)
{
    static const char *const names[PROF_COUNT] = {
        "q4", "chain", "chain_multi", "vocab", "vocab_multi", "wide", "wide_multi", "draft"
    };
    for (int i = 0; i < PROF_COUNT; ++i) {
        const struct projection_profile *v = &profiles[i];
        printf("[GPU-TIME] kind=%s calls=%" PRIu64 " columns=%" PRIu64
               " tiles=%" PRIu64 " wall_ns=%" PRIu64 " submissions=%" PRIu64
               " dispatch_ns=%" PRIu64 "\n", names[i], v->calls, v->columns,
               v->tiles, v->wall, v->submissions, v->dispatch);
    }
}
#endif

/* Shared for one operation only. GGML already synchronizes all workers
 * between graph nodes. Only worker zero modifies cache and selects a route. */
_Alignas(64) static struct {
    int32_t ids[CHAIN_ROUTES];
    unsigned gpu[CHAIN_ROUTES], cpu[CHAIN_ROUTES], hot, cold;
    _Atomic int chunk;
    _Atomic uint64_t interval;
#ifdef LORICA_Q4_EXTENDED
    unsigned bf16_rows;
    _Alignas(64) float bf16_out[CHAIN_TOKENS * 256];
#endif
    _Alignas(64) float projections[CHAIN_ROUTES][2][FFN];
    block_q8_K intermediate[CHAIN_ROUTES][FFN/256];
    _Alignas(64) _Atomic unsigned completed[CHAIN_ROUTES][FFN/256];
    _Atomic unsigned packed[CHAIN_ROUTES];
#ifdef LORICA_Q4_Q8_WINDOW
    /* Only worker zero submits dense GPU windows. Other workers write
     * their disjoint portions of the strided result directly. */
    _Alignas(64) float dense_out[DENSE_BATCH * DENSE_ROWS];
#endif
} plan;

static long project(const void *in, const void *weights, float *out,
                    size_t n, size_t k, uint32_t format, uint32_t handle)
{
#ifdef LORICA_Q4_GPU
    return syscall(SYS_PROJECTION, in, weights, out, n, k, (uint64_t)handle << 32 | format);
#else
    (void)in; (void)weights; (void)out; (void)n; (void)k; (void)format; (void)handle;
    errno = ENODEV;
    return -1;
#endif
}

int lorica_expert_init(void)
{
#ifdef LORICA_Q4_GPU
    if (!cache.enabled && (SLOTS != 0 || TILES != 0)) {
        cache.enabled = 1;
        return 1;
    }
#endif
    return 0;
}

void lorica_expert_window(int columns)
{
    cache.prompt = 0;
    cache.window = columns;
}

void lorica_expert_prefill(int columns)
{
    cache.window = 0;
    cache.prompt = columns;
}

void lorica_expert_stats(void)
{
    if (cache.prefill_windows)
        printf("[Q8-PREFILL] windows=%" PRIu64 " columns=%" PRIu64 " tiles=%" PRIu64 "\n",
               cache.prefill_windows, cache.prefill_columns, cache.prefill_tiles);
    if (cache.prompt_calls)
        printf("[GPU-PREFILL] calls=%" PRIu64 " routes=%" PRIu64 " tokens=%" PRIu64
               " max_tokens=%u\n", cache.prompt_calls, cache.prompt_routes,
               cache.prompt_tokens, cache.prompt_max);
    printf("[GPU] routes=%" PRIu64 " expert_hits=%" PRIu64 " expert_uploads=%" PRIu64
           " replacements=%" PRIu64 " dense_hits=%" PRIu64 " dense_uploads=%" PRIu64
           " resident_bytes=%" PRIu64 " error=%d\n",
           cache.routes, cache.hits, cache.inserts, cache.evictions,
           cache.dense_hits, cache.dense_inserts,
           (cache.inserts - cache.evictions) * EXPERT_BYTES +
           (cache.dense_inserts-cache.short_inserts)*DENSE_BYTES + cache.short_inserts*(DENSE_BYTES/8) +
           (cache.bf16_inserts << 20),
           cache.error);
    int cold_vnni = 0;
#if defined(LORICA_Q4_COLD_VNNI) && defined(__x86_64__)
    cold_vnni = q8_vnni_available();
#endif
    printf("[Q4-EXPERT] cold=%" PRIu64 " vnni=%d spare_uploads=%" PRIu64 "\n",
           cache.cold_routes, cold_vnni, cache.spare_inserts);
    printf("[Q8-PROJ] hits=%" PRIu64 " uploads=%" PRIu64 "\n",
           cache.wide_hits, cache.wide_inserts);
#ifdef LORICA_Q4_EXTENDED
    printf("[BF16] calls=%" PRIu64 " tiles=%" PRIu64 " uploads=%" PRIu64 "\n",
           cache.bf16_calls, cache.bf16_hits, cache.bf16_inserts);
    printf("[Q8-EXT] hits=%" PRIu64 " uploads=%" PRIu64 "\n",
           cache.extra_hits, cache.extra_inserts);
    printf("[Q8-SHORT] hits=%" PRIu64 " uploads=%" PRIu64 "\n",
           cache.short_hits, cache.short_inserts);
#endif
    printf("[Q8-VERIFY] windows=%" PRIu64 " columns=%" PRIu64 " tiles=%" PRIu64 "\n",
           cache.vocab_windows, cache.vocab_columns, cache.vocab_tiles);
    printf("[Q8-WIDE] windows=%" PRIu64 " columns=%" PRIu64 " tiles=%" PRIu64 "\n",
           cache.wide_windows, cache.wide_columns, cache.wide_tiles);
#ifdef LORICA_Q4_Q8_WINDOW
    printf("[Q8-WINDOW] calls=%" PRIu64 " columns=%" PRIu64 " tiles=%" PRIu64 " max_columns=%u\n",
           cache.window_calls, cache.window_columns, cache.window_tiles, cache.window_max_columns);
#endif
    printf("[GPU-BATCH] expert_calls=%" PRIu64 " expert_max=%u dense_calls=%" PRIu64
           " dense_max=%u deferred=%" PRIu64 "\n",
           cache.expert_calls, cache.expert_max, cache.dense_calls, cache.dense_max, cache.deferred);
    printf("[GPU-CHAIN] calls=%" PRIu64 " routes=%" PRIu64 " max=%u pairs=%" PRIu64 "\n",
           cache.chains, cache.chained, cache.chain_max, cache.pairs);
    printf("[GPU-MULTI] calls=%" PRIu64 " routes=%" PRIu64 " tokens=%" PRIu64
           " max_tokens=%u max_routes=%u\n", cache.multi_calls, cache.multi_routes,
           cache.multi_tokens, cache.multi_max_tokens, cache.multi_max_routes);
#ifdef LORICA_Q4_CHECK
    if (cache.verified[3])
        printf("[BF16-CHECK] tiles=%u max_abs=%.9g\n", cache.verified[3], cache.worst[3]);
    printf("[GPU-CHECK] Q4_K_2048=%u max_abs=%.9g Q4_K_512=%u max_abs=%.9g Q8_0=%u max_abs=%.9g\n",
           cache.verified[0], cache.worst[0], cache.verified[1], cache.worst[1],
           cache.verified[2], cache.worst[2]);
#endif
    draft_stats();
#ifdef LORICA_Q4_PROFILE
    profile_stats();
#endif
}

void lorica_expert_shutdown(void)
{
    if (cache.lease && project(NULL, NULL, NULL, 0, 0, 0, cache.lease) < 0)
        perror("projection release");
    memset(&cache, 0, sizeof cache);
    draft_clear();
#ifdef LORICA_Q4_PROFILE
    memset(profiles, 0, sizeof profiles);
    active_profile = NULL;
#endif
}

/* A failed projection may already have written some rows. Its owner always
 * rewrites the entire claimed range on CPU and stops issuing further jobs. */
static uint32_t submit(const void *in, const void *w, float *out, size_t n,
                       size_t k, uint32_t format, uint32_t handle)
{
#ifdef LORICA_Q4_PROFILE
    uint64_t start = profile_now();
#endif
    long result = project(in, w, out, n, k, format, handle);
#ifdef LORICA_Q4_PROFILE
    profile_submit(start, 1);
#endif
    if (result <= 0 || result > INT32_MAX || (handle && result != handle)) {
        cache.error = result < 0 && errno ? errno : EIO;
        return 0;
    }
    if (!cache.lease)
        cache.lease = (uint32_t)result;
    return (uint32_t)result;
}

/* A batch references existing handles. A short completion invalidates all
 * output rows, even if the first tiles have already been copied back. */
static int batch(const void *input, const uint32_t *handles, float *output,
                 size_t n, size_t k, unsigned count, unsigned columns)
{
#ifdef LORICA_Q4_GPU
    const unsigned pairs = count*columns;
    const uint64_t desc = count | (columns > 1 ? (uint64_t)columns << 32 : 0);
#ifdef LORICA_Q4_PROFILE
    uint64_t start = profile_now();
#endif
    long done = syscall(SYS_BATCH, input, handles, output, n, k, desc);
#ifdef LORICA_Q4_PROFILE
    profile_submit(start, pairs);
#endif
    if (done == pairs) {
        if (n*k == (1u << 19)) {
            ++cache.dense_calls;
            ++cache.bf16_calls;
            cache.bf16_hits += pairs;
            if (pairs > cache.dense_max)
                cache.dense_max = pairs;
        } else if (n*k == DENSE_ROWS*HIDDEN || (k == 256 && n == DENSE_ROWS)) {
            if (k == 256)
                cache.short_hits += pairs;
            ++cache.dense_calls;
            cache.dense_hits += pairs;
            if (pairs > cache.dense_max)
                cache.dense_max = pairs;
#ifdef LORICA_Q4_Q8_WINDOW
            if (columns > 1) {
                ++cache.window_calls;
                cache.window_columns += columns;
                cache.window_tiles += pairs;
                if (columns > cache.window_max_columns)
                    cache.window_max_columns = columns;
            }
#endif
        } else {
            ++cache.expert_calls;
            cache.hits += count;
            if (count > cache.expert_max)
                cache.expert_max = count;
        }
        return 1;
    }
    cache.error = done < 0 && errno ? errno : EIO;
#else
    (void)input; (void)handles; (void)output; (void)n; (void)k; (void)count; (void)columns;
    cache.error = ENODEV;
#endif
    return 0;
}

static void dot(const struct ggml_tensor *w, const char *src, const void *x,
                float *y, int start, int end)
{
    ggml_vec_dot_t fn = ggml_get_type_traits_cpu(w->type)->vec_dot;
    for (int i = start; i < end; ++i)
        fn((int)w->ne[0], y + i, 0, src + i*w->nb[1], 0, x, 0, 1);
}

#ifdef LORICA_Q4_CHECK
/* Diagnostic builds only. Compare complete tiles before a downstream
 * quantization or routing decision can amplify a small difference. */
static void verify(const struct ggml_tensor *w, const char *src, const void *qx,
                   const float *y, int rows)
{
    int shape = w->type == GGML_TYPE_BF16 ? 3 : w->type == GGML_TYPE_Q8_0 ? 2 : w->ne[0] == FFN;
    float cpu[HIDDEN], worst = 0;
    int row = 0;
    dot(w, src, qx, cpu, 0, rows);
    for (int i = 0; i < rows; ++i) {
        float diff = fabsf(cpu[i] - y[i]);
        if (!isfinite(diff))
            diff = INFINITY;
        if (diff > worst) {
            row = i;
            worst = diff;
        }
    }
    if (!cache.verified[shape]++)
        fprintf(stderr, "[GPU-CHECK] %s k=%d n=%d max_abs=%.9g row=%d cpu=%.9g gpu=%.9g\n",
                shape == 3 ? "BF16" : shape == 2 ? "Q8_0" : "Q4_K",
                (int)w->ne[0], rows, worst, row, cpu[row], y[row]);
    if (worst > cache.worst[shape])
        cache.worst[shape] = worst;
}
#endif

/* Resident experts are submitted together. Every miss is CPU work on
 * this step, including a matrix we decide to stage for future steps. */
static struct bank *lookup(const struct ggml_tensor *w, const int32_t *ids, unsigned tokens)
{
    struct bank *b = NULL;
    if (!cache.error) {
        for (int i = 0; i < BANKS; ++i) {
            if (!cache.banks[i].data || cache.banks[i].data == w->data) {
                b = &cache.banks[i];
                b->data = w->data;
                for (int j = 0; j < EXPERTS; ++j)
                    b->experts[j].recent <<= tokens;
                if (b->cooldown)
                    --b->cooldown;
                break;
            }
        }
    }
    cache.routes += tokens*TOP;
    if (b)
        for (unsigned i = 0; i < tokens*TOP; ++i)
            b->experts[ids[i]].recent |= 1u << (tokens - 1 - i/TOP);
    return b;
}

enum { CHUNKS = 8 };

/* Keep the 32-step history per matrix. Admit at most one recurring expert
 * per call, preferring a busy CPU window to hide the upload. Sustained
 * demand can still promote a route once the other seven are resident. */
static void promote(struct bank *b, const struct ggml_tensor *w, const int32_t *ids,
                    unsigned tokens, int busy)
{
    int best = -1, score = b->resident < TOP ? 2 : 4;
    for (unsigned i = 0; i < tokens*TOP; ++i) {
        int id = ids[i];
        if (b->experts[id].handle)
            continue;
        int uses = __builtin_popcount((uint32_t)b->experts[id].recent);
        if (uses > score) {
            score = uses;
            best = id;
        }
    }
#ifdef LORICA_Q4_SPARE_EXPERTS
    int normal = best;
    /* A route can recur across requests without a burst of recent
     * activity. Fill idle capacity only while workers have a backlog.
     * Leave the final eighth for normal admissions and never displace
     * a resident based on older history. */
    if (best < 0 && busy && !b->cooldown && b->resident < SLOTS - SLOTS/8) {
        int demand = 5;
        for (unsigned i = 0; i < tokens*TOP; ++i) {
            int id = ids[i];
            const struct expert *e = &b->experts[id];
            if (e->handle || __builtin_popcount((uint32_t)e->recent) < 2)
                continue;
            int uses = __builtin_popcountll(e->recent);
            if (uses > demand) {
                demand = uses;
                best = id;
            }
        }
    }
#endif
    if (best < 0)
        return;
    if (score < 6 && (b->cooldown || !busy)) {
        ++cache.deferred;
        return;
    }
    struct expert *victim = NULL;
    if (b->resident == SLOTS) {
        for (int i = 0; i < EXPERTS; ++i) {
            struct expert *e = &b->experts[i];
            int uses = __builtin_popcount((uint32_t)e->recent);
            if (e->handle && !(e->recent & ((1u << tokens) - 1)) && uses < score) {
                victim = e;
                score = uses;
            }
        }
        if (!victim)
            return;
    }
    const char *src = (const char *)w->data + best*w->nb[2];
    uint32_t h = submit(NULL, src, NULL, w->ne[1], w->ne[0], NV_Q4_K, victim ? victim->handle : 0);
    if (h) {
        if (victim) {
            victim->handle = 0;
            ++cache.evictions;
        } else {
            ++b->resident;
        }
        b->experts[best].handle = h;
        ++cache.inserts;
#ifdef LORICA_Q4_SPARE_EXPERTS
        cache.spare_inserts += normal < 0;
#endif
        b->cooldown = 4;
    }
}

/* A single cache miss used to expose only two independent 256-row jobs.
 * Split the dot products more finely but pack complete Q8_K blocks in the
 * original order. GGML may already have reused the intermediate tensors
 * for the final result, so retain the projections in our own scratch. */
enum { ACT_ROWS = 32, ACT_TILES = FFN/ACT_ROWS, DOWN_ROWS = 128, DOWN_TILES = HIDDEN/DOWN_ROWS };

#if defined(LORICA_Q4_COLD_VNNI) && defined(__x86_64__)
/* Each Q4_K byte holds weights from two adjacent groups of 32. Compute
 * both groups in one VNNI vector, then fold the integer products into
 * the eight AVX2 lanes before the first FP32 operation. */
__attribute__((target("avx2,fma,f16c,avx512f,avx512vl,avx512vnni")))
static void cold_vnni(const block_q4_K *weights, const block_q8_K *x,
                      float *out, int rows, int blocks)
{
    const __m512i shift = _mm512_maskz_set1_epi32(0xff00, 4);
    for (int r = 0; r < rows; ++r) {
        __m256 sums = _mm256_setzero_ps();
        __m128 bias = _mm_setzero_ps();
        for (int b = 0; b < blocks; ++b) {
            const block_q4_K *w = weights + r*blocks + b;
            /* Low six bits encode groups 0..3. The top two bits
             * complete the nibbles for groups 4..7. */
            uint32_t s, m, hi;
            memcpy(&s, w->scales, 4);
            memcpy(&m, w->scales + 4, 4);
            memcpy(&hi, w->scales + 8, 4);
            uint32_t s4 = (hi & 0x0f0f0f0f) | ((s >> 2) & 0x30303030);
            uint32_t m4 = ((hi >> 4) & 0x0f0f0f0f) | ((m >> 2) & 0x30303030);
            __m128i scales = _mm_set_epi32(0, 0, s4, s & 0x3f3f3f3f);
            __m128i mins = _mm_set_epi32(0, 0, m4, m & 0x3f3f3f3f);
            __m256i mn = _mm256_cvtepu8_epi16(_mm_unpacklo_epi8(mins, mins));
            __m256i sub = _mm256_madd_epi16(mn, _mm256_loadu_si256((const __m256i *)x[b].bsums));
            __m128i pairs = _mm_hadd_epi32(_mm256_castsi256_si128(sub), _mm256_extracti128_si256(sub, 1));
            bias = _mm_fmadd_ps(_mm_set1_ps(-_cvtsh_ss(w->dmin)*x[b].d), _mm_cvtepi32_ps(pairs), bias);

            __m512i scale = _mm512_cvtepu8_epi32(scales);
            __m512i acc = _mm512_setzero_si512();
#pragma GCC unroll 4
            for (int g = 0; g < 4; ++g) {
                __m256i q = _mm256_loadu_si256((const __m256i *)(w->qs + g*32));
                __m512i both = _mm512_srlv_epi32(_mm512_broadcast_i64x4(q), shift);
                __m512i codes = _mm512_and_si512(both, _mm512_set1_epi32(15*0x01010101));
                __m512i act = _mm512_loadu_si512(x[b].qs + g*64);
                __m512i products = _mm512_dpbusd_epi32(_mm512_setzero_si512(), codes, act);
                __m512i idx = _mm512_mask_set1_epi32(_mm512_set1_epi32(2*g), 0xff00, 2*g+1);
                __m512i factors = _mm512_permutexvar_epi32(idx, scale);
                acc = _mm512_add_epi32(acc, _mm512_mullo_epi32(products, factors));
            }
            __m256i dot8 = _mm256_add_epi32(_mm512_castsi512_si256(acc), _mm512_extracti64x4_epi64(acc, 1));
            sums = _mm256_fmadd_ps(_mm256_set1_ps(_cvtsh_ss(w->d)*x[b].d), _mm256_cvtepi32_ps(dot8), sums);
        }
        __m128 sum = _mm_add_ps(_mm256_castps256_ps128(sums), _mm256_extractf128_ps(sums, 1));
        sum = _mm_add_ps(sum, _mm_movehl_ps(sum, sum));
        bias = _mm_add_ps(bias, _mm_movehl_ps(bias, bias));
        sum = _mm_add_ss(sum, _mm_movehdup_ps(sum));
        bias = _mm_add_ss(bias, _mm_movehdup_ps(bias));
        out[r] = _mm_cvtss_f32(_mm_add_ss(sum, bias));
    }
}
#endif

static void cold_dot(const struct ggml_tensor *w, const char *src, const void *x,
                     float *y, int start, int end)
{
#if defined(LORICA_Q4_COLD_VNNI) && defined(__x86_64__)
    if (q8_vnni_available()) {
        cold_vnni((const block_q4_K *)(src + start*w->nb[1]), x, y + start, end-start, w->ne[0]/256);
        return;
    }
#endif
    dot(w, src, x, y, start, end);
}

static void gate_up(struct ggml_tensor *const *dst, const void *x, int id,
                    unsigned slot, int start, int end, bool replay)
{
    for (int m = 0; m < 2; ++m) {
        const struct ggml_tensor *w = dst[m]->src[0];
        const char *src = (const char *)w->data + id*w->nb[2];
        if (replay)
            dot(w, src, x, plan.projections[slot][m], start, end);
        else
            cold_dot(w, src, x, plan.projections[slot][m], start, end);
    }
}

static void activate(unsigned slot, unsigned half)
{
    float product[256];
    ggml_vec_swiglu_f32(256, product, plan.projections[slot][0] + half*256,
                        plan.projections[slot][1] + half*256);
    ggml_get_type_traits_cpu(GGML_TYPE_Q8_K)->from_float(product, &plan.intermediate[slot][half], 256);
}

/* All gate/up tasks are claimed before any down task. The last writer
 * of each half acquires all its rows and publishes the quantized block.
 * Keep the other workers available for the down projection even when
 * only one route missed. No worker waits for the GPU owner's return. */
static void chain_cpu(const block_q8_K *input, struct ggml_tensor *const *dst,
                      float *output, const int32_t *ids)
{
    if (!plan.cold)
        return;
    const unsigned activations = ACT_TILES*plan.cold;
    const struct ggml_tensor *w = dst[2]->src[0];
    for (;;) {
        unsigned task = atomic_fetch_add_explicit(&plan.chunk, 1, memory_order_relaxed);
        if (task < activations) {
            unsigned i = plan.cpu[task/ACT_TILES];
            unsigned start = task%ACT_TILES * ACT_ROWS, half = start/256;
            gate_up(dst, input + i/TOP * (HIDDEN/256), ids[i], i, start, start + ACT_ROWS, false);
            if (atomic_fetch_add_explicit(&plan.completed[i][half], 1, memory_order_acq_rel) + 1 == 256/ACT_ROWS) {
                activate(i, half);
                atomic_fetch_add_explicit(&plan.packed[i], 1, memory_order_acq_rel);
            }
            continue;
        }
        task -= activations;
        if (task >= DOWN_TILES*plan.cold)
            return;
        unsigned i = plan.cpu[task/DOWN_TILES];
        int start = task%DOWN_TILES * DOWN_ROWS;
        while (atomic_load_explicit(&plan.packed[i], memory_order_acquire) != FFN/256) {
#if defined(__x86_64__)
            __builtin_ia32_pause();
#endif
        }
        const char *src = (const char *)w->data + ids[i]*w->nb[2];
        cold_dot(w, src, plan.intermediate[i], output + i*HIDDEN, start, start + DOWN_ROWS);
    }
}

static int chain(const void *input, const uint32_t *handles, float *output, unsigned count,
                 unsigned tokens, const uint8_t *route_tokens)
{
#ifdef LORICA_Q4_GPU
    /* Single-column callers keep the original ABI. For a batch, every
     * compact route identifies its own packed token, even across misses. */
#ifdef LORICA_Q4_PROFILE
    uint64_t start = profile_now();
#endif
    long done = syscall(SYS_CHAIN, input, handles, output, (size_t)count,
                        (size_t)(tokens > 1 ? tokens : 0), tokens > 1 ? (uintptr_t)route_tokens : 0);
#ifdef LORICA_Q4_PROFILE
    profile_submit(start, count);
#endif
    if (done == count) {
        ++cache.chains;
        cache.chained += count;
        if (count > cache.chain_max)
            cache.chain_max = count;
        if (tokens > 1) {
            if (cache.prompt) {
                ++cache.prompt_calls;
                cache.prompt_routes += count;
                cache.prompt_tokens += tokens;
                if (tokens > cache.prompt_max)
                    cache.prompt_max = tokens;
            }
            ++cache.multi_calls;
            cache.multi_routes += count;
            cache.multi_tokens += tokens;
            if (tokens > cache.multi_max_tokens)
                cache.multi_max_tokens = tokens;
            if (count > cache.multi_max_routes)
                cache.multi_max_routes = count;
        }
        return 1;
    }
    cache.error = done < 0 && errno ? errno : EIO;
#else
    (void)input; (void)handles; (void)output; (void)count; (void)tokens; (void)route_tokens;
    cache.error = ENODEV;
#endif
    return 0;
}

/* Mode 1 projects one matrix, mode 2 pairs two projections with a shared
 * input, mode 3 chains gate, up, SwiGLU, requantization and down. The
 * paired plan encodes both the matrix and route in a single index. */
static void resident(const block_q8_K *input, float *target, struct ggml_tensor *const *dst,
                     unsigned mode, const int32_t *ids, struct bank **banks,
                     size_t stride, unsigned tokens)
{
    _Static_assert(sizeof(block_q8_K) == 292, "Q8_K activation ABI");
    static block_q8_K packed[TOP][FFN/256];
    _Alignas(64) static float output[CHAIN_ROUTES*HIDDEN];
    uint32_t handles[3*CHAIN_ROUTES];
    uint8_t route_tokens[CHAIN_ROUTES];
    const int full = mode == 3;
    const struct ggml_tensor *w = dst[full ? 2 : 0]->src[0];
    const int n = (int)w->ne[1], k = (int)w->ne[0];
    unsigned first = plan.gpu[0];
    int contiguous = mode != 2 && plan.gpu[plan.hot-1] == first + plan.hot - 1;
    float *y = contiguous ? target + first*n : output;
    const void *x = input;
    for (unsigned j = 0; j < plan.hot; ++j) {
        unsigned i = plan.gpu[j];
        int id = ids[full ? i : i%TOP];
        if (full) {
            route_tokens[j] = i/TOP;
            for (int m = 0; m < 3; ++m)
                handles[m*plan.hot + j] = banks[m]->experts[id].handle;
        } else {
            handles[j] = banks[i/TOP]->experts[id].handle;
        }
    }
    /* Unfused down projections take one packed vector per requested slot. */
    if (!full && k == FFN) {
        if (contiguous && stride)
            x = (const char *)input + first*stride;
        else {
            for (unsigned j = 0; j < plan.hot; ++j)
                memcpy(packed[j], (const char *)input + plan.gpu[j]*stride, sizeof packed[j]);
            x = packed;
        }
    }
    int ok = full ? chain(x, handles, y, plan.hot, tokens, route_tokens)
                  : batch(x, handles, y, n, k, plan.hot, 1);
    if (ok && mode == 2)
        ++cache.pairs;
    for (unsigned j = 0; j < plan.hot; ++j) {
        unsigned i = full ? plan.gpu[j] : plan.gpu[j]%TOP;
        struct ggml_tensor *out = dst[full ? 2 : plan.gpu[j]/TOP];
        w = out->src[0];
        const char *src = (const char *)w->data + ids[i]*w->nb[2];
        const void *qx = (const char *)input + i*stride;
        float *row = (mode == 2 ? (float *)out->data : target) + i*n;
        if (full) {
#ifndef LORICA_Q4_CHECK
            if (!ok)
#endif
            {
                gate_up(dst, input + i/TOP * (HIDDEN/256), ids[i], i, 0, FFN, true);
                for (unsigned half = 0; half < FFN/256; ++half)
                    activate(i, half);
                qx = plan.intermediate[i];
            }
        }
        if (!ok)
            dot(w, src, qx, row, 0, n);
        else if (!contiguous)
            memcpy(row, output + j*n, n*sizeof(float));
#ifdef LORICA_Q4_CHECK
        if (ok)
            verify(w, src, qx, row, n);
#endif
    }
}

static void route_group(const struct ggml_compute_params *p, struct ggml_tensor *const *dst,
                        unsigned mode, unsigned first, unsigned tokens)
{
    const struct ggml_tensor *x = dst[0]->src[1], *index = dst[0]->src[2];
    const int32_t *ids = plan.ids;
    const block_q8_K *input = (const block_q8_K *)p->wdata + first*(HIDDEN/256);
    float *target = (float *)dst[mode == 3 ? 2 : 0]->data + first*TOP*HIDDEN;
    const size_t stride = x->ne[1] == 1 ? 0 : ggml_row_size(GGML_TYPE_Q8_K, x->ne[0]);
    struct bank *banks[3];
    if (!p->ith) {
        /* ggml_argsort_top_k is a view: a token can have 256 physical
         * IDs but just eight selected slots. Do not read the padding. */
        for (unsigned t = 0; t < tokens; ++t)
            memcpy(plan.ids + t*TOP, (const char *)index->data + (first + t)*index->nb[1],
                   TOP*sizeof *ids);
        atomic_store_explicit(&plan.chunk, 0, memory_order_relaxed);
        plan.hot = plan.cold = 0;
        for (unsigned m = 0; m < mode; ++m)
            banks[m] = lookup(dst[m]->src[0], ids, tokens);
        for (unsigned i = 0; i < (mode == 2 ? 2*TOP : tokens*TOP); ++i) {
            int id = ids[mode == 2 ? i%TOP : i];
            struct bank *b = banks[mode == 2 ? i/TOP : 0];
            int hot = b && b->experts[id].handle;
            if (mode == 3) {
                hot = hot && banks[1] && banks[1]->experts[id].handle &&
                      banks[2] && banks[2]->experts[id].handle;
                if (!hot) {
                    for (unsigned h = 0; h < FFN/256; ++h)
                        atomic_store_explicit(&plan.completed[i][h], 0, memory_order_relaxed);
                    atomic_store_explicit(&plan.packed[i], 0, memory_order_relaxed);
                }
            }
            if (hot)
                plan.gpu[plan.hot++] = i;
            else
                plan.cpu[plan.cold++] = i;
        }
        if (mode == 3)
            cache.cold_routes += plan.cold;
        /* Reuse a cold expert's weights across adjacent tokens. Only
         * reorder CPU work, keeping original activation and output slots. */
        if (mode == 3 && tokens > 1) {
            for (unsigned j = 1; j < plan.cold; ++j) {
                unsigned slot = plan.cpu[j], at = j;
                while (at && ids[plan.cpu[at-1]] > ids[slot]) {
                    plan.cpu[at] = plan.cpu[at-1];
                    --at;
                }
                plan.cpu[at] = slot;
            }
        }
    }
    ggml_barrier(p->threadpool);
    if (!p->ith) {
        if (plan.hot)
            resident(input, target, dst, mode, ids, banks, stride, tokens);
        /* Take one progress snapshot so all three banks admit the same id. */
        int busy = atomic_load_explicit(&plan.chunk, memory_order_relaxed) <
                   (int)plan.cold * (mode == 3 ? ACT_TILES/2 : CHUNKS/2);
        for (unsigned m = 0; !cache.prompt && plan.cold && !cache.error && m < mode; ++m)
            if (banks[m])
                promote(banks[m], dst[m]->src[0], ids, tokens, busy);
    }
    if (mode == 3) {
        chain_cpu(input, dst, target, ids);
        return;
    }
    const int rows = (int)dst[0]->ne[0] / CHUNKS;
    for (;;) {
        unsigned chunk = atomic_fetch_add_explicit(&plan.chunk, 1, memory_order_relaxed);
        if (chunk >= plan.cold*CHUNKS)
            break;
        unsigned index = plan.cpu[chunk / CHUNKS], i = index%TOP;
        struct ggml_tensor *out = dst[index/TOP];
        const struct ggml_tensor *w = out->src[0];
        int start = (chunk % CHUNKS)*rows;
        const char *src = (const char *)w->data + ids[i]*w->nb[2];
        const void *qx = (const char *)p->wdata + i*stride;
        float *y = (float *)out->data + i*out->ne[0];
        dot(w, src, qx, y, start, start + rows);
    }
}

static void routed(const struct ggml_compute_params *p, struct ggml_tensor *const *dst,
                   unsigned mode)
{
    const struct ggml_tensor *x = dst[0]->src[1];
#ifdef LORICA_Q4_PROFILE
    if (!p->ith)
        profile_begin(mode != 3 ? PROF_Q4 : x->ne[2] > 1 ? PROF_CHAIN_MULTI : PROF_CHAIN);
#endif
    /* Pack the entire input before writing any potentially aliased output.
     * Each verification batch fits one submission. Longer prompts reuse
     * the same nine-token scratch space between worker barriers. */
    ggml_from_float_t from = ggml_get_type_traits_cpu(GGML_TYPE_Q8_K)->from_float;
    for (int i = p->ith; i < x->ne[1]*x->ne[2]; i += p->nth)
        from((const float *)x->data + i*x->ne[0],
             (block_q8_K *)p->wdata + i*(x->ne[0]/256), x->ne[0]);
    for (unsigned first = 0; first < x->ne[2]; first += CHAIN_TOKENS) {
        if (first)
            ggml_barrier(p->threadpool);
        unsigned remaining = x->ne[2] - first;
        route_group(p, dst, mode, first, remaining < CHAIN_TOKENS ? remaining : CHAIN_TOKENS);
    }
#ifdef LORICA_Q4_PROFILE
    if (!p->ith)
        profile_end(x->ne[2]);
#endif
}

/* Claim from opposite ends of a single [first, end) interval. A cold upload
 * is expensive, so let the CPUs run ahead. As the front tiles become hot,
 * the GPU automatically picks up more of the vocabulary projection. */
static int claim(const uint32_t *tiles, int capacity, int rows, int cols, int *begin, int *end)
{
    uint64_t old = atomic_load_explicit(&plan.interval, memory_order_relaxed);
    for (;;) {
        int lo = (int)(old >> 32), hi = (int)(old & UINT32_MAX);
        if (lo == hi || (tiles && (lo >= capacity * rows || hi-lo < rows)))
            return 0;
        if (tiles) {
            *begin = lo;
            int tile = lo / rows;
            int count = 1;
            /* Cold tiles upload singly. A resident prefix is reusable as
             * one contiguous output range, with just one input vector. */
            if (tiles[tile]) {
                while (count < DENSE_BATCH && tile + count < capacity &&
                       hi-lo >= (count+1)*rows && tiles[tile+count])
                    ++count;
#ifdef LORICA_Q4_Q8_WINDOW
                /* A partial batch can be split either way. A 41-tile
                 * head with 8 columns takes 8 calls split by column but
                 * just 6 in strips of 8 tiles. Prefer direct output on
                 * ties. Never reserve more work than the next strip. */
                if (count < DENSE_BATCH && count*cols > DENSE_BATCH) {
                    int width = DENSE_BATCH/count, height = DENSE_BATCH/cols;
                    if ((count-1)/height < (cols-1)/width)
                        count = height;
                }
#else
                (void)cols;
#endif
            }
            *end = lo += count * rows;
        } else {
            /* The vocabulary can start cold with a quarter million
             * rows. Amortize the shared counter while there is plenty
             * of work, then use small chunks as the two ends meet. */
            int chunk = hi-lo >= DENSE_BATCH*rows ? 256 : 64;
            *end = hi;
            *begin = hi = hi-lo < chunk ? lo : hi-chunk;
        }
        uint64_t next = ((uint64_t)lo << 32) | (unsigned)hi;
        if (atomic_compare_exchange_weak_explicit(&plan.interval, &old, next,
                                                  memory_order_relaxed, memory_order_relaxed))
            return 1;
    }
}

// Keep each immutable matrix's handles together. The vocabulary and all
// wide matrices share a lease. A new model clears it in expert_shutdown.
static uint32_t *dense_handles(const struct ggml_tensor *w, bool create)
{
    if (w->ne[1] >= 32768) {
        if (create && !cache.output)
            cache.output = w->data;
        return cache.output == w->data ? cache.tiles : NULL;
    }
    for (unsigned i = 0; i < WIDE_LAYERS; ++i) {
        struct wide_matrix *m = &cache.wide[i];
        if (create && !m->data)
            m->data = w->data;
        if (m->data == w->data)
            return m->tiles;
    }
    return NULL;
}

/* Each handle covers the same byte count. Only the number of rows
 * changes with the input width, including the masked DFlash graph. */
static int dense_rows(const struct ggml_tensor *w)
{
    return w->ne[0] == 256 ? DENSE_ROWS : DENSE_ROWS * HIDDEN / w->ne[0];
}

static bool target_shape(const struct ggml_tensor *w)
{
#ifdef LORICA_Q4_EXTENDED
    if ((w->ne[0] == 4096 && w->ne[1] == 2048) ||
        (w->ne[0] == 8192 && w->ne[1] == 260) ||
        (w->ne[0] == 256 && w->ne[1] == 8192))
        return true;
#endif
    return w->ne[0] == HIDDEN && (w->ne[1] == 12288 || w->ne[1] == 8192 || w->ne[1] >= 32768);
}

/* Every column uses the same immutable weights. GPU work covers a resident
 * prefix and optionally one new tile. The CPU reuses the remaining weights
 * across the whole window, keeping the single-token reduction order.
 * Return the number of successful GPU tile/column pairs to worker zero. */
static unsigned dense_window(const struct ggml_compute_params *p, struct ggml_tensor *dst,
                             uint32_t *tiles, unsigned capacity, bool upload)
{
    const struct ggml_tensor *w = dst->src[0], *x = dst->src[1];
    const int cols = x->ne[1], rows = w->ne[1];
    const int width = w->ne[0], tile_rows = dense_rows(w);
    const int blocks = width / 32;
    block_q8_0 *packed = p->wdata;
    float *y = dst->data;
    unsigned available = 0;
    int lo = 0, hi = 0, reserved = 0;
    const int span = cols > CHAIN_TOKENS ? CHAIN_TOKENS : cols;
    if (!p->ith) {
        atomic_store_explicit(&plan.interval, rows, memory_order_relaxed);
        if (!cache.error && tiles) {
            while (available < capacity && tiles[available])
                ++available;
            if (upload && available < capacity)
                ++available;
            /* Reserve the first strip before releasing the CPU workers.
             * Even one 64-row claim can strand a 240-row resident tile
             * in a 260-row projection. Other strips remain shared. */
            reserved = available && claim(tiles, available, tile_rows, span, &lo, &hi);
        }
    }
    const ggml_from_float_t pack = ggml_get_type_traits_cpu(GGML_TYPE_Q8_0)->from_float;
    for (int c = p->ith; c < cols; c += p->nth)
        pack((const float *)x->data + c*width, packed + c*blocks, width);
    ggml_barrier(p->threadpool);

    unsigned issued = 0;
    while (reserved || (available && claim(tiles, available, tile_rows, span, &lo, &hi))) {
        reserved = 0;
        unsigned count = (hi-lo)/tile_rows;
        uint32_t *tile = tiles + lo/tile_rows;
        for (int c = 0; c < cols; ) {
            int group = 1;
            const block_q8_0 *qx = packed + c*blocks;
            float *out = y + c*rows + lo;
            if (!*tile) {
                /* claim() isolates the first cold tile. Upload it with
                 * the first column and reuse its handle for the rest. */
                *tile = submit(qx, (const char *)w->data + lo*w->nb[1], out,
                               tile_rows, width, NV_Q8_0 | 0x200, 0);
                if (*tile)
                    ++cache.dense_inserts;
            } else {
                float *result = out;
#ifdef LORICA_Q4_Q8_WINDOW
                group = DENSE_BATCH/count;
                if (group > CHAIN_TOKENS)
                    group = CHAIN_TOKENS;
                if (group > cols-c)
                    group = cols-c;
                if (group > 1)
                    result = plan.dense_out;
#endif
                batch(qx, tile, result, tile_rows, width, count, group);
            }
            if (cache.error) {
                /* A short completion invalidates the entire group.
                 * Preserve earlier groups and replay from this column. */
                for (; c < cols; ++c)
                    dot(w, w->data, packed + c*blocks, y + c*rows, lo, hi);
                available = 0;
                break;
            }
            issued += count*group;
#ifdef LORICA_Q4_Q8_WINDOW
            if (group > 1)
                for (int j = 0; j < group; ++j)
                    memcpy(out + j*rows, plan.dense_out + j*(hi-lo), (hi-lo)*sizeof(float));
#endif
#ifdef LORICA_Q4_CHECK
            for (int j = c; j < c+group; ++j)
                for (int i = lo; i < hi; i += tile_rows)
                    verify(w, (const char *)w->data + i*w->nb[1], packed + j*blocks,
                           y + j*rows + i, tile_rows);
#endif
            c += group;
        }
    }
    const int vnni = q8_vnni_available();
    while (claim(NULL, 0, tile_rows, cols, &lo, &hi)) {
        for (int c = 0; c < cols; c += span) {
            int group = cols-c < span ? cols-c : span;
            if (vnni && q8_vnni_rows(lo, hi, group, blocks, w->data, blocks,
                                     packed + c*blocks, blocks, y + c*rows, rows))
                continue;
            for (int j = c; j < c + group; ++j)
                dot(w, w->data, packed + j*blocks, y + j*rows, lo, hi);
        }
    }
    return issued;
}

static void dense(const struct ggml_compute_params *p, struct ggml_tensor *dst)
{
    const struct ggml_tensor *w = dst->src[0];
    const bool wide = w->ne[1] < 32768;
    const int width = w->ne[0], tile_rows = dense_rows(w);
    const int capacity = wide ? (int)w->ne[1] / tile_rows : TILES;
    uint32_t *handles = NULL;
    if (!p->ith && !cache.error)
        handles = dense_handles(w, dst->ne[1] == 1);
    if (dst->ne[1] > 1) {
        unsigned issued = dense_window(p, dst, handles, capacity, false);
        if (issued && wide) {
            if (cache.prompt) {
                ++cache.prefill_windows;
                cache.prefill_columns += dst->ne[1];
                cache.prefill_tiles += issued;
            } else {
                ++cache.wide_windows;
                cache.wide_columns += dst->ne[1];
                cache.wide_tiles += issued;
            }
            cache.wide_hits += issued;
            if (width != HIDDEN) cache.extra_hits += issued;
        } else if (issued) {
            ++cache.vocab_windows;
            cache.vocab_columns += dst->ne[1];
            cache.vocab_tiles += issued;
        }
        return;
    }
    int start = 0, end = 0, reserved = 0, grow = 0;
    if (!p->ith) {
        atomic_store_explicit(&plan.interval, w->ne[1], memory_order_relaxed);
        reserved = handles && claim(handles, capacity, tile_rows, 1, &start, &end);
        if (reserved && wide && handles[0] && end < capacity*tile_rows) {
            /* One more tile per visit, even when a busy CPU pool could
             * finish the suffix before the first GPU call retires. */
            grow = end + tile_rows;
            atomic_store_explicit(&plan.interval, ((uint64_t)grow << 32) | w->ne[1],
                                  memory_order_relaxed);
        }
        ggml_get_type_traits_cpu(GGML_TYPE_Q8_0)->from_float(dst->src[1]->data, p->wdata, width);
    }
    ggml_barrier(p->threadpool);
    float *y = dst->data;
    if (handles) {
        _Static_assert(sizeof(block_q8_0) == 34, "Q8_0 activation ABI");
        while (reserved || claim(handles, capacity, tile_rows, 1, &start, &end)) {
            reserved = 0;
            uint32_t *tile = handles + start / tile_rows;
            const char *src = (const char *)w->data + start*w->nb[1];
            if (*tile) {
                int tiles = (end-start)/tile_rows;
                if (batch(p->wdata, tile, y + start, tile_rows, width, tiles, 1) && wide) {
                    cache.wide_hits += tiles;
                    if (width != HIDDEN) cache.extra_hits += tiles;
                }
            } else {
                if (wide && (width == 256 ? cache.short_inserts >= SHORT_LIMIT :
                             width == HIDDEN ? cache.wide_inserts - cache.extra_inserts >= WIDE_LIMIT :
                             cache.extra_inserts - cache.short_inserts >= EXTRA_TILES)) {
                    dot(w, w->data, p->wdata, y, start, end);
                    break;
                }
                *tile = submit(p->wdata, src, y + start, tile_rows, width, NV_Q8_0 | 0x200, 0);
                if (*tile) {
                    ++cache.dense_inserts;
                    cache.wide_inserts += wide;
                    cache.extra_inserts += width != HIDDEN;
                    cache.short_inserts += width == 256;
                }
            }
            if (cache.error) {
                dot(w, w->data, p->wdata, y, start, grow ? grow : end);
                break;
            }
#ifdef LORICA_Q4_CHECK
            for (int i = start; i < end; i += tile_rows)
                verify(w, (const char *)w->data + i*w->nb[1], p->wdata, y + i, tile_rows);
#endif
            if (grow) {
                start = end;
                end = grow;
                grow = 0;
                reserved = 1;
            }
        }
    }
    const int vnni = q8_vnni_available(), blocks = width/32;
    while (claim(NULL, 0, tile_rows, 1, &start, &end)) {
        if (vnni && q8_vnni_rows(start, end, 1, blocks, w->data, blocks, p->wdata, blocks, y, w->ne[1]))
            continue;
        dot(w, w->data, p->wdata, y, start, end);
    }
}

#include "dflash-gpu.h"

#ifdef LORICA_Q4_EXTENDED
/* Four 1 MiB tiles cover the two low-rank hyperconnection matrices.
 * The extra four injection rows stay on CPU. The first encounter stages
 * the weights while the other workers compute the full projection. */
static void bf16_projection(const struct ggml_compute_params *p, struct ggml_tensor *dst)
{
    const struct ggml_tensor *w = dst->src[0], *x = dst->src[1];
    int rows = w->ne[1], k = w->ne[0], cols = x->ne[1];
    int height = (1 << 19) / k;
    ggml_bf16_t *packed = p->wdata;
    float *out = dst->data;
    struct wide_matrix *matrix = NULL;
    if (!p->ith) {
        if (!cache.error) {
            for (int i = 0; i < BF16_LAYERS; ++i) {
                if (!cache.bf16[i].data || cache.bf16[i].data == w->data) {
                    matrix = &cache.bf16[i];
                    matrix->data = w->data;
                    break;
                }
            }
        }
        plan.bf16_rows = matrix && matrix->tiles[BF16_TILES-1] ? BF16_TILES * height : 0;
    }
    ggml_from_float_t pack = ggml_get_type_traits_cpu(GGML_TYPE_BF16)->from_float;
    for (int c = p->ith; c < cols; c += p->nth)
        pack((const float *)x->data + c*k, packed + c*k, k);
    ggml_barrier(p->threadpool);
    int prefix = plan.bf16_rows;
    if (matrix && !prefix) {
        for (int i = 0; i < BF16_TILES; ++i) {
            const char *tile = (const char *)w->data + i*height*w->nb[1];
            matrix->tiles[i] = submit(NULL, tile, NULL, height, k, NV_BF16, 0);
            if (!matrix->tiles[i])
                break;
            ++cache.bf16_inserts;
        }
    } else if (matrix) {
        float *gpu = prefix == rows ? out : plan.bf16_out;
        int ok = batch(packed, matrix->tiles, gpu, height, k, BF16_TILES, cols);
        for (int c = 0; c < cols; ++c) {
            float *y = out + c*rows;
            if (!ok) {
                dot(w, w->data, packed + c*k, y, 0, prefix);
                continue;
            }
            if (gpu != out)
                memcpy(y, gpu + c*prefix, prefix*sizeof(float));
#ifdef LORICA_Q4_CHECK
            for (int i = 0; i < prefix; i += height)
                verify(w, (const char *)w->data + i*w->nb[1], packed + c*k, y+i, height);
#endif
        }
    }
    int first = p->nth > 1;
    if (p->ith >= first) {
        int lo = prefix + (rows-prefix)*(p->ith-first)/(p->nth-first);
        int hi = prefix + (rows-prefix)*(p->ith-first+1)/(p->nth-first);
        for (int c = 0; c < cols; ++c)
            dot(w, w->data, packed + c*k, out+c*rows, lo, hi);
    }
}
#endif

static int supported(const struct ggml_compute_params *p, const struct ggml_tensor *dst)
{
    int moe = dst->op == GGML_OP_MUL_MAT_ID;
    if (!cache.enabled || p->use_ref || !p->wdata ||
        (moe ? SLOTS == 0 : TILES == 0 || dst->op != GGML_OP_MUL_MAT))
        return 0;
    const struct ggml_tensor *w = dst->src[0], *x = dst->src[1], *ids = dst->src[2];
    bool bf16 = false;
#ifdef LORICA_Q4_EXTENDED
    bf16 = !moe && w && w->type == GGML_TYPE_BF16;
#endif
    if (!w || !x || !w->buffer || w->extra || !w->data || !x->data || !dst->data ||
        w->type != (moe ? GGML_TYPE_Q4_K : bf16 ? GGML_TYPE_BF16 : GGML_TYPE_Q8_0) ||
        x->type != GGML_TYPE_F32 || dst->type != GGML_TYPE_F32 ||
        dst->src[moe ? 3 : 2] || x->ne[0] != w->ne[0] || dst->ne[0] != w->ne[1] ||
        w->ne[3] != 1 || x->ne[3] != 1 || dst->ne[3] != 1 ||
        x->ne[2] != dst->ne[2] || (!moe && x->ne[2] != 1) ||
        !ggml_is_contiguous(w) || !ggml_is_contiguous(x) || !ggml_is_contiguous(dst) ||
        ggml_backend_buffer_get_usage(w->buffer) != GGML_BACKEND_BUFFER_USAGE_WEIGHTS ||
        !ggml_backend_buffer_is_host(w->buffer))
        return 0;
    if (bf16) {
        /* LLAMAFILE uses a different BF16 reduction on prompt matrices. */
        return ((w->ne[0] == 8192 && (w->ne[1] == 260 || w->ne[1] == 256)) ||
                (w->ne[0] == 256 && w->ne[1] == 8192)) &&
               w->ne[2] == 1 && x->ne[1] >= 1 && x->ne[1] <= CHAIN_TOKENS &&
               (x->ne[1] == 1 || x->ne[1] == cache.window) && dst->ne[1] == x->ne[1] &&
               p->wsize >= sizeof(ggml_bf16_t)*x->ne[0]*x->ne[1];
    } else if (moe) {
        if (x->ne[2] > 1 && x->ne[2] != cache.window && !(x->ne[2] == cache.prompt && cache.prompt < 8))
            return 0;
        if (!ids || !ids->data || ids->type != GGML_TYPE_I32 || dst->src[4] ||
            x->ne[2] < 1 || x->ne[2] > MAX_PREFILL || ids->ne[1] != x->ne[2] ||
            ids->ne[0] != TOP || ids->ne[2] != 1 || ids->ne[3] != 1 ||
            ids->nb[0] != sizeof(int32_t) || ids->nb[1] < TOP*sizeof(int32_t) ||
            ids->nb[1] % sizeof(int32_t) || w->ne[2] != EXPERTS ||
            dst->ne[1] != TOP || (x->ne[1] != 1 && x->ne[1] != TOP) ||
            !((w->ne[0] == HIDDEN && w->ne[1] == FFN && x->ne[1] == 1) ||
              (w->ne[0] == FFN && w->ne[1] == HIDDEN)))
            return 0;
        /* The pinned GGML switches reduction order when any one expert
         * receives eight prompt rows. Count across the *whole* prompt,
         * including nonadjacent groups and strided views. */
        uint8_t loads[EXPERTS] = {0};
        for (int t = 0; t < ids->ne[1]; ++t) {
            const int32_t *route = (const int32_t *)((const char *)ids->data + t*ids->nb[1]);
            for (int i = 0; i < TOP; ++i)
                if ((unsigned)route[i] >= EXPERTS || (cache.prompt && ++loads[route[i]] >= 8))
                    return 0;
        }
        size_t stride = ggml_row_size(GGML_TYPE_Q8_K, x->ne[0]);
        if (p->wsize < stride*x->ne[1]*x->ne[2])
            return 0;
    } else {
        if (!target_shape(w) || w->ne[1] > INT32_MAX ||
            w->ne[2] != 1 || x->ne[1] < 1 || dst->ne[1] != x->ne[1] ||
            x->ne[1] > (cache.prompt && w->ne[1] < 32768 ? MAX_PREFILL : CHAIN_TOKENS) ||
            p->wsize < ggml_row_size(GGML_TYPE_Q8_0, w->ne[0])*x->ne[1])
            return 0;
        if (x->ne[1] > 1) {
            /* Read-only lookup. Use only full matching prompt/verification
             * windows. Never register a matrix on a speculative path. */
            if (w->ne[1] < 32768 && (!LORICA_Q4_WIDE_VERIFY ||
                (x->ne[1] != cache.window && x->ne[1] != cache.prompt)))
                return 0;
            uint32_t *tiles = dense_handles(w, false);
            if (!tiles || !tiles[0])
                return 0;
        }
    }
    return 1;
}

int lorica_expert_forward(const struct ggml_compute_params *p, struct ggml_tensor *dst)
{
    if (draft_active) {
#ifdef LORICA_Q4_PROFILE
        if (!p->ith)
            profile_begin(PROF_DRAFT);
#endif
        int handled = draft_forward(p, dst);
#ifdef LORICA_Q4_PROFILE
        if (!p->ith)
            profile_end(handled ? dst->ne[1] : 0);
#endif
        return handled;
    }
    if (!supported(p, dst))
        return 0;
#ifdef LORICA_Q4_EXTENDED
    if (dst->src[0]->type == GGML_TYPE_BF16) {
        bf16_projection(p, dst);
        return 1;
    }
#endif
    if (dst->op == GGML_OP_MUL_MAT_ID) {
        /* Multiple tokens require the complete four-node chain. */
        if (dst->ne[2] != 1)
            return 0;
        routed(p, &dst, 1);
    } else {
#ifdef LORICA_Q4_PROFILE
        if (!p->ith) {
            const bool wide = dst->ne[0] < 32768;
            profile_begin(wide ? (dst->ne[1] > 1 ? PROF_WIDE_MULTI : PROF_WIDE)
                               : (dst->ne[1] > 1 ? PROF_VOCAB_MULTI : PROF_VOCAB));
        }
#endif
        dense(p, dst);
#ifdef LORICA_Q4_PROFILE
        if (!p->ith)
            profile_end(dst->ne[1]);
#endif
    }
    return 1;
}

int lorica_expert_fuse(const struct ggml_compute_params *p, const struct ggml_cgraph *g, int at)
{
    if (!cache.enabled || draft_active || at + 1 >= g->n_nodes)
        return 0;
    struct ggml_tensor *a = g->nodes[at], *b = g->nodes[at+1];
    if (a->op != GGML_OP_MUL_MAT_ID || b->op != GGML_OP_MUL_MAT_ID ||
        !(a->flags & b->flags & GGML_TENSOR_FLAG_COMPUTE) ||
        a->src[1] != b->src[1] || a->src[2] != b->src[2] ||
        a->ne[0] != FFN || b->ne[0] != FFN || a->data == b->data ||
        !supported(p, a) || !supported(p, b))
        return 0;
#ifndef LORICA_Q4_PAIR_ONLY
    /* GGML checks use counts, graph outputs, view lifetimes and compute
     * flags. Only skip intermediate tensors if all their consumers are
     * inside this exact split SwiGLU subgraph. */
    const enum ggml_op ops[] = { GGML_OP_MUL_MAT_ID, GGML_OP_MUL_MAT_ID,
                                 GGML_OP_GLU, GGML_OP_MUL_MAT_ID };
    int output = at + 3;
    if (ggml_can_fuse_subgraph(g, at, 4, ops, &output, 1)) {
        struct ggml_tensor *glu = g->nodes[at+2], *down = g->nodes[at+3];
        if (ggml_get_glu_op(glu) == GGML_GLU_OP_SWIGLU &&
            ((glu->src[0] == a && glu->src[1] == b) || (glu->src[0] == b && glu->src[1] == a)) &&
            down->src[1] == glu && down->src[2] == a->src[2] && down->ne[0] == HIDDEN &&
            glu->ne[1] == TOP && supported(p, down)) {
            struct ggml_tensor *chain_nodes[] = { glu->src[0], glu->src[1], down };
            routed(p, chain_nodes, 3);
            return 3;
        }
    }
#endif
    if (a->ne[2] != 1)
        return 0;
    routed(p, g->nodes + at, 2);
    return 1;
}
