/* Little-endian Llama and Qwen2 GGUF v3. Borrow weights in place. */
#include "shape.h"
#include <errno.h>
#include <string.h>

enum { U32 = 4, I32 = 5, F32 = 6, BOOL = 7, STRING = 8, ARRAY = 9 };
enum { GGML_F32 = 0 };

typedef struct {
    const uint8_t *data;
    size_t pos, size;
} reader;

static int read_value(reader *r, void *dest, size_t bytes)
{
    if (bytes > r->size - r->pos)
        return 0;
    memcpy(dest, r->data + r->pos, bytes);
    r->pos += bytes;
    return 1;
}

#define READ(r, v) read_value((r), &(v), sizeof(v))

/* Names and token text have lengths, no terminator. One vocabulary entry
 * is genuinely empty. Never infer its length from adjacent token bytes. */
static int text(reader *r, const char **ptr, uint32_t *len)
{
    uint64_t n;
    if (!READ(r, n) || n > UINT32_MAX || n > r->size - r->pos)
        return 0;
    *ptr = (const char *)r->data + r->pos;
    *len = (uint32_t)n;
    r->pos += n;
    return 1;
}

static int name(reader *r, char *buf, size_t size)
{
    const char *s;
    uint32_t n;
    if (!text(r, &s, &n) || n >= size || memchr(s, 0, n))
        return 0;
    memcpy(buf, s, n);
    buf[n] = 0;
    return 1;
}

static int vocabulary(reader *r, lt_model *m, uint32_t expected)
{
    uint32_t item;
    uint64_t count;
    if (!READ(r, item) || item != expected || !READ(r, count) ||
        (count != LT_VOCAB && count != LT_MAX_VOCAB) || (m->vocab && count != m->vocab))
        return 0;
    m->vocab = (uint32_t)count;
    for (size_t i = 0; i < count; i++) {
        lt_piece *p = &m->pieces[i];
        if (item == STRING) {
            if (!text(r, &p->data, &p->len))
                return 0;
        } else if (item == F32) {
            if (!READ(r, p->score) || !isfinite(p->score))
                return 0;
        } else if (!READ(r, p->type) || p->type < 1 || p->type > 6) {
            return 0;
        }
    }
    return 1;
}

static int merges(reader *r, lt_model *m)
{
    uint32_t item;
    uint64_t count;
    if (!READ(r, item) || item != STRING || !READ(r, count) || !count || count > LT_MAX_MERGES)
        return 0;
    m->n_merges = (uint32_t)count;
    for (size_t i = 0; i < count; i++) {
        lt_merge *pair = &m->merges[i];
        if (!text(r, &pair->data, &pair->len) || pair->len < 3 ||
            !memchr(pair->data + 1, ' ', pair->len - 2))
            return 0;
    }
    return 1;
}

/* Metadata added by converters includes labels and arrays of tags. Ignore
 * annotations, but reject unknown architectural settings (e.g. scaled RoPE). */
static int annotation(reader *r, uint32_t type)
{
    const char *str;
    uint32_t n;
    if (type == STRING)
        return text(r, &str, &n);
    if (type == ARRAY) {
        uint64_t count;
        if (!READ(r, n) || n != STRING || !READ(r, count))
            return 0;
        for (uint64_t i = 0; i < count; i++)
            if (!text(r, &str, &n))
                return 0;
        return 1;
    }
    return type == U32 && READ(r, n);
}

/* Required and optional keys may arrive in any order. GGUF stores the type
 * of a tensor separately from the model's aggregate quantization label. */
static int metadata(reader *r, lt_model *m, uint64_t count)
{
    enum { LLAMA = 1, QWEN = 2, BOTH = 3 };
    uint32_t vocab = 0, alignment = 32, quant_version = 2;
    unsigned prefix = 0;
    int has_kv = 0, has_head = 0, has_vocab = 0;
    uint8_t add_bos = 0;
    char arch[16], tokenizer[16], pre[16] = "default";
    m->rope_base = 10000;
    const struct {
        const char *key;
        uint32_t type;
        void *dest;
        uint32_t item, required;
    } fields[] = {
        {"tokenizer.ggml.bos_token_id", U32, &m->bos, 0, BOTH},
        {"tokenizer.ggml.eos_token_id", U32, &m->eos, 0, BOTH},
        {"tokenizer.ggml.tokens", ARRAY, NULL, STRING, BOTH},
        {"tokenizer.ggml.scores", ARRAY, NULL, F32, LLAMA},
        {"tokenizer.ggml.token_type", ARRAY, NULL, I32, BOTH},
        {"tokenizer.ggml.merges", ARRAY, m->merges, STRING, QWEN},
        {"tokenizer.ggml.add_bos_token", BOOL, &add_bos, 0, 0},
        {"tokenizer.ggml.model", STRING, tokenizer, 0, BOTH},
        {"tokenizer.ggml.pre", STRING, pre, 0, QWEN},
        {"general.architecture", STRING, arch, 0, BOTH},
        {"general.alignment", U32, &alignment, 0, 0},
        {"general.quantization_version", U32, &quant_version, 0, 0},
        {".context_length", U32, &m->context, 0, BOTH},
        {".embedding_length", U32, &m->dim, 0, BOTH},
        {".feed_forward_length", U32, &m->ff, 0, BOTH},
        {".attention.head_count", U32, &m->heads, 0, BOTH},
        {".attention.head_count_kv", U32, &m->kv_heads, 0, QWEN},
        {".block_count", U32, &m->n_layers, 0, BOTH},
        {".rope.dimension_count", U32, &m->head_dim, 0, LLAMA},
        {".rope.freq_base", F32, &m->rope_base, 0, QWEN},
        {".attention.layer_norm_rms_epsilon", F32, &m->eps, 0, BOTH},
        {".vocab_size", U32, &vocab, 0, 0},
    };
    enum { N = sizeof(fields) / sizeof(fields[0]) };
    uint8_t seen[N] = {0};
    for (uint64_t k = 0; k < count; k++) {
        char key[96];
        uint32_t type;
        if (!name(r, key, sizeof(key)) || !READ(r, type) || key[0] == '.')
            return 0;
        /* All architecture-specific keys must have the same prefix, even
         * when general.architecture appears at the end of the metadata. */
        const char *field = key;
        if (!strncmp(key, "llama.", 6) || !strncmp(key, "qwen2.", 6)) {
            prefix |= key[0] == 'l' ? LLAMA : QWEN;
            field += 5;
        }
        unsigned j = 0;
        while (j < N && strcmp(field, fields[j].key))
            j++;
        if (j == N) {
            if (field != key || !annotation(r, type))
                return 0;
            continue;
        }
        if (seen[j] || fields[j].type != type)
            return 0;
        seen[j] = 1;
        void *dest = fields[j].dest;
        if (dest == &m->kv_heads)
            has_kv = 1;
        if (dest == &m->head_dim)
            has_head = 1;
        if (dest == &vocab)
            has_vocab = 1;
        if (type == ARRAY) {
            if (!(dest == m->merges ? merges(r, m) : vocabulary(r, m, fields[j].item)))
                return 0;
        } else if (type == STRING) {
            if (!name(r, dest, sizeof(arch)))
                return 0;
        } else if (!read_value(r, dest, type == BOOL ? 1 : 4)) {
            return 0;
        }
    }
    if (prefix != LLAMA && prefix != QWEN)
        return 0;
    for (unsigned j = 0; j < N; j++)
        if ((fields[j].required & prefix) && !seen[j])
            return 0;
    if (prefix == QWEN) {
        int small = m->dim == 896 && m->ff == 4864 && m->heads == 14 && m->n_layers == 24;
        int large = m->dim == 1536 && m->ff == 8960 && m->heads == 12 && m->n_layers == 28;
        if ((!small && !large) || strcmp(arch, "qwen2") || strcmp(tokenizer, "gpt2") ||
            strcmp(pre, "qwen2") || add_bos || m->vocab != LT_MAX_VOCAB ||
            m->kv_heads != 2 || m->rope_base != 1e6f)
            return 0;
        m->arch = LT_QWEN2;
        if (!has_head)
            m->head_dim = m->dim / m->heads;
        if (m->context > LT_CONTEXT)
            m->context = LT_CONTEXT;
    } else {
        if (strcmp(arch, "llama") || strcmp(tokenizer, "llama") || strcmp(pre, "default") ||
            m->n_merges || m->rope_base != 10000)
            return 0;
        if (!has_kv)
            m->kv_heads = m->heads;
    }
    return lt_valid_shape(m) && (!has_vocab || vocab == m->vocab) &&
           alignment == 32 && quant_version == 2 &&
           m->bos < m->vocab && m->eos < m->vocab && m->bos != m->eos &&
           m->pieces[m->bos].type == 3 && m->pieces[m->eos].type == 3;
}

enum { EMBED, NORM, OUTPUT, BASE, Q = BASE, K, V, O, GATE, UP, DOWN, ATTN_NORM, FFN_NORM,
       Q_BIAS, K_BIAS, V_BIAS, MAX_TENSORS = BASE + LT_MAX_LAYERS * (V_BIAS + 1 - BASE) };

static int tensors(reader *r, lt_model *m, uint64_t count)
{
    unsigned per_layer = (m->arch == LT_QWEN2 ? V_BIAS : FFN_NORM) + 1 - BASE;
    uint32_t kv = m->kv_heads * m->head_dim;
    const struct {
        const char *key;
        uint32_t width, rows;
    } spec[] = {
        [EMBED] = {"token_embd.weight", m->dim, m->vocab},
        [NORM] = {"output_norm.weight", m->dim, 1},
        [OUTPUT] = {"output.weight", m->dim, m->vocab},
        [Q] = {"attn_q.weight", m->dim, m->dim},
        [K] = {"attn_k.weight", m->dim, kv},
        [V] = {"attn_v.weight", m->dim, kv},
        [O] = {"attn_output.weight", m->dim, m->dim},
        [GATE] = {"ffn_gate.weight", m->dim, m->ff},
        [UP] = {"ffn_up.weight", m->dim, m->ff},
        [DOWN] = {"ffn_down.weight", m->ff, m->dim},
        [ATTN_NORM] = {"attn_norm.weight", m->dim, 1},
        [FFN_NORM] = {"ffn_norm.weight", m->dim, 1},
        [Q_BIAS] = {"attn_q.bias", m->dim, 1},
        [K_BIAS] = {"attn_k.bias", kv, 1},
        [V_BIAS] = {"attn_v.bias", kv, 1},
    };
    if (count != BASE + m->n_layers * per_layer)
        return 0;
    struct { size_t start, end; } span[MAX_TENSORS] = {0};
    lt_matrix w[MAX_TENSORS];
    for (size_t i = 0; i < count; i++) {
        char key[64];
        if (!name(r, key, sizeof(key)))
            return 0;
        const char *suffix = key;
        int block = !strncmp(key, "blk.", 4);
        unsigned layer = 0;
        if (block) {
            suffix += 4;
            if (*suffix < '0' || *suffix > '9' || (*suffix == '0' && suffix[1] != '.'))
                return 0;
            do {
                layer = layer * 10 + (*suffix++ - '0');
                if (layer >= m->n_layers)
                    return 0;
            } while (*suffix >= '0' && *suffix <= '9');
            if (*suffix++ != '.')
                return 0;
        }
        unsigned j = block ? BASE : 0;
        unsigned stop = block ? BASE + per_layer : BASE;
        while (j < stop && strcmp(suffix, spec[j].key))
            j++;
        if (j == stop)
            return 0;
        unsigned slot = j + layer * per_layer;
        uint32_t rank, type;
        uint64_t width, rows = 1, offset;
        if (span[slot].end || !READ(r, rank) || rank != (spec[j].rows == 1 ? 1u : 2u) ||
            !READ(r, width) || width != spec[j].width || (rank == 2 && !READ(r, rows)) ||
            rows != spec[j].rows || !READ(r, type) || !READ(r, offset) || offset % 32)
            return 0;
        size_t stride;
        if (rank == 1) {
            if (type != GGML_F32)
                return 0;
            stride = width * sizeof(float);
        } else {
            stride = lc_row_bytes(type, width);
            if (!stride)
                return 0;
        }
        size_t bytes = rows * stride;
        if (offset > r->size || bytes > r->size - offset)
            return 0;
        for (size_t k = 0; k < count; k++)
            if (offset < span[k].end && span[k].start < offset + bytes)
                return 0;
        span[slot].start = offset;
        span[slot].end = offset + bytes;
        w[slot].type = type;
    }
    size_t pad = (32 - r->pos % 32) % 32;
    if (pad > r->size - r->pos)
        return 0;
    r->pos += pad;
    for (size_t i = 0; i < count; i++) {
        if (!span[i].end || span[i].end > r->size - r->pos)
            return 0;
        w[i].data = r->data + r->pos + span[i].start;
    }
    m->embedding = w[EMBED];
    m->output_norm = (const float *)w[NORM].data;
    m->output = w[OUTPUT];
    for (size_t i = 0; i < m->n_layers; i++) {
        const lt_matrix *p = w + i * per_layer;
        m->layers[i] = (lt_layer){
            .q = p[Q], .k = p[K], .v = p[V], .o = p[O],
            .gate = p[GATE], .up = p[UP], .down = p[DOWN],
            .attn_norm = (const float *)p[ATTN_NORM].data,
            .ffn_norm = (const float *)p[FFN_NORM].data,
        };
        if (m->arch == LT_QWEN2) {
            m->layers[i].q_bias = (const float *)p[Q_BIAS].data;
            m->layers[i].k_bias = (const float *)p[K_BIAS].data;
            m->layers[i].v_bias = (const float *)p[V_BIAS].data;
        }
    }
    return 1;
}

int lt_parse(lt_model *model, const void *data, size_t length)
{
    if (!model || !data || (uintptr_t)data % _Alignof(float))
        return EINVAL;
    memset(model, 0, sizeof(*model));
    reader r = {data, 0, length};
    uint32_t version;
    uint64_t weights, keys;
    char magic[4];
    if (!READ(&r, magic) || memcmp(magic, "GGUF", 4) || !READ(&r, version) ||
        version != 3 || !READ(&r, weights) || !READ(&r, keys) ||
        !metadata(&r, model, keys) || !tensors(&r, model, weights)) {
        memset(model, 0, sizeof(*model));
        return EINVAL;
    }
    return 0;
}
