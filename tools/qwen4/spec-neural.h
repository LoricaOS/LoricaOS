/* Small next-token MLP. Four one-hot token classes feed a tanh hidden
 * layer, then a softmax over the actual token IDs seen in training. */
#ifndef QWEN4_SPEC_NEURAL_H
#define QWEN4_SPEC_NEURAL_H

#include <math.h>
#include <stdint.h>

enum { NN_HIDDEN = 24, NN_LABELS = 512, NN_EPOCHS = 20, NN_CLASSES = 135 };

struct neural_model {
    float input[4][NN_CLASSES][NN_HIDDEN], hidden_bias[NN_HIDDEN];
    float output[NN_LABELS][NN_HIDDEN], output_bias[NN_LABELS];
    int32_t ids[NN_LABELS];
    uint8_t shapes[NN_LABELS];
    uint32_t context;
    int labels, tokens;
};

struct neural_data {
    struct { uint32_t context; int label; } sample[1024];
    int count;
};

static uint32_t neural_random(uint32_t *seed)
{
    *seed = *seed * 1664525u + 1013904223u;
    return *seed >> 8;
}

/* Evaluate the MLP and normalize its scores with stable softmax. */
static int neural_forward(const struct neural_model *m, uint32_t ctx, float *h, float *p)
{
    if (!m->labels)
        return -1;
    for (int j = 0; j < NN_HIDDEN; ++j) {
        float sum = m->hidden_bias[j];
        for (int t = 0; t < 4; ++t)
            sum += m->input[t][(ctx >> (8 * t)) & 255][j];
        h[j] = tanhf(sum);
    }
    int best = 0;
    for (int i = 0; i < m->labels; ++i) {
        float sum = m->output_bias[i];
        for (int j = 0; j < NN_HIDDEN; ++j)
            sum += h[j] * m->output[i][j];
        p[i] = sum;
        if (p[i] > p[best])
            best = i;
    }
    float total = 0, peak = p[best];
    for (int i = 0; i < m->labels; ++i) {
        p[i] = expf(p[i] - peak);
        total += p[i];
    }
    if (!isfinite(total) || total < 1)
        return -1;
    for (int i = 0; i < m->labels; ++i)
        p[i] /= total;
    return best;
}

/* One gradient step on cross-entropy. Backpropagate into both layers
 * using the old output weights before updating them. */
static int neural_update(struct neural_model *m, uint32_t ctx, int label, float rate)
{
    float h[NN_HIDDEN], p[NN_LABELS], grad[NN_HIDDEN] = {0};
    if (neural_forward(m, ctx, h, p) < 0)
        return 0;
    for (int i = 0; i < m->labels; ++i) {
        float g = rate * (p[i] - (i == label));
        for (int j = 0; j < NN_HIDDEN; ++j) {
            grad[j] += g * m->output[i][j];
            m->output[i][j] -= g * h[j];
        }
        m->output_bias[i] -= g;
    }
    for (int j = 0; j < NN_HIDDEN; ++j) {
        float g = grad[j] * (1 - h[j] * h[j]);
        m->hidden_bias[j] -= g;
        for (int t = 0; t < 4; ++t)
            m->input[t][(ctx >> (8 * t)) & 255][j] -= g;
    }
    return 1;
}

/* Collect independent training examples, or adapt a private copy online
 * with a single verified label. New token IDs get their own output row. */
static int neural_observe(struct neural_model *m, int32_t token, uint8_t shape,
                          struct neural_data *data)
{
    if (!shape || shape >= NN_CLASSES)
        return 0;
    int label = 0;
    while (label < m->labels && m->ids[label] != token)
        ++label;
    if (label == NN_LABELS)
        return 0;
    if (label == m->labels) {
        m->ids[label] = token;
        m->shapes[label] = shape;
        ++m->labels;
    }
    if (m->context >> 24) {
        if (data) {
            if (data->count == (int)(sizeof(data->sample) / sizeof(data->sample[0])))
                return 0;
            data->sample[data->count].context = m->context;
            data->sample[data->count++].label = label;
        } else if (!neural_update(m, m->context, label, 0.04f)) {
            return 0;
        }
    }
    m->context = (m->context << 8) | shape;
    ++m->tokens;
    return 1;
}

static int neural_fit(struct neural_model *m, struct neural_data *data)
{
    if (!data->count || m->labels < 2)
        return 0;
    uint32_t seed = 1;
    for (int t = 0; t < 4; ++t)
        for (int c = 0; c < NN_CLASSES; ++c)
            for (int j = 0; j < NN_HIDDEN; ++j)
                m->input[t][c][j] = (float)neural_random(&seed) * 0x1p-26f - 0.125f;
    for (int epoch = 0; epoch < NN_EPOCHS; ++epoch) {
        float rate = 0.08f / (1 + 0.15f * epoch);
        for (int left = data->count; left > 0; --left) {
            int i = neural_random(&seed) % left;
            if (!neural_update(m, data->sample[i].context, data->sample[i].label, rate))
                return 0;
            uint32_t ctx = data->sample[i].context;
            int label = data->sample[i].label;
            data->sample[i] = data->sample[left - 1];
            data->sample[left - 1].context = ctx;
            data->sample[left - 1].label = label;
        }
    }
    m->context = 0;
    return 1;
}

static int neural_predict(const struct neural_model *m, int32_t *out, int limit)
{
    /* Roll the guesses forward locally, never into the training state. */
    uint32_t ctx = m->context;
    int n = 0;
    while (n < limit && (ctx >> 24)) {
        float h[NN_HIDDEN], p[NN_LABELS];
        int best = neural_forward(m, ctx, h, p);
        if (best < 0)
            return -1;
        if (p[best] < 0.85f)
            break;
        out[n++] = m->ids[best];
        ctx = (ctx << 8) | m->shapes[best];
    }
    return n;
}

#endif
