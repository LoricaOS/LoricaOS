/* Causal copy head for the neural drafter. The softmax in spec-neural.h
 * is good at frequent delimiters, but it cannot emit an unfamiliar name.
 * Score earlier occurrences in this request and predict the probability
 * of each consecutive span matching. No vocabulary or token IDs in weights. */
#ifndef QWEN4_SPEC_POINTER_H
#define QWEN4_SPEC_POINTER_H

#include "spec.h"
#include "spec-neural.h"

enum { COPY_INPUT = 20, COPY_HIDDEN = 16, COPY_SPAN = 4, COPY_ROWS = 1024 };

struct copy_model {
    float in[COPY_INPUT][COPY_HIDDEN], bias[COPY_HIDDEN];
    float out[COPY_SPAN][COPY_HIDDEN], intercept[COPY_SPAN];
};

struct copy_row {
    uint8_t x[COPY_INPUT], length;
};

struct copy_data {
    struct copy_row row[COPY_ROWS];
    int count, positive;
};

/* n is the exclusive end of the confirmed prefix. Candidates start
 * immediately after a matching word. A match can cross the different
 * token IDs used for the first word and a word with leading whitespace. */
static int copy_features(const int32_t *ids, const struct spec_word *w,
                         int n, int source, struct copy_row *row)
{
    int last = n-1, prev = source-1;
    if (w[last].kind < PHRASE_WORD || w[prev].kind < PHRASE_WORD ||
        strcmp(w[last].text, w[prev].text) ||
        w[source].kind < PHRASE_WORD || !w[source].space)
        return 0;
    int match = 1;
    while (match < 4 && match <= prev && ids[prev-match] == ids[last-match])
        ++match;
    /* A single short token in the middle of a sentence is too common
     * to anchor a phrase. A sentence opener is a different position. */
    if (match == 1 && !w[last].text[3] && !(prev == 0 && w[last-1].kind == PHRASE_STOP))
        return 0;
    int span = 1;
    while (span < COPY_SPAN && source+span < last &&
           w[source+span].space && w[source+span].kind >= PHRASE_WORD)
        ++span;

    *row = (struct copy_row){ .x = {
        match >= 2, match >= 3, match >= 4,
        w[last].kind == PHRASE_NAME, !!w[last].text[3], !!w[last].text[5],
        prev == 0, prev && w[prev-1].kind == PHRASE_STOP,
        w[last-1].kind == PHRASE_STOP, w[last-1].kind == PHRASE_NAME,
        !!w[last-1].text[3], !!w[last-1].text[5],
        w[source].kind == PHRASE_NAME, !!w[source].text[3], !!w[source].text[5],
        span >= 2, span >= 3, span >= 4,
        w[source+span].kind == PHRASE_STOP,
        w[source+span-1].kind == PHRASE_NAME,
    }};
    return span;
}

static void copy_forward(const struct copy_model *m, const struct copy_row *row,
                         float *h, float *p)
{
    for (int j = 0; j < COPY_HIDDEN; ++j) {
        float z = m->bias[j];
        for (int i = 0; i < COPY_INPUT; ++i)
            z += m->in[i][j] * row->x[i];
        h[j] = tanhf(z);
    }
    for (int k = 0; k < COPY_SPAN; ++k) {
        float z = m->intercept[k];
        for (int j = 0; j < COPY_HIDDEN; ++j)
            z += m->out[k][j] * h[j];
        p[k] = 1.0f / (1.0f + expf(-z));
    }
}

/* At training time only, look past n to assign the number of matching
 * tokens. The feature builder can see only the same prefix as inference. */
static int copy_collect(struct copy_data *d, const int32_t *ids,
                        const struct spec_word *w, int len)
{
    for (int n = 3; n < len; ++n) {
        for (int j = 1; j < n-1; ++j) {
            struct copy_row row;
            int span = copy_features(ids, w, n, j, &row);
            if (!span)
                continue;
            while (row.length < span && n+row.length < len &&
                   ids[n+row.length] == ids[j+row.length])
                ++row.length;
            if (d->count >= COPY_ROWS)
                return 0;
            d->row[d->count++] = row;
            d->positive += row.length > 0;
        }
    }
    return 1;
}

static int copy_fit(struct copy_model *m, struct copy_data *d)
{
    if (!d->positive || d->positive == d->count)
        return 0;
    uint32_t seed = 53;
    for (int i = 0; i < COPY_INPUT; ++i)
        for (int j = 0; j < COPY_HIDDEN; ++j)
            m->in[i][j] = neural_random(&seed) * 0x1p-25f - 0.25f;
    for (int epoch = 0; epoch < NN_EPOCHS; ++epoch) {
        float rate = 0.06f / (1 + 0.1f * epoch);
        for (int left = d->count; left > 0; --left) {
            int index = neural_random(&seed) % left;
            struct copy_row row = d->row[index];
            d->row[index] = d->row[left-1];
            d->row[left-1] = row;
            float p[COPY_SPAN], h[COPY_HIDDEN], dh[COPY_HIDDEN] = {0};
            copy_forward(m, &row, h, p);
            for (int k = 0; k < COPY_SPAN; ++k) {
                float error = rate * (p[k] - (k < row.length));
                m->intercept[k] -= error;
                for (int j = 0; j < COPY_HIDDEN; ++j) {
                    dh[j] += error * m->out[k][j];
                    m->out[k][j] -= error * h[j];
                }
            }
            for (int j = 0; j < COPY_HIDDEN; ++j) {
                float v = dh[j] * (1-h[j]*h[j]);
                m->bias[j] -= v;
                for (int i = 0; i < COPY_INPUT; ++i)
                    m->in[i][j] -= v * row.x[i];
            }
        }
    }
    return 1;
}

static int copy_predict(const struct copy_model *m, const int32_t *ids,
                        const struct spec_word *w, int n, int32_t *out, int limit)
{
    if (n < 3 || limit <= 0 || w[n-1].kind < PHRASE_WORD)
        return 0;
    int count = 0, selected = 0;
    for (int j = 1; j < n-1; ++j) {
        struct copy_row row;
        int span = copy_features(ids, w, n, j, &row);
        if (!span)
            continue;
        float p[COPY_SPAN], h[COPY_HIDDEN];
        copy_forward(m, &row, h, p);
        int k = 0;
        /* A modest threshold worked best on the held-out prose set.
         * Require confidence at every position. If several candidates
         * pass, offer only their common prefix to the verifier. */
        while (k < span && k < limit && p[k] >= 0.45f)
            ++k;
        if (!k)
            continue;
        if (!count) {
            count = k;
            selected = j;
        } else {
            int common = 0;
            while (common < count && common < k && ids[selected+common] == ids[j+common])
                ++common;
            if (!common)
                return 0;
            count = common;
        }
    }
    for (int i = 0; i < count; ++i)
        out[i] = ids[selected+i];
    return count;
}

#endif
