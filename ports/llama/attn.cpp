// Optional Qwen4 GPU path for the pinned GGML CPU backend.
#include "attn.h"
#include "ggml-cpu-impl.h"

#include <atomic>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <cstring>
#include <vector>
#include <unistd.h>

namespace {
constexpr unsigned gdn = 0, attn = 1;
constexpr unsigned width = 128, heads = 32, record = 3 * width + 2;
constexpr unsigned max_rows = 512, q_heads = 16, kv_heads = 2, depth = 256;
constexpr unsigned seed = 2, advance = 3, clear = 4, download = 5, layers = 40;
bool enabled;
unsigned completed[2], skipped[2], failed[2];
unsigned seeds, advances, downloads;
#ifdef LORICA_Q4_BATCH_ATTN
constexpr unsigned max_window = 9;
#else
constexpr unsigned max_window = 1;
#endif
struct {
    unsigned gdn, tokens, replay, attn, queries;
} windows;
#ifdef LORICA_Q4_PROFILE
uint64_t wait_ns[2];
#ifdef LORICA_Q4_GPU
uint64_t now_ns()
{
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return uint64_t(ts.tv_sec) * 1000000000 + ts.tv_nsec;
}
#endif
#endif
// The pinned graph has one sequence and one cache cell per recurrent
// layer. Only this cell's address survives a call to llama_process.
struct {
    bool active, broken;
    uint64_t live, updated, copies;
    const ggml_tensor *producer[layers];
    void *cell[layers];
} sequence;
// The runner reuses the same staging space for all layers. If multiple
// graphs overlap, the second one can simply take the CPU path.
std::atomic_flag busy = ATOMIC_FLAG_INIT;
alignas(64) float packed[2 * max_window * heads * record];
constexpr unsigned cache_rows = max_window == 1 ? max_rows : 2 * max_rows;
alignas(64) ggml_fp16_t cache[cache_rows][2 * kv_heads * depth];

bool dispatch(unsigned op, unsigned m, unsigned n, unsigned k,
              const void *lhs, const void *rhs, void *dst)
{
#if defined(LORICA_Q4_GPU)
#ifdef LORICA_Q4_PROFILE
    const uint64_t start = now_ns();
#endif
    const bool ok = syscall(531, lhs, rhs, dst, (long)m, (long)n,
                            (uint64_t(op) << 32) | k) == 0;
#ifdef LORICA_Q4_PROFILE
    wait_ns[op == attn ? attn : gdn] += now_ns() - start;
#endif
    return ok;
#else
    (void)op; (void)m; (void)n; (void)k; (void)lhs; (void)rhs; (void)dst;
    return false;
#endif
}

bool submit(unsigned op, unsigned m, unsigned n, unsigned k,
            const void *lhs, const void *rhs, void *dst)
{
    const bool ok = dispatch(op, m, n, k, lhs, rhs, dst);
    ++(ok ? completed : failed)[op];
    return ok;
}

bool shape(const ggml_tensor *t, ggml_type type, int64_t x, int64_t y, int64_t z = 1, int64_t w = 1)
{
    return t && t->data && t->type == type && t->ne[0] == x &&
           t->ne[1] == y && t->ne[2] == z && t->ne[3] == w &&
           t->nb[0] == (type == GGML_TYPE_F16 || type == GGML_TYPE_BF16 ? 2 : 4);
}

const char *row(const ggml_tensor *t, unsigned i, unsigned h = 0, unsigned slice = 0)
{
    return static_cast<const char *>(t->data) + i * t->nb[1] + h * t->nb[2] + slice * t->nb[3];
}

void pack_head(float *out, const ggml_tensor *t, unsigned h, unsigned token)
{
    const char *src = row(t, h % t->ne[1], token);
    if (t->type == GGML_TYPE_F32)
        std::memcpy(out, src, width * sizeof(float));
    else
        ggml_bf16_to_fp32_row(reinterpret_cast<const ggml_bf16_t *>(src), out, width);
}

bool resident_step(ggml_tensor *dst, const void *initial,
                   unsigned fresh, unsigned replay, bool keep)
{
    const auto tag = dst->op_params[3];
    if (tag <= 0 || tag > int(layers) || sequence.broken)
        return false;
    const unsigned layer = tag - 1;
    const uint64_t bit = uint64_t(1) << layer;
    if (sequence.updated & bit) {
        sequence.broken = true;
        return false;
    }
    const bool resident = sequence.live & bit;
    const bool batch = fresh > 1 || replay || keep;
    unsigned op = resident ? advance : seed;
    // 531 ops 6 and 7 read one window per layer. The committed bank
    // contains exactly the prefix that the next GGML call will extend.
    const unsigned layout = fresh | (replay << 8) | (unsigned(keep) << 16);
    if (!dispatch(batch ? op + 4 : op, heads, tag, batch ? layout : width,
                  packed, resident ? nullptr : initial, dst->data)) {
        std::perror("[STATE] recurrent update");
        ++failed[gdn];
        sequence.broken = true;
        return false;
    }
    if (batch) {
        ++windows.gdn;
        windows.tokens += fresh;
        windows.replay += replay;
    }
    ++(resident ? advances : seeds);
    sequence.live |= bit;
    sequence.updated |= bit;
    sequence.producer[layer] = dst;
    return true;
}

bool run_gdn(ggml_tensor *dst)
{
    const auto *q = dst->src[0], *k = dst->src[1], *v = dst->src[2];
    const auto *g = dst->src[3], *beta = dst->src[4], *state = dst->src[5];
    if (!q || !k || !v || v->ne[1] != heads ||
        (v->type != GGML_TYPE_F32 && v->type != GGML_TYPE_BF16))
        return false;
    const int64_t snapshots = dst->op_params[0], count = v->ne[2];
    if (count < 1 || count > max_window || (count > 1 && (!sequence.active || snapshots != 1)) ||
        snapshots < 1 || !shape(dst, GGML_TYPE_F32, heads * width, count + snapshots * width) ||
        !ggml_is_contiguous(dst) ||
        q->ne[1] < 1 || k->ne[1] < 1 || q->ne[1] > heads || k->ne[1] > heads ||
        !shape(q, v->type, width, q->ne[1], count) || !shape(k, v->type, width, k->ne[1], count) ||
        !shape(v, v->type, width, heads, count) || !shape(g, GGML_TYPE_F32, 1, heads, count) ||
        !shape(beta, GGML_TYPE_F32, 1, heads, count) ||
        !shape(state, GGML_TYPE_F32, width, width, heads) || !ggml_is_contiguous(state))
        return false;

    // GGML stores pending K, V, gate and beta when the proposed suffix
    // can be rolled back. rep_n is the number of rows the target kept.
    const auto *pk = dst->src[6], *pv = dst->src[7], *gb = dst->src[8];
    const int pending = dst->op_params[1];
    const bool keep = dst->op_params[2] != 0;
    unsigned replay = 0;
    if (pk || pv || gb || dst->src[9]) {
        if (!pk || !pv || !gb || !shape(dst->src[9], GGML_TYPE_I32, 1, 1))
            return false;
        replay = *static_cast<const int32_t *>(dst->src[9]->data);
        if (keep || replay) {
            if (max_window == 1 || snapshots != 1 || !sequence.active ||
                pending <= 0 || pending > int(max_window) || replay > unsigned(pending) ||
                (keep && count > pending) ||
                !shape(pk, GGML_TYPE_F32, width, k->ne[1], pending) ||
                !shape(pv, GGML_TYPE_F32, width, heads, pending) ||
                !shape(gb, GGML_TYPE_F32, 1, heads, 2 * pending))
                return false;
        }
    } else if (keep) {
        return false;
    }

    for (unsigned t = 0; t < replay + count; ++t) {
        const bool past = t < replay;
        const unsigned token = past ? t : t - replay;
        for (unsigned h = 0; h < heads; ++h) {
            float *x = packed + (t * heads + h) * record;
            if (past)
                std::fill_n(x, width, 0.0f); // replay has no query or score
            else
                pack_head(x, q, h, token);
            pack_head(x + width, past ? pk : k, h, token);
            pack_head(x + 2 * width, past ? pv : v, h, token);
            float gate;
            std::memcpy(&gate, row(past ? gb : g, h, token), sizeof gate);
            x[3 * width] = std::exp(gate);
            std::memcpy(x + 3 * width + 1, row(past ? gb : beta, h, past ? pending + t : token),
                        sizeof(float));
        }
    }
    if (sequence.active && snapshots == 1)
        return resident_step(dst, state->data, count, replay, keep);
    // Only the newest snapshot is written by a single-token evaluation.
    return submit(gdn, heads, 1, width, packed, state->data, dst->data);
}

bool run_attn(ggml_tensor *dst)
{
    const auto *q = dst->src[0], *k = dst->src[1], *v = dst->src[2];
    const auto *mask = dst->src[3], *rows = dst->src[5];
    if (!q || q->ne[1] < 1 || q->ne[1] > max_window || q->ne[3] < 1 || q->ne[3] > max_window)
        return false;
    // Qwen4's indexed graph uses one slice per query up to eight
    // tokens. Nine tokens are padded to two groups of eight queries.
    const unsigned group = q->ne[1], slices = q->ne[3], padded = group * slices;
    const bool grouped = rows && group == 8 && slices == 2;
    if ((slices > 1 && !rows) || (padded > max_window && !grouped) ||
        (padded > 1 && (!sequence.active || !mask)))
        return false;
    float config[3];
    std::memcpy(config, dst->op_params, sizeof config);
    if (config[0] != 1.0f / 16 || config[1] != 0 || config[2] != 0 ||
        dst->src[4] || dst->src[6] || dst->src[7] ||
        !shape(dst, GGML_TYPE_F32, depth, q_heads, group, slices) || !ggml_is_contiguous(dst) ||
        !shape(q, GGML_TYPE_F32, depth, group, q_heads, slices) || !k ||
        k->ne[1] < 1 || k->ne[1] > max_rows ||
        !shape(k, GGML_TYPE_F16, depth, k->ne[1], kv_heads) ||
        !shape(v, GGML_TYPE_F16, depth, k->ne[1], kv_heads))
        return false;
    const int64_t count = rows ? rows->ne[0] : k->ne[1];
    if (count < 1 || count > group * max_rows || (rows && !shape(rows, GGML_TYPE_I32, count, slices)) ||
        (mask && !shape(mask, GGML_TYPE_F16, count, group, 1, slices)))
        return false;

    // Resolve the per-slice lists before comparing them. QSA stores
    // complete blocks in order but can reverse the tail of each query.
    unsigned used = 0, tokens = padded;
    uint16_t indices[max_window][max_rows];
    bool shared = true;
    for (unsigned t = padded; t-- > 0;) {
        const unsigned slice = t / group;
        const auto *visibility = mask ?
            reinterpret_cast<const ggml_fp16_t *>(row(mask, t % group, 0, slice)) : nullptr;
        const auto *list = rows ? reinterpret_cast<const int32_t *>(row(rows, slice)) : nullptr;
        unsigned seen = 0;
        for (int i = 0; i < count; ++i) {
            if (visibility) {
                const auto value = visibility[i];
                if (value == 0xfc00)
                    continue;
                if (value & 0x7fff)
                    return false;
            }
            const int index = list ? list[i] : i;
            if (index < 0)
                continue;
            if (t >= max_window || index >= k->ne[1] || seen >= max_rows)
                return false;
            if (t + 1 < tokens && seen >= used)
                return false;
            if (t + 1 < tokens && indices[tokens-1][seen] != index)
                shared = false;
            indices[t][seen] = index;
            ++seen;
        }
        if (grouped && !used && !seen && t >= max_window) {
            --tokens;
            continue;
        }
        if (tokens > max_window)
            return false;
        if (t + 1 == tokens)
            used = seen;
        if (!seen || seen + (tokens - t - 1) != used)
            return false;
    }
    // Shared prefixes need just the final list. Otherwise keep the
    // original accumulation order of each query and verify that each
    // visible set extends the previous one by exactly one KV row.
    if (!shared && (slices == 1 || tokens * used - tokens * (tokens-1) / 2 > cache_rows))
        return false;
    unsigned written = 0;
    uint8_t member[max_rows] = {};
    for (unsigned t = shared ? tokens-1 : 0; t < tokens; ++t) {
        unsigned added = 0;
        for (unsigned i = 0; i < used - (tokens-1-t); ++i) {
            const unsigned index = indices[t][i];
            if (!shared) {
                if (member[index] == t+1)
                    return false;
                added += member[index] != t;
                member[index] = t+1;
            }
            for (unsigned h = 0; h < kv_heads; ++h) {
                std::memcpy(cache[written] + h * depth, row(k, index, h), depth * sizeof(ggml_fp16_t));
                std::memcpy(cache[written] + (h + kv_heads) * depth, row(v, index, h), depth * sizeof(ggml_fp16_t));
            }
            ++written;
        }
        if (t && !shared && added != 1)
            return false;
    }
    // The pinned CPU backend uses ggml_vec_dot_f16_f32 for half keys.
    // Preserve Q in FP32, including when its heads are strided.
    for (unsigned t = 0; t < tokens; ++t)
        for (unsigned h = 0; h < q_heads; ++h)
            std::memcpy(packed + (t*q_heads + h) * depth, row(q, t % group, h, t / group), depth * sizeof(float));
    if (!submit(attn, tokens * q_heads, shared ? kv_heads : 3, used, packed, cache, dst->data))
        return false;
    if (padded > tokens) {
        // GGML returns zero for a fully masked query. Its view drops
        // these rows, but leave the complete destination initialized.
        auto *out = static_cast<float *>(dst->data);
        std::fill(out + tokens*q_heads*depth, out + padded*q_heads*depth, 0.0f);
    }
    if (tokens > 1) {
        ++windows.attn;
        windows.queries += tokens;
    }
    return true;
}

bool execute(const ggml_compute_params *params, ggml_tensor *dst, unsigned op)
{
    if (!enabled || params->use_ref || !params->wdata || !params->wsize)
        return false;
    // A single byte of the node's work area conveys the result to the
    // other workers. They must all read it before CPU fallback reuses it.
    auto *result = static_cast<unsigned char *>(params->wdata);
    if (params->ith == 0) {
        *result = 0;
        if (!busy.test_and_set(std::memory_order_acquire)) {
            const unsigned failures = failed[op];
            *result = op == gdn ? run_gdn(dst) : run_attn(dst);
            if (!*result && failures == failed[op])
                ++skipped[op];
            busy.clear(std::memory_order_release);
        }
    }
    if (params->nth > 1)
        ggml_barrier(params->threadpool);
    const bool ok = *result;
    if (params->nth > 1)
        ggml_barrier(params->threadpool);
    return ok;
}

#ifdef LORICA_Q4_GPU
// Run before timed requests. Use independent scalar formulas in double
// precision, including the full state a subsequent decode will read.
double error(float actual, double expected)
{
    return std::isfinite(actual) ? std::abs(actual - expected) : INFINITY;
}

bool check_gdn()
{
    constexpr unsigned rows = heads * width;
    std::vector<float> state(rows * width), out(rows * (width + 1), NAN);
    for (unsigned i = 0; i < state.size(); ++i)
        state[i] = (int(i * 37 % 127) - 63) / 256.0f;
    for (unsigned h = 0; h < heads; ++h) {
        float *x = packed + h * record;
        for (unsigned i = 0; i < width * 3; ++i)
            x[i] = (int((i * 11 + h * 19) % 59) - 29) / 256.0f;
        x[width * 3] = (h + 1) / 32.0f;
        x[width * 3 + 1] = (32 - h) / 32.0f;
    }
    if (!submit(gdn, heads, 1, width, packed, state.data(), out.data())) {
        std::perror("[ATTN] GDN startup submission");
        return false;
    }
    double score_err = 0, state_err = 0;
    for (unsigned r = 0; r < rows; ++r) {
        const float *q = packed + (r / width) * record, *k = q + width, *v = k + width;
        const double gate = v[width], beta = v[width + 1];
        double pred = 0, score = 0;
        for (unsigned i = 0; i < width; ++i)
            pred += state[r * width + i] * gate * k[i];
        const double delta = (v[r % width] - pred) * beta;
        for (unsigned i = 0; i < width; ++i) {
            const unsigned j = r * width + i;
            const double updated = state[j] * gate + k[i] * delta;
            state_err = std::max(state_err, error(out[rows + j], updated));
            score += updated * q[i];
        }
        score_err = std::max(score_err, error(out[r], score / std::sqrt(double(width))));
    }
    std::fprintf(stderr, "[ATTN] startup gdn_max_abs=%.8g state_max_abs=%.8g\n", score_err, state_err);
    return score_err < 1e-5 && state_err < 1e-5;
}

bool check_attn()
{
    constexpr unsigned rows = 7, stride = kv_heads * depth;
    std::vector<float> out(q_heads * depth, NAN);
    for (unsigned i = 0; i < out.size(); ++i)
        packed[i] = (int(i * 17 % 43) - 21) / 32.0f;
    for (unsigned r = 0; r < rows; ++r)
        for (unsigned i = 0; i < stride * 2; ++i)
            cache[r][i] = ggml_fp32_to_fp16((int((i * 13 + r * 23) % 89) - 44) / 32.0f);
    if (!submit(attn, q_heads, kv_heads, rows, packed, cache, out.data())) {
        std::perror("[ATTN] attention startup submission");
        return false;
    }
    double err = 0;
    for (unsigned h = 0; h < q_heads; ++h) {
        const unsigned kv = h * kv_heads / q_heads * depth;
        double weight[rows], sum = 0;
        for (unsigned r = 0; r < rows; ++r) {
            double dot = 0;
            for (unsigned i = 0; i < depth; ++i)
                dot += packed[h * depth + i] * ggml_fp16_to_fp32(cache[r][kv + i]);
            weight[r] = std::exp(dot / std::sqrt(double(depth)));
            sum += weight[r];
        }
        for (unsigned i = 0; i < depth; ++i) {
            double value = 0;
            for (unsigned r = 0; r < rows; ++r)
                value += weight[r] * ggml_fp16_to_fp32(cache[r][stride + kv + i]);
            err = std::max(err, error(out[h * depth + i], value / sum));
        }
    }
    std::fprintf(stderr, "[ATTN] startup attention_max_abs=%.8g\n", err);
    return err < 1e-5;
}
#endif
} // namespace

int lorica_attn_init(void)
{
#ifdef LORICA_Q4_GPU
    enabled = check_gdn() && check_attn();
    completed[gdn] = completed[attn] = 0;
#ifdef LORICA_Q4_PROFILE
    wait_ns[gdn] = wait_ns[attn] = 0;
#endif
#endif
    return enabled;
}

void lorica_attn_stats(void)
{
    if (enabled) {
        std::printf("[ATTN] gdn=%u attn=%u cpu_gdn=%u cpu_attn=%u failed_gdn=%u failed_attn=%u\n",
                    completed[gdn], completed[attn], skipped[gdn], skipped[attn], failed[gdn], failed[attn]);
        std::printf("[STATE] seeds=%u advances=%u downloads=%u\n", seeds, advances, downloads);
#ifdef LORICA_Q4_BATCH_ATTN
        std::printf("[ATTN-WINDOW] gdn=%u tokens=%u replay=%u attn=%u queries=%u\n",
                    windows.gdn, windows.tokens, windows.replay, windows.attn, windows.queries);
#endif
#ifdef LORICA_Q4_PROFILE
        std::printf("[PROFILE-ATTN] gdn_ns=%llu attn_ns=%llu\n",
                    (unsigned long long)wait_ns[gdn], (unsigned long long)wait_ns[attn]);
#endif
    }
}

int lorica_attn_reset(void)
{
    sequence = {};
    if (enabled && !dispatch(clear, 0, 0, 0, nullptr, nullptr, nullptr)) {
        std::perror("[STATE] recurrent reset");
        sequence.broken = true;
        return 0;
    }
    return 1;
}

int lorica_attn_begin(void)
{
    if (!enabled || sequence.broken || sequence.active)
        return 0;
    sequence.active = true;
    sequence.updated = sequence.copies = 0;
    return 1;
}

int lorica_attn_end(void)
{
    if (!sequence.active)
        return 0;
    sequence.active = false;
    // Never consume logits from a partial step or from CPU fallback
    // reading a stale cache. A new prompt must reset after any failure.
    if (sequence.live != sequence.updated || sequence.updated != sequence.copies)
        sequence.broken = true;
    return !sequence.broken;
}

int lorica_attn_flush(void)
{
    if (sequence.active || sequence.broken)
        return 0;
    if (!sequence.live)
        return 1;
    for (unsigned i = 0; i < layers; ++i) {
        if (!(sequence.live & (uint64_t(1) << i)))
            continue;
        if (!dispatch(download, heads, i + 1, width, nullptr, nullptr, sequence.cell[i])) {
            std::perror("[STATE] recurrent download");
            sequence.broken = true;
            return 0;
        }
        ++downloads;
    }
    return lorica_attn_reset();
}

bool lorica_q4_state_copy(const ggml_compute_params *params, const ggml_tensor *dst)
{
    // In both delta-net graph variants the only reader of the state
    // tail is a view copied to get_s_l(il). The GPU writes scores only.
    const auto *view = dst->src[0];
    if (!sequence.active || !view || view->op != GGML_OP_VIEW ||
        !shape(dst, GGML_TYPE_F32, heads * width * width, 1) || !ggml_is_contiguous(dst))
        return false;
    const auto *source = view->src[0];
    if (!source || source->op != GGML_OP_GATED_DELTA_NET ||
        source->ne[1] <= width || source->ne[1] > width + max_window ||
        view->view_offs != (source->ne[1] - width) * heads * width * sizeof(float) ||
        source->op_params[3] <= 0 || source->op_params[3] > int(layers))
        return false;
    const unsigned layer = source->op_params[3] - 1;
    const uint64_t bit = uint64_t(1) << layer;
    if (!(sequence.updated & bit) || source != sequence.producer[layer])
        return false;
    if (params->ith == 0) {
        sequence.cell[layer] = dst->data;
        sequence.copies |= bit;
    }
    return true;
}

bool lorica_q4_gdn(const ggml_compute_params *params, ggml_tensor *dst)
{
    return execute(params, dst, gdn);
}

bool lorica_q4_attn(const ggml_compute_params *params, ggml_tensor *dst)
{
    return execute(params, dst, attn);
}
