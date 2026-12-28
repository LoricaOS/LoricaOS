/* Qwen2 byte-level BPE. Accept NFC UTF-8, keep control tokens separate from
 * ordinary user input, and never merge across pre-token boundaries. */
#include "qwen_tokenizer.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>

enum { OTHER, LETTER, NUMBER, SPACE };
enum { IM_START = 151644, IM_END = 151645, MAX_BYTES = 128, TABLE = 1 << 19 };

/* Read one UTF-8 scalar without depending on the process locale. */
static unsigned scalar(const unsigned char *s, size_t n, uint32_t *out)
{
    if (!n)
        return 0;
    if (*s < 128) {
        *out = *s;
        return 1;
    }
    unsigned size = *s < 0xe0 ? 2 : *s < 0xf0 ? 3 : 4;
    if (*s < 0xc2 || *s > 0xf4 || size > n)
        return 0;
    uint32_t x = *s & (127u >> size);
    for (unsigned i = 1; i < size; i++) {
        if ((s[i] & 0xc0) != 0x80)
            return 0;
        x = (x << 6) | (s[i] & 63);
    }
    if ((size == 3 && x < 0x800) || (size == 4 && x < 0x10000) ||
        (x >= 0xd800 && x < 0xe000) || x >= 0x110000)
        return 0;
    *out = x;
    return size;
}

static unsigned category(uint32_t x)
{
    /* Each entry starts a run, with the category in the bottom two bits. */
    static const uint32_t starts[] = {
#include "qwen_categories.h"
    };
    size_t lo = 0, hi = sizeof(starts)/sizeof(*starts);
    while (lo + 1 < hi) {
        size_t mid = (lo + hi) / 2;
        if ((starts[mid] >> 2) <= x)
            lo = mid;
        else
            hi = mid;
    }
    return starts[lo] & 3;
}

/* GPT-2 gives printable bytes their own code points. The remaining
 * 68 bytes use U+0100..U+0143, in byte order, at IDs 188..255. */
static uint32_t byte_id(unsigned b)
{
    if (b <= 32) return b + 188;
    if (b <= 126) return b - 33;
    if (b <= 160) return b + 94;
    if (b <= 172) return b - 67;
    if (b == 173) return 255;
    return b - 68;
}

int lt_qwen_decode(const lt_piece *p, char *out, size_t cap, size_t *written)
{
    if (p->type != 1 || !p->data || !p->len)
        return EINVAL;
    const unsigned char *s = (const unsigned char *)p->data;
    size_t size = 0;
    for (size_t i = 0; i < p->len;) {
        uint32_t x;
        unsigned width = scalar(s + i, p->len - i, &x);
        if (!width)
            return EILSEQ;
        i += width;
        if (x >= 256 && x < 324) {
            x -= 256;
            x = x < 33 ? x : x < 67 ? x + 94 : 173;
        } else if (x > 255 || byte_id(x) >= 188) {
            return EILSEQ;
        }
        if (size >= cap)
            return ENOSPC;
        out[size++] = (char)x;
    }
    *written = size;
    return 0;
}

struct character {
    unsigned char kind, width;
};

static int newline(unsigned char c)
{
    return c == '\r' || c == '\n';
}

/* Match Qwen2's contractions, prefixed words, single numbers, punctuation
 * with trailing newlines and whitespace runs in that order. kind is valid
 * at scalar boundaries only. The array ends with a sentinel. */
static size_t boundary(const unsigned char *s, const struct character *c, size_t n)
{
    if (*s == '\'') {
        static const char *const suffix[] = {"s","t","re","ve","m","ll","d"};
        for (size_t k = 0; k < sizeof(suffix)/sizeof(*suffix); k++) {
            size_t j = 0;
            while (suffix[k][j] && j + 1 < n && (s[j+1] | 32) == suffix[k][j])
                j++;
            if (!suffix[k][j])
                return j + 1;
        }
    }
    if (c->kind == NUMBER)
        return c->width;
    size_t i = c->kind == LETTER ? 0 : c->width;
    if (!newline(*s) && c[i].kind == LETTER) {
        while (i < n && c[i].kind == LETTER)
            i += c[i].width;
        return i;
    }
    i = *s == ' ';
    if (i < n && c[i].kind == OTHER) {
        while (i < n && c[i].kind == OTHER)
            i += c[i].width;
        while (i < n && newline(s[i]))
            i++;
        return i;
    }
    size_t line = 0, prev = 0;
    for (i = 0; i < n && c[i].kind == SPACE; i += c[i].width) {
        prev = i;
        if (newline(s[i]))
            line = i + 1;
    }
    return line ? line : i < n && prev ? prev : i;
}

static unsigned hash(unsigned h, const char *s, size_t n)
{
    for (size_t i = 0; i < n; i++)
        h = (h ^ (unsigned char)s[i]) * 16777619u;
    return h;
}

/* GGUF stores merge rules as "left right". Qwen orders its ordinary
 * vocabulary as the 256 bytes followed by exactly one piece per rule. */
static int index_merges(const lt_model *m, uint32_t *table)
{
    if (m->vocab != LT_MAX_VOCAB || m->n_merges != 151387 || m->eos != IM_END)
        return EINVAL;
    for (unsigned i = 0; i < 256; i++) {
        char byte;
        size_t size;
        if (lt_qwen_decode(&m->pieces[byte_id(i)], &byte, 1, &size) ||
            size != 1 || (unsigned char)byte != i)
            return EINVAL;
    }
    for (uint32_t i = 0; i < m->n_merges; i++) {
        const lt_merge *r = &m->merges[i];
        const lt_piece *p = &m->pieces[i+256];
        if (!r->data || !p->data || r->len < 3 || r->len > 2*MAX_BYTES+1 ||
            p->type != 1 || p->len != r->len - 1)
            return EINVAL;
        const char *sep = memchr(r->data, ' ', r->len);
        if (!sep || sep == r->data || sep == r->data + r->len - 1)
            return EINVAL;
        size_t len = sep - r->data;
        if (memcmp(p->data, r->data, len) || memcmp(p->data+len, sep+1, p->len-len))
            return EINVAL;
        unsigned slot = hash(2166136261u, r->data, r->len) % TABLE;
        while (table[slot])
            slot = (slot+1) % TABLE;
        table[slot] = i + 256;
    }
    return 0;
}

static uint32_t pair(const lt_model *m, const uint32_t *table, uint32_t x, uint32_t y)
{
    const lt_piece *a = &m->pieces[x], *b = &m->pieces[y];
    unsigned h = hash(2166136261u, a->data, a->len);
    h = hash(hash(h, " ", 1), b->data, b->len);
    for (unsigned i = h % TABLE; table[i]; i = (i+1) % TABLE) {
        const lt_merge *r = &m->merges[table[i]-256];
        if (r->len == a->len + 1 + b->len && r->data[a->len] == ' ' &&
            !memcmp(r->data, a->data, a->len) &&
            !memcmp(r->data+a->len+1, b->data, b->len))
            return table[i];
    }
    return UINT32_MAX;
}

static size_t merge(const lt_model *m, const uint32_t *table,
                    const unsigned char *s, size_t n, uint32_t *ids)
{
    for (size_t i = 0; i < n; i++)
        ids[i] = byte_id(s[i]);
    for (;;) {
        uint32_t best = UINT32_MAX, left = 0, right = 0;
        for (size_t i = 1; i < n; i++) {
            uint32_t rank = pair(m, table, ids[i-1], ids[i]);
            if (rank < best) {
                best = rank;
                left = ids[i-1];
                right = ids[i];
            }
        }
        if (best == UINT32_MAX)
            return n;
        /* The new symbol can only occur in later rules. Merge all
         * non-overlapping occurrences of this rule from the left. */
        size_t count = 0;
        for (size_t i = 0; i < n; i++) {
            if (i+1 < n && ids[i] == left && ids[i+1] == right) {
                ids[count++] = best;
                i++;
            } else {
                ids[count++] = ids[i];
            }
        }
        n = count;
    }
}

int lt_qwen_encode(const lt_model *m, const char *prompt, uint32_t *tokens,
                   size_t *count, enum lt_qwen_prompt mode)
{
    /* The default ChatML template. Special delimiters are
     * added here only, never inferred from literal text in the prompt. */
    int chat = mode != QWEN_RAW;
    static const char system[] =
        "system\nYou are Qwen, created by Alibaba Cloud. You are a helpful assistant.";
    static const char role[] = "user\n";
    static const char reply[] = "assistant\n";
    size_t size = strlen(prompt);
    if (!chat && !size)
        return EINVAL;
    if (size > m->context * MAX_BYTES)
        return E2BIG;
    uint32_t *table = calloc(TABLE, sizeof(uint32_t));
    size_t cap = size + sizeof(system) + sizeof(role);
    struct character *c = calloc(cap + 1, sizeof(*c));
    uint32_t *ids = malloc(cap * sizeof(*ids));
    char *text = malloc(cap);
    int err = ENOMEM;
    if (!table || !c || !ids || !text)
        goto done;
    err = index_merges(m, table);
    if (err)
        goto done;
    size_t at = 0;
    if (chat)
        memcpy(text, role, sizeof(role)-1);
    memcpy(text + (chat ? sizeof(role)-1 : 0), prompt, size+1);
    const char *parts[] = {system, "\n", text, "\n", reply};
    const unsigned tags[] = {IM_START, IM_END, IM_START, IM_END, IM_START};
    /* A follow-up starts at the newline after the previous IM_END.
     * Preserve user\n and the prompt as one BPE segment in every turn. */
    unsigned first = mode == QWEN_CHAT ? 0 : mode == QWEN_FOLLOWUP ? 1 : 2;
    for (unsigned k = first; k < (chat ? 5u : 3u); k++) {
        if (chat && !(mode == QWEN_FOLLOWUP && k == first)) {
            if (at == m->context) {
                err = E2BIG;
                goto done;
            }
            tokens[at++] = tags[k];
        }
        const unsigned char *s = (const unsigned char *)parts[k];
        size_t n = strlen(parts[k]);
        for (size_t i = 0; i < n;) {
            uint32_t x;
            unsigned width = scalar(s+i, n-i, &x);
            if (!width) {
                err = EILSEQ;
                goto done;
            }
            c[i] = (struct character){category(x), width};
            i += width;
        }
        c[n].kind = OTHER;
        for (size_t i = 0; i < n;) {
            size_t span = boundary(s+i, c+i, n-i);
            if (!span) {
                err = EINVAL;
                goto done;
            }
            size_t used = merge(m, table, s+i, span, ids);
            if (used > m->context - at) {
                err = E2BIG;
                goto done;
            }
            memcpy(tokens+at, ids, used*sizeof(*ids));
            at += used;
            i += span;
        }
    }
    *count = at;
done:
    free(text);
    free(ids);
    free(c);
    free(table);
    return err;
}
