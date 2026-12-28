#include "transformer.h"
#include "qwen_tokenizer.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>

/* Stories uses Llama's SentencePiece BPE vocabulary. Spaces are U+2581
 * in a normal piece. The 256 byte pieces occupy IDs 3..258. */
static const char space[] = "\xe2\x96\x81";
enum { NORMAL = 1, BYTE = 6, NONE = LT_VOCAB };

static int is_byte(const lt_model *model, uint32_t id)
{
    static const char hex[] = "0123456789ABCDEF";
    if (id < 3 || id >= 259)
        return 0;
    unsigned b = id - 3;
    const char name[] = {'<', '0', 'x', hex[b >> 4], hex[b & 15], '>'};
    const lt_piece *p = &model->pieces[id];
    return p->type == BYTE && p->len == sizeof(name) && !memcmp(p->data, name, sizeof(name));
}

static uint32_t lookup(const lt_model *m, const char *s, size_t len,
                       const char *tail, size_t extra)
{
    for (uint32_t i = 0; i < LT_VOCAB; ++i) {
        const lt_piece *p = &m->pieces[i];
        if (p->len == len + extra && p->type == NORMAL && !memcmp(p->data, s, len) &&
            (!extra || !memcmp(p->data + len, tail, extra)))
            return i;
    }
    return NONE;
}

struct symbol {
    uint32_t id, pair;
};

static uint32_t merged(const lt_model *m, const struct symbol *s)
{
    const lt_piece *a = &m->pieces[s[0].id], *b = &m->pieces[s[1].id];
    if (a->type != NORMAL || b->type != NORMAL)
        return NONE;
    return lookup(m, a->data, a->len, b->data, b->len);
}

int lt_encode(const lt_model *m, const char *prompt, uint32_t tokens[LT_CONTEXT], size_t *count)
{
    if (!m || !m->context || m->context > LT_CONTEXT || !prompt || !tokens || !count)
        return EINVAL;
    *count = 0;
    if (m->arch == LT_QWEN2)
        return lt_qwen_encode(m, prompt, tokens, count, QWEN_RAW);
    tokens[0] = m->bos;
    if (!*prompt) {
        *count = 1;
        return 0;
    }

    /* Many characters may collapse into a single piece. Apply the actual
     * context limit after merging, but bound scratch storage beforehand. */
    size_t bytes = strlen(prompt), longest = 1;
    for (size_t i = 0; i < LT_VOCAB; ++i)
        if (m->pieces[i].len > longest)
            longest = m->pieces[i].len;
    if (bytes > (m->context - 1) * longest)
        return E2BIG;
    struct symbol *s = calloc(bytes + 1, sizeof(*s));
    if (!s)
        return ENOMEM;
    size_t n = 1;
    s[0].id = lookup(m, space, 3, NULL, 0);
    if (s[0].id == NONE) {
        free(s);
        return EINVAL;
    }
    for (const char *p = prompt; *p;) {
        size_t len = 1;
        while ((unsigned char)*p >= 0xc0 && len < 4 && ((unsigned char)p[len] & 0xc0) == 0x80)
            ++len;
        uint32_t id = *p == ' ' ? s[0].id : lookup(m, p, len, NULL, 0);
        if (id == NONE) {
            id = 3 + (unsigned char)*p;
            if (!is_byte(m, id)) {
                free(s);
                return EINVAL;
            }
            len = 1;
        }
        s[n++].id = id;
        p += len;
    }

    /* Merge the highest scoring pair, preferring the leftmost on ties.
     * Only pairs touching the new symbol need a fresh vocabulary lookup. */
    for (size_t i = 0; i + 1 < n; ++i)
        s[i].pair = merged(m, s + i);
    for (;;) {
        size_t best = n;
        for (size_t i = 0; i + 1 < n; ++i) {
            uint32_t id = s[i].pair;
            if (id != NONE && (best == n || m->pieces[id].score > m->pieces[s[best].pair].score))
                best = i;
        }
        if (best == n)
            break;
        s[best].id = s[best].pair;
        memmove(s + best + 1, s + best + 2, (n - best - 2) * sizeof(*s));
        --n;
        if (best)
            s[best-1].pair = merged(m, s + best - 1);
        if (best + 1 < n)
            s[best].pair = merged(m, s + best);
    }
    if (n < m->context) {
        for (size_t i = 0; i < n; ++i)
            tokens[i+1] = s[i].id;
        *count = n + 1;
    }
    free(s);
    return *count ? 0 : E2BIG;
}

static int chat_turn(const lt_model *m, const char *prompt, uint32_t tokens[LT_CONTEXT],
                     size_t *count, enum lt_qwen_prompt mode)
{
    if (!m || !prompt || !tokens || !count || !m->context || m->context > LT_CONTEXT)
        return EINVAL;
    *count = 0;
    if (m->arch != LT_QWEN2)
        return ENOTSUP;
    return lt_qwen_encode(m, prompt, tokens, count, mode);
}

int lt_encode_chat(const lt_model *m, const char *prompt, uint32_t tokens[LT_CONTEXT],
                   size_t *count)
{
    return chat_turn(m, prompt, tokens, count, QWEN_CHAT);
}

int lt_encode_followup(const lt_model *m, const char *prompt, uint32_t tokens[LT_CONTEXT],
                       size_t *count)
{
    return chat_turn(m, prompt, tokens, count, QWEN_FOLLOWUP);
}

int lt_decode(const lt_model *m, uint32_t token, int first,
              char *out, size_t capacity, size_t *written)
{
    if (!m || token >= (m->arch == LT_QWEN2 ? m->vocab : LT_VOCAB) ||
        token >= LT_MAX_VOCAB || !out || !written)
        return EINVAL;
    *written = 0;
    if (token == m->bos || token == m->eos)
        return 0;
    const lt_piece *p = &m->pieces[token];
    if (m->arch == LT_QWEN2)
        return lt_qwen_decode(p, out, capacity, written);
    if (p->type == BYTE) {
        if (!is_byte(m, token))
            return EINVAL;
        if (!capacity)
            return ENOSPC;
        out[0] = (char)(token - 3);
        *written = 1;
        return 0;
    }
    size_t n = 0;
    for (size_t i = 0; i < p->len;) {
        int marker = p->len - i >= 3 && !memcmp(p->data + i, space, 3);
        if (!(first && !i && marker)) {
            if (n >= capacity)
                return ENOSPC;
            out[n++] = marker ? ' ' : p->data[i];
        }
        i += marker ? 3 : 1;
    }
    *written = n;
    return 0;
}
