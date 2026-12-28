/* Small class-based language model. Estimate P(next token | three preceding
 * token classes), using the target vocabulary so no retokenization is needed.
 * Counts, including abstentions, are independent of the lookup drafter. */
#ifndef QWEN4_SPEC_LEARN_H
#define QWEN4_SPEC_LEARN_H

#include <stdint.h>
#include <stddef.h>

enum { LEARN_ROWS = 1024 };
struct learned_transition {
    uint32_t context;
    int32_t token;
    uint16_t count;
    uint8_t shape;
};

struct learned_model {
    struct learned_transition rows[LEARN_ROWS];
    uint32_t context;
    int used, tokens;
};

/* Preserve punctuation identity and group unseen words, numbers, and
 * subwords. Reserve zero for the unfilled start of a training document. */
static uint8_t token_shape(const char *text, int bytes)
{
    int first = 0;
    while (first < bytes && text[first] == ' ')
        ++first;
    if (first == bytes)
        return 128;
    unsigned char c = text[first];
    if (c >= 'A' && c <= 'Z') return first ? 129 : 130;
    if (c >= 'a' && c <= 'z') return first ? 131 : 132;
    if (c >= '0' && c <= '9') return 133;
    return c && c < 128 && bytes - first == 1 ? c : 134;
}

static uint32_t learned_advance(uint32_t context, uint8_t shape)
{
    return ((context << 8) | shape) & 0xffffffu;
}

static int learned_observe(struct learned_model *model, int32_t token, uint8_t shape)
{
    if (model->context >> 16) {
        int i = 0;
        while (i < model->used && (model->rows[i].context != model->context ||
                                   model->rows[i].token != token))
            ++i;
        if (i == LEARN_ROWS)
            return 0;
        if (i == model->used)
            model->rows[model->used++] = (struct learned_transition){model->context, token, 0, shape};
        ++model->rows[i].count;
    }
    model->context = learned_advance(model->context, shape);
    ++model->tokens;
    return 1;
}

static int learned_predict(const struct learned_model *model, int32_t *out, int limit)
{
    /* Do not train on these guesses. Only the caller's verified tokens
     * enter the history. One pseudo-observation represents unseen labels. */
    uint32_t context = model->context;
    int n = 0;
    while (n < limit) {
        const struct learned_transition *best = NULL;
        int total = 1;
        for (int i = 0; i < model->used; ++i) {
            const struct learned_transition *row = &model->rows[i];
            if (row->context == context) {
                total += row->count;
                if (!best || row->count > best->count)
                    best = row;
            }
        }
        if (!best || 5 * best->count < 4 * total)
            break;
        out[n++] = best->token;
        context = learned_advance(context, best->shape);
    }
    return n;
}

#endif
