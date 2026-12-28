#ifndef LORICA_DFLASH_SELECTOR_H
#define LORICA_DFLASH_SELECTOR_H

#include <math.h>
#include <stddef.h>
#include <stdint.h>

/* The DFlash2 graph returns a padded lattice. Row zero is the anchor.
 * Each subsequent row contains K float token IDs, then K score vectors,
 * one per previous candidate. The first step uses the anchor's scores.
 * Only the target verifier can commit these guesses to the sequence. */
static int dflash_select(const float *rows, int stride, int top_k, int vocab,
                         int limit, float min_prob, int32_t *out)
{
    int32_t selected[8];
    if (!rows || !out || top_k < 1 || top_k > vocab || vocab > (1 << 24) ||
        stride <= 0 || top_k > (stride - top_k) / top_k ||
        limit < 0 || limit > (int)(sizeof(selected) / sizeof(selected[0])) ||
        !(min_prob >= 0.0f && min_prob <= 1.0f))
        return -1;

    int previous = 0, count = 0;
    while (count < limit) {
        const float *row = rows + (size_t)(count + 1) * stride;
        for (int c = 0; c < top_k; ++c) {
            float id = row[c];
            if (!(id >= 0.0f && id < vocab) || (float)(int32_t)id != id)
                return -1;
        }
        const float *scores = row + (previous + 1) * top_k;
        int best = 0;
        for (int c = 0; c < top_k; ++c) {
            if (!isfinite(scores[c]))
                return -1;
            if (scores[c] > scores[best])
                best = c;
        }
        if (min_prob > 0.0f) {
            float sum = 0.0f;
            for (int c = 0; c < top_k; ++c)
                sum += expf(scores[c] - scores[best]);
            if (1.0f / sum < min_prob)
                break;
        }
        selected[count++] = (int32_t)row[best];
        previous = best;
    }
    for (int i = 0; i < count; ++i)
        out[i] = selected[i];
    return count;
}

#endif
