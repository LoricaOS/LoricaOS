// Host regression. Build as C++20 with the pinned ggml/include, ggml/src
// and ggml/src/ggml-cpu include paths, libggml-base and pthread. Exercise
// the actual packing and thread handoff with a simulated device.
#include "ggml-cpu-impl.h"
#include <barrier>
#include <cassert>
#include <thread>
#include <unistd.h>

static std::barrier workers(4);
static void sync_workers(ggml_threadpool *) { workers.arrive_and_wait(); }
static long mock(int, const void *, const void *, void *, long, long, uint64_t);
#define syscall mock
#define ggml_barrier sync_workers
#define LORICA_Q4_GPU
#include "attn.cpp"
#undef syscall
#undef ggml_barrier

static unsigned calls;
static bool fail, corrupt;
static std::vector<float> slots[40];

static long mock(int nr, const void *lhs, const void *rhs, void *dst,
                 long m, long n, uint64_t descriptor)
{
    ++calls;
    assert(nr == 531);
    const unsigned op = descriptor >> 32, count = descriptor;
    auto *out = static_cast<float *>(dst);
    const auto *x = static_cast<const float *>(lhs);
    if (fail) {
        errno = EIO;
        return -1;
    }
    if (op == 4) {
        assert(!lhs && !rhs && !dst && !m && !n && !count);
        for (auto &slot : slots)
            slot.clear();
        return 0;
    }
    assert(dst);
    // Reduce each window to the single-step reference, preserving the
    // launch count and a copy of the state at the rollback boundary.
    if (op == 6 || op == 7) {
        const unsigned fresh = count & 255, replay = (count >> 8) & 255;
        const bool keep = count >> 16;
        assert((count >> 16) <= 1 && fresh && fresh <= 9 && replay <= 9);
        assert(n >= 1 && n <= 40 && bool(rhs) == (op == 6));
        auto &slot = slots[n - 1];
        std::vector<float> snapshot, discard(4096);
        for (unsigned t = 0; t < fresh + replay; ++t) {
            if (keep && t == replay) {
                const auto *base = t || !rhs ? slot.data() : static_cast<const float *>(rhs);
                snapshot.assign(base, base + 4096 * 128);
            }
            --calls;
            unsigned step = !t && rhs ? 2 : 3;
            assert(!mock(nr, x + t*32*386, t ? nullptr : rhs,
                         t < replay ? discard.data() : out + (t-replay)*4096,
                         m, n, (uint64_t(step) << 32) | 128));
        }
        if (keep)
            slot.swap(snapshot);
        return 0;
    }
    if (op == 1 && m > 16) {
        assert(m % 16 == 0 && m <= 144 && m / 16 <= count && (n == 2 || n == 3));
        const auto *kv = static_cast<const ggml_fp16_t *>(rhs);
        for (int t = 0; t < m/16; ++t) {
            --calls;
            unsigned length = count - m/16 + t + 1;
            assert(!mock(nr, x + t*4096, kv, out + t*4096, 16, 2, (1ull << 32) | length));
            if (n == 3)
                kv += length * 1024;
        }
        return 0;
    }
    if (op != 1) {
        assert(m == 32 && n >= 1 && n <= 40 && count == 128);
        auto &slot = slots[n - 1];
        if (op == 5) {
            assert(!lhs && !rhs && !slot.empty());
            std::memcpy(dst, slot.data(), slot.size() * sizeof(float));
            return 0;
        }
        assert(lhs && (op == 0 || op == 2 || op == 3));
        if (op == 0)
            assert(n == 1 && rhs);
        if (op == 2) {
            assert(slot.empty() && rhs);
            slot.resize(4096 * 128);
        }
        if (op == 3)
            assert(!slot.empty() && !rhs);
        auto *state = op == 0 ? out + 4096 : slot.data();
        if (rhs)
            std::memcpy(state, rhs, 4096 * 128 * sizeof(float));
        for (int r = 0; r < 4096; ++r) {
            float *s = state + r * 128;
            const float *q = x + 386 * (r / 128);
            float delta = q[256 + r % 128];
            for (int i = 0; i < 128; ++i) {
                s[i] *= q[384];
                delta -= s[i] * q[128 + i];
            }
            out[r] = 0;
            for (int i = 0; i < 128; ++i) {
                s[i] += q[128 + i] * (delta * q[385]);
                out[r] += q[i] * s[i];
            }
            out[r] /= std::sqrt(128.0f);
        }
        if (corrupt)
            state[4096 * 128 - 1] = NAN;
    } else {
        assert(lhs && rhs && m == 16 && n == 2 && count >= 1 && count <= 512);
        for (int h = 0; h < 16; ++h) {
            const auto *key = static_cast<const ggml_fp16_t *>(rhs) + (h / 8) * 256;
            float total = 0;
            std::fill_n(out, 256, 0);
            for (unsigned r = 0; r < count; ++r, key += 1024) {
                float product = 0;
                for (int i = 0; i < 256; ++i)
                    product += x[256 * h + i] * ggml_fp16_to_fp32(key[i]);
                float weight = std::exp(product / 16);
                total += weight;
                for (int i = 0; i < 256; ++i)
                    out[i] += ggml_fp16_to_fp32(key[512 + i]) * weight;
            }
            for (int i = 0; i < 256; ++i)
                out[i] /= total;
            out += 256;
        }
    }
    return 0;
}

static ggml_tensor tensor(ggml_type type, void *data, int x, int y, int z = 1, int w = 1)
{
    ggml_tensor t{};
    t.data = data;
    t.type = type;
    t.ne[0] = x; t.ne[1] = y; t.ne[2] = z; t.ne[3] = w;
    t.nb[0] = ggml_type_size(type);
    for (int i = 1; i < 4; ++i)
        t.nb[i] = t.nb[i-1] * t.ne[i-1];
    return t;
}

static void run(ggml_tensor &dst, bool gdn_op, bool expected, int submissions)
{
    unsigned char scratch = 42;
    std::thread group[4];
    unsigned start = calls;
    for (int i = 0; i < 4; ++i) {
        group[i] = std::thread([&, i] {
            ggml_compute_params p{i, 4, sizeof scratch, &scratch, nullptr, false};
            assert((gdn_op ? lorica_q4_gdn : lorica_q4_attn)(&p, &dst) == expected);
            if (!expected && !i)
                scratch = 42; // GGML worker zero may reuse scratch immediately
        });
    }
    for (auto &worker : group)
        worker.join();
    assert(calls == start + submissions);
}

static void test_gdn()
{
    std::vector<float> q(16 * 132), k(16 * 128), v(32 * 128), gate(32), beta(32, 0.5f);
    std::vector<float> state(32 * 128 * 128), out(4096 * 257, -1);
    for (unsigned h = 0; h < 16; ++h) {
        q[h * 132 + h] = 1;
        k[h * 128 + h] = 1;
    }
    for (unsigned h = 0; h < 32; ++h) {
        v[h * 128 + 34] = h;
        gate[h] = std::log(0.5f);
        state[(h * 128 + 34) * 128 + h % 16] = 4;
    }
    auto tq = tensor(GGML_TYPE_F32, q.data(), 128, 16);
    tq.nb[1] = 132 * sizeof(float);
    auto tk = tensor(GGML_TYPE_F32, k.data(), 128, 16);
    auto tv = tensor(GGML_TYPE_F32, v.data(), 128, 32);
    auto tg = tensor(GGML_TYPE_F32, gate.data(), 1, 32);
    auto tb = tensor(GGML_TYPE_F32, beta.data(), 1, 32);
    auto ts = tensor(GGML_TYPE_F32, state.data(), 128, 128, 32);
    auto dst = tensor(GGML_TYPE_F32, out.data(), 4096, 257);
    dst.src[0] = &tq; dst.src[1] = &tk; dst.src[2] = &tv;
    dst.src[3] = &tg; dst.src[4] = &tb; dst.src[5] = &ts;
    dst.op_params[0] = 2;
    run(dst, true, true, 1);
    for (int h = 0; h < 32; ++h) {
        const int j = h * 128 + 34;
        const float value = 1 + h * 0.5f;
        assert(std::abs(out[j] - value / std::sqrt(128.0f)) < 1e-6f);
        assert(out[4096 + j * 128 + h % 16] == value);
        assert(out[4096 * 129 + j * 128 + h % 16] == -1);
    }
    dst.src[6] = &tk; // replay
    run(dst, true, false, 0);
    dst.src[6] = nullptr;
    tg.ne[0] = 128; // vector decay
    run(dst, true, false, 0);
}

static void test_attn()
{
    std::vector<float> q(4096, 0), out(4096, -1);
    q[0] = 1.0001f; // half precision would round this to one
    q.back() = -0.9901f;
    std::vector<ggml_fp16_t> k(5 * 512), v(5 * 512);
    for (unsigned i = 0; i < v.size(); ++i)
        v[i] = ggml_fp32_to_fp16(i / 256);
    auto tq = tensor(GGML_TYPE_F32, q.data(), 256, 1, 16);
    auto tk = tensor(GGML_TYPE_F16, k.data(), 256, 5, 2);
    auto tv = tensor(GGML_TYPE_F16, v.data(), 256, 5, 2);
    tk.nb[1] = tv.nb[1] = 1024;
    tk.nb[2] = tv.nb[2] = 512;
    ggml_fp16_t mask[] = {0, 0xfc00, 0, 0};
    int32_t rows[] = {4, 3, -1, 1};
    auto tm = tensor(GGML_TYPE_F16, mask, 4, 1);
    auto tr = tensor(GGML_TYPE_I32, rows, 4, 1);
    auto dst = tensor(GGML_TYPE_F32, out.data(), 256, 16);
    dst.src[0] = &tq; dst.src[1] = &tk; dst.src[2] = &tv;
    dst.src[3] = &tm; dst.src[5] = &tr;
    float scale = 1.0f / 16;
    std::memcpy(dst.op_params, &scale, sizeof scale);
    run(dst, false, true, 1);
    assert(std::equal(q.begin(), q.end(), packed));
    for (int i = 0; i < 4096; ++i)
        assert(out[i] == 5 + i / 2048);
    fail = true;
    run(dst, false, false, 1);
    fail = false;
    mask[0] = ggml_fp32_to_fp16(1);
    run(dst, false, false, 0);
    mask[0] = mask[3] = 0xfc00;
    run(dst, false, false, 0);
    mask[0] = 0;
    rows[0] = 5;
    run(dst, false, false, 0);
}

static void test_residency()
{
    // Two layers share a result allocation. Cache cells persist across
    // calls, but GGML's result tail is scratch and must never be copied.
    constexpr unsigned cells = 4096 * 128;
    std::vector<float> q(128), v(4096, 7), gate(32, std::log(0.5f)), beta(32, 0.5f);
    std::vector<float> a(cells, 2), b(cells, 10), out(4096 + cells, -123);
    q[0] = 1;
    auto tq = tensor(GGML_TYPE_F32, q.data(), 128, 1);
    auto tv = tensor(GGML_TYPE_F32, v.data(), 128, 32);
    auto tg = tensor(GGML_TYPE_F32, gate.data(), 1, 32);
    auto tb = tensor(GGML_TYPE_F32, beta.data(), 1, 32);
    auto src = tensor(GGML_TYPE_F32, a.data(), 128, 128, 32);
    auto dst = tensor(GGML_TYPE_F32, out.data(), 4096, 129);
    dst.op = GGML_OP_GATED_DELTA_NET;
    dst.src[0] = dst.src[1] = &tq;
    dst.src[2] = &tv; dst.src[3] = &tg; dst.src[4] = &tb; dst.src[5] = &src;
    dst.op_params[0] = 1;
    auto tail = tensor(GGML_TYPE_F32, out.data() + 4096, 128, 128, 32);
    tail.op = GGML_OP_VIEW;
    tail.src[0] = &dst;
    tail.view_offs = 4096 * sizeof(float);
    auto copy = tensor(GGML_TYPE_F32, a.data(), cells, 1);
    copy.op = GGML_OP_CPY;
    copy.src[0] = &tail;
    auto step = [&](int id, float *cell, float expected) {
        src.data = copy.data = cell;
        dst.op_params[3] = id;
        run(dst, true, true, 1);
        assert(std::abs(out[0] - expected / std::sqrt(128.0f)) < 1e-6f);
        assert(out[4096] == -123 && out.back() == -123);
        for (int i = 0; i < 4; ++i) {
            ggml_compute_params params{i, 4, 0, nullptr, nullptr, false};
            auto unrelated = tail;
            unrelated.view_offs = 0;
            copy.src[0] = &unrelated;
            assert(!lorica_q4_state_copy(&params, &copy));
            copy.src[0] = &tail;
            assert(lorica_q4_state_copy(&params, &copy));
        }
    };

    assert(lorica_attn_reset() && lorica_attn_begin());
    assert(!lorica_attn_begin() && !lorica_attn_flush());
    step(1, a.data(), 4);
    step(39, b.data(), 6);
    assert(lorica_attn_end() && !lorica_attn_end());
    assert(a[0] == 2 && b[0] == 10);
    assert(lorica_attn_begin());
    step(39, b.data(), 5);
    step(1, a.data(), 4.5f);
    assert(lorica_attn_end());
    assert(a[0] == 2 && b[0] == 10);
    assert(lorica_attn_flush());
    assert(a[0] == 4.5f && a.back() == 0.5f && b[0] == 5 && b.back() == 2.5f);
    assert(slots[0].empty() && slots[38].empty());
    assert(seeds == 2 && advances == 2 && downloads == 2);

    // Replayed tokens belong to GGML. A subsequent single-token call
    // seeds from the newly committed host state, even in a replay graph.
    int32_t pending = 1;
    auto replay = tensor(GGML_TYPE_I32, &pending, 1, 1);
    dst.src[6] = &tq; dst.src[7] = &tv; dst.src[8] = &tg; dst.src[9] = &replay;
    assert(lorica_attn_begin());
    run(dst, true, false, 0);
    assert(lorica_attn_end());
    pending = 0;
    a[0] = 12;
    assert(lorica_attn_begin());
    step(1, a.data(), 6.5f);
    assert(lorica_attn_end() && lorica_attn_begin());
    fail = true;
    run(dst, true, false, 1);
    fail = false;
    assert(!lorica_attn_end() && !lorica_attn_begin() && !lorica_attn_flush());
    assert(lorica_attn_reset() && lorica_attn_begin());
    run(dst, true, true, 1);
    assert(!lorica_attn_end()); // missing state destination
    assert(lorica_attn_reset() && lorica_attn_begin());
    step(1, a.data(), 6.5f);
    assert(lorica_attn_end() && lorica_attn_begin());
    assert(!lorica_attn_end()); // skipped live layer
    assert(lorica_attn_reset() && slots[0].empty());
    assert(lorica_attn_begin());
    step(1, a.data(), 6.5f);
    assert(lorica_attn_end());
    fail = true;
    assert(!lorica_attn_flush());
    fail = false;
    assert(!lorica_attn_begin() && !lorica_attn_flush() && a[0] == 12);
    assert(lorica_attn_reset() && slots[0].empty());
}

#ifdef LORICA_Q4_BATCH_ATTN
static void test_replay(unsigned second_kept, float final_state)
{
    // Each row here updates one state element to (state + value) / 2.
    // The first window accepts two rows and rejects the outlier.
    const auto before = windows;
    constexpr unsigned cells = 4096 * 128;
    std::vector<float> q(128 * 3), v(4096 * 3), gates(32 * 6);
    std::vector<float> state(cells), out(cells + 4096 * 3, -123);
    for (unsigned i = 0; i < 3; ++i) {
        q[128 * i] = 1;
        std::fill_n(v.data() + 4096 * i, 4096, i == 0 ? 4 : i == 1 ? 8 : 100);
    }
    std::fill_n(gates.data() + 96, 96, 0.5f);
    auto tq = tensor(GGML_TYPE_F32, q.data(), 128, 1, 3);
    auto tv = tensor(GGML_TYPE_F32, v.data(), 128, 32, 3);
    auto tg = tensor(GGML_TYPE_F32, gates.data(), 1, 32, 3);
    auto tb = tensor(GGML_TYPE_F32, gates.data() + 96, 1, 32, 3);
    auto ts = tensor(GGML_TYPE_F32, state.data(), 128, 128, 32);
    auto pk = tq, pv = tv;
    auto gb = tensor(GGML_TYPE_F32, gates.data(), 1, 32, 6);
    int32_t accepted = 4;
    auto rep = tensor(GGML_TYPE_I32, &accepted, 1, 1);
    auto dst = tensor(GGML_TYPE_F32, out.data(), 4096, 131);
    dst.op = GGML_OP_GATED_DELTA_NET;
    dst.op_params[0] = 1; dst.op_params[1] = 3;
    dst.op_params[2] = 1; dst.op_params[3] = 7;
    dst.src[0] = dst.src[1] = &tq;
    dst.src[2] = &tv; dst.src[3] = &tg; dst.src[4] = &tb; dst.src[5] = &ts;
    dst.src[6] = &pk; dst.src[7] = &pv; dst.src[8] = &gb; dst.src[9] = &rep;
    auto remember = [&](unsigned n) {
        ggml_compute_params p{0, 1, 0, nullptr, nullptr, false};
        auto tail = tensor(GGML_TYPE_F32, out.data() + n*4096, cells, 1);
        tail.op = GGML_OP_VIEW;
        tail.src[0] = &dst;
        auto copy = tensor(GGML_TYPE_F32, state.data(), cells, 1);
        copy.src[0] = &tail;
        tail.view_offs = 4096 * sizeof(float);
        assert(lorica_q4_state_copy(&p, &copy) == (n == 1));
        tail.view_offs *= n;
        assert(lorica_q4_state_copy(&p, &copy));
        assert(lorica_attn_end());
    };

    assert(lorica_attn_reset() && lorica_attn_begin());
    run(dst, true, false, 0); // accepted > pending
    accepted = 0;
    run(dst, true, true, 1);
    remember(3);
    const float expected[] = {2, 5, 52.5f};
    for (unsigned i = 0; i < 4096 * 3; ++i)
        assert(std::abs(out[i] - expected[i/4096] / std::sqrt(128.0f)) < 1e-6f);
    assert(slots[6] == state && out[4096 * 3] == -123);

    accepted = 2;
    std::vector<float> next(4096 * 3);
    if (second_kept) {
        // Replay the first prefix and score the next proposals in one
        // launch. Only the replayed prefix may enter the committed bank.
        const float values[] = {7, 13, 27}, scores[] = {6, 9.5f, 18.25f};
        for (unsigned i = 0; i < 3; ++i)
            std::fill_n(next.data() + 4096*i, 4096, values[i]);
        tv.data = next.data();
        assert(lorica_attn_begin());
        run(dst, true, true, 1);
        remember(3);
        for (unsigned i = 0; i < 4096 * 3; ++i)
            assert(std::abs(out[i] - scores[i/4096] / std::sqrt(128.0f)) < 1e-6f);
        for (unsigned i = 0; i < 4096; ++i)
            assert(slots[6][128*i] == 5 && state[128*i] == 0);
        assert(out[4096 * 3] == -123);
        pv = tv; // GGML retains the latest window for the next call
        accepted = second_kept;
    }

    std::vector<float> correction(4096, 7);
    tq.ne[2] = tg.ne[2] = tb.ne[2] = 1;
    tv = tensor(GGML_TYPE_F32, correction.data(), 128, 32);
    dst.ne[1] = 129;
    dst.op_params[2] = 0;
    assert(lorica_attn_begin());
    run(dst, true, true, 1);
    remember(1);
    assert(slots[6][0] == final_state && state[0] == 0);
    assert(lorica_attn_flush());
    for (unsigned i = 0; i < 4096; ++i) {
        assert(std::abs(out[i] - final_state / std::sqrt(128.0f)) < 1e-6f);
        assert(state[128*i] == final_state);
    }
    assert(windows.gdn - before.gdn == (second_kept ? 3u : 2u));
    assert(windows.tokens - before.tokens == (second_kept ? 7u : 4u));
    assert(windows.replay - before.replay == 2 + second_kept);
}

static void test_causal_prefix()
{
    std::vector<float> q(4096 * 3), out(q.size(), -1);
    for (unsigned i = 0; i < q.size(); ++i)
        q[i] = i;
    std::vector<ggml_fp16_t> k(5 * 512), v(k.size());
    for (unsigned i = 0; i < v.size(); ++i)
        v[i] = ggml_fp32_to_fp16(i / 256);
    auto tq = tensor(GGML_TYPE_F32, q.data(), 256, 3, 16);
    auto tk = tensor(GGML_TYPE_F16, k.data(), 256, 5, 2);
    auto tv = tensor(GGML_TYPE_F16, v.data(), 256, 5, 2);
    constexpr ggml_fp16_t hidden = 0xfc00;
    ggml_fp16_t mask[] = {0,0,0,hidden,hidden, 0,0,0,0,hidden, 0,0,0,0,0};
    int32_t rows[] = {4, -1, 0, 1, 2};
    auto tm = tensor(GGML_TYPE_F16, mask, 5, 3);
    auto tr = tensor(GGML_TYPE_I32, rows, 5, 1);
    auto dst = tensor(GGML_TYPE_F32, out.data(), 256, 16, 3);
    dst.src[0] = &tq; dst.src[1] = &tk; dst.src[2] = &tv;
    dst.src[3] = &tm; dst.src[5] = &tr;
    float scale = 1.0f / 16;
    std::memcpy(dst.op_params, &scale, sizeof scale);
    run(dst, false, false, 0); // unbracketed prefill
    assert(lorica_attn_begin());
    run(dst, false, true, 1);
    const float means[] = {2, 5.0f / 3, 7.0f / 4};
    for (int t = 0; t < 3; ++t)
        for (int h = 0; h < 16; ++h)
            for (int i = 0; i < 256; ++i) {
                int index = (16*t + h)*256 + i;
                assert(packed[index] == q[(3*h + t)*256 + i]);
                assert(out[index] == means[t] + (h/8)*5);
            }
    mask[2] = hidden; mask[3] = 0;
    run(dst, false, false, 0); // right length, wrong prefix
    mask[2] = 0;
    run(dst, false, false, 0); // one extra visible row
    assert(lorica_attn_end() && windows.attn == 1 && windows.queries == 3);
}

static void test_indexed_slices(unsigned tokens, unsigned prefix)
{
    // Match the pinned QSA shapes. Each token sees completed pools
    // followed by its own reversed tail. The ninth query starts a new
    // slice with seven fully masked padding rows.
    const unsigned group = tokens == 9 ? 8 : 1, slices = (tokens + group-1)/group;
    const unsigned padded = group * slices, cols = 512 * group;
    constexpr ggml_fp16_t hidden = 0xfc00;
    std::vector<ggml_fp16_t> k(256*512), v(k.size()), mask(cols*padded, hidden);
    std::vector<int32_t> rows(cols*slices, -1);
    std::vector<float> q(4096*padded), out(q.size(), -123);
    for (unsigned i = 0; i < q.size(); ++i)
        q[i] = i;
    for (unsigned i = 0; i < v.size(); ++i)
        v[i] = ggml_fp32_to_fp16(i/512 + ((i/256)%2)*256);
    for (unsigned t = 0; t < tokens; ++t) {
        for (unsigned i = 0; i < prefix + t + 2; ++i) {
            unsigned col = i < prefix ? i : 256 + 16*(t%group) + i-prefix;
            mask[t*cols + col] = 0;
            rows[(t/group)*cols + col] = i < prefix ? i : prefix+t+1-(i-prefix);
        }
    }
    auto tq = tensor(GGML_TYPE_F32, q.data(), 256, group, 16, slices);
    tq.nb[1] = 16384; tq.nb[2] = 1024;
    auto tk = tensor(GGML_TYPE_F16, k.data(), 256, 256, 2);
    auto tv = tensor(GGML_TYPE_F16, v.data(), 256, 256, 2);
    tk.nb[1] = tv.nb[1] = 1024;
    tk.nb[2] = tv.nb[2] = 512;
    auto tm = tensor(GGML_TYPE_F16, mask.data(), cols, group, 1, slices);
    auto tr = tensor(GGML_TYPE_I32, rows.data(), cols, slices);
    auto dst = tensor(GGML_TYPE_F32, out.data(), 256, 16, group, slices);
    dst.src[0] = &tq; dst.src[1] = &tk; dst.src[2] = &tv;
    dst.src[3] = &tm; dst.src[5] = &tr;
    float scale = 1.0f / 16;
    std::memcpy(dst.op_params, &scale, sizeof scale);
    assert(lorica_attn_begin());
    const unsigned total = tokens*(prefix+2) + tokens*(tokens-1)/2;
    const auto before = windows;
    if (total > 1024) {
        run(dst, false, false, 0);
    } else {
        run(dst, false, true, 1);
        assert(windows.queries - before.queries == tokens && windows.attn == before.attn + 1);
        assert(std::equal(q.begin(), q.begin() + tokens*4096, packed));
        unsigned cursor = 0;
        for (unsigned t = 0; t < tokens; ++t) {
            for (unsigned i = 0; i < prefix+t+2; ++i) {
                unsigned index = i < prefix ? i : prefix+t+1-(i-prefix);
                assert(ggml_fp16_to_fp32(cache[cursor++][512]) == index);
            }
            for (unsigned j = 0; j < 4096; ++j)
                assert(std::abs(out[t*4096+j] - (float(prefix+t+1)/2 + (j/2048)*256)) < 1e-4f);
        }
        assert(cursor == total);
        for (unsigned i = tokens*4096; i < out.size(); ++i)
            assert(out[i] == 0);
    }
    rows[256] = 255; // correct length, but a row disappears at the next query
    run(dst, false, false, 0);
    rows[256] = 0;   // duplicated row
    run(dst, false, false, 0);
    rows[256] = prefix+1;
    if (padded > tokens) {
        mask[tokens*cols] = 0;
        run(dst, false, false, 0); // padding is not actually masked
    }
    assert(lorica_attn_end());
}
#endif

int main()
{
    corrupt = true;
    assert(!lorica_attn_init());
    corrupt = false;
    assert(lorica_attn_init());
    test_gdn();
    test_attn();
    test_residency();
#ifdef LORICA_Q4_BATCH_ATTN
    test_replay(0, 6);       // correction immediately after the first window
    test_replay(1, 6.5f);    // second window keeps only its anchor
    test_replay(3, 12.625f); // second window keeps all rows
    test_causal_prefix();
    test_indexed_slices(2, 4);
    test_indexed_slices(8, 4);
    test_indexed_slices(9, 4);
    test_indexed_slices(9, 107); // 1017 packed rows
    test_indexed_slices(9, 108); // 1026 packed rows
#endif
    lorica_attn_stats();
}
