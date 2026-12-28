/* Standalone test, no model files required. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "spec.h"
#include "spec-learn.h"
#include "spec-pointer.h"

static void record_start(struct neural_model *m, struct neural_data *data, int id, int digit)
{
    m->context = 0;
    assert(neural_observe(m, id, token_shape(digit ? "7" : "M", 1), data));
    assert(neural_observe(m, 1, ':', data));
    assert(neural_observe(m, id + 1, token_shape(" log", 4), data));
    assert(neural_observe(m, id + 2, token_shape("24", 2), data));
}

static void test_neural(void)
{
    /* The first token class determines which pair closes the record.
     * Withhold all lexical IDs used in evaluation from training. */
    struct neural_model prior = {0};
    struct neural_data data = {0};
    for (int i = 0; i < 48; ++i) {
        record_start(&prior, &data, 100 + i * 3, i % 2);
        assert(neural_observe(&prior, i % 2 ? 7 : 8, i % 2 ? ']' : '}', &data));
        assert(neural_observe(&prior, 9, '\n', &data));
    }
    assert(neural_fit(&prior, &data));
    int32_t out[3] = {0};
    assert(neural_predict(&prior, out, 2) == 0); /* no document context carried over */
    for (int i = 0; i < 12; ++i) {
        struct neural_model live = prior;
        record_start(&live, NULL, 900 + i * 3, i % 2);
        uint32_t context = live.context;
        assert(neural_predict(&live, out, 2) == 2);
        assert(out[0] == (i % 2 ? 7 : 8) && out[1] == 9 && out[2] == 0);
        assert(neural_predict(&live, out, 1) == 1 && live.context == context);
        /* Shift the output distribution with verified labels, including
         * a new token absent from the fitted vocabulary. */
        for (int j = 0; j < 48; ++j) {
            live.context = context;
            assert(neural_observe(&live, 9999, '!', NULL));
        }
        live.context = context;
        assert(neural_predict(&live, out, 1) == 1 && out[0] == 9999);
    }
    puts("PASS held-out neural predictions, multi-token drafts and request-local adaptation");
}

static void test_learning(void)
{
    struct learned_model lm = {0};
    const uint8_t number = token_shape(" 137", 4);
    const uint8_t name = token_shape(" Delta", 6);
    int32_t out[MAX_DRAFT];
    /* Different IDs but matching classes. No token subsequence occurs
     * twice. The model must predict both delimiters without memorizing
     * either the context IDs or the test continuation. */
    for (int i = 0; i < 4; ++i) {
        lm.context = 0;
        assert(learned_observe(&lm, 100 + i, number));
        assert(learned_observe(&lm, 200 + i, name));
        assert(learned_observe(&lm, 300 + i, number));
        assert(learned_predict(&lm, out, MAX_DRAFT) == 0);
        assert(learned_observe(&lm, 401, ']'));
        assert(learned_observe(&lm, 402, '\n'));
    }
    lm.context = 0;
    assert(learned_observe(&lm, 10, token_shape("1", 1)));
    assert(learned_observe(&lm, 11, token_shape(" Birch", 6)));
    assert(learned_observe(&lm, 12, token_shape(" 86", 3)));
    struct learned_model prior = lm;
    assert(learned_predict(&lm, out, MAX_DRAFT) == 2 && out[0] == 401 && out[1] == 402);
    assert(learned_predict(&lm, out, 1) == 1 && out[0] == 401);
    assert(learned_predict(&lm, out, 0) == 0);
    assert(!memcmp(&prior, &lm, sizeof(lm)));
    /* A conflicting verified label reduces confidence. No contamination
     * of the immutable prior or speculative feedback into its counts. */
    assert(learned_observe(&lm, 403, '}'));
    lm.context = prior.context;
    assert(learned_predict(&lm, out, MAX_DRAFT) == 0);
    assert(learned_predict(&prior, out, MAX_DRAFT) == 2);
    struct learned_model blank = { .context = prior.context };
    assert(learned_predict(&blank, out, MAX_DRAFT) == 0);
    puts("PASS held-out class predictions and confidence backoff");
}

static void check(int32_t *history, int n, int limit, int expected_n, const int32_t *expected)
{
    /* Runner writes into the same buffer, immediately past the prefix.
     * Poison the tail so reading a previous request's output cannot work. */
    for (int i = 0; i <= MAX_DRAFT; ++i)
        history[n + i] = -1;
    int k = spec_draft(history, n, history + n, limit);
    assert(k == expected_n);
    if (k)
        assert(!memcmp(history + n, expected, k * sizeof(*expected)));
    assert(history[n + k] == -1);
}

static void test_phrases(void)
{
    /* Real BPE tokenizers distinguish the first word from a word with a
     * leading space. Two IDs may spell the same word at sentence start. */
    const char *const pieces[] = {
        "A", " short", " trip", " through", " town", ".", " A", " Another",
        " in", " Salt", " Lake", " City", ",", " and", " Beach",
    };
    struct spec_word words[32];
    int32_t draft[MAX_DRAFT + 1] = {0};
    int32_t opener[] = {0,1,2,3,4,5,6,1};
    for (int i = 0; i < 8; ++i)
        words[i] = spec_word(pieces[opener[i]], (int)strlen(pieces[opener[i]]));
    assert(spec_phrase(opener, words, 5, 8, draft, 8) == 2);
    assert(draft[0] == 2 && draft[1] == 3 && draft[2] == 0);
    assert(spec_phrase(opener, words, 5, 8, draft, 1) == 1);
    assert(spec_phrase(opener, words, 3, 8, draft, 8) == 1);
    assert(spec_phrase(opener, words, 2, 8, draft, 8) == 0);
    assert(spec_phrase(opener, words, 5, 8, draft, 0) == 0);
    opener[6] = 7;
    words[6] = spec_word(" Another", 8);
    assert(!spec_phrase(opener, words, 5, 8, draft, 8));

    int32_t names[32] = {8,9,10,11,12,13,8,9,14,5,13,8,9};
    for (int i = 0; i < 13; ++i)
        words[i] = spec_word(pieces[names[i]], (int)strlen(pieces[names[i]]));
    /* A discarded guess overwrites the stale suffix, never the prefix. */
    int32_t original[32];
    memcpy(original, names, sizeof(names));
    assert(spec_phrase(names, words, 6, 8, names + 8, 8) == 2);
    assert(names[8] == 10 && names[9] == 11 && names[10] == 13);
    assert(!memcmp(names, original, 8 * sizeof(int32_t)));
    memcpy(names, original, sizeof(names));
    assert(!spec_phrase(names, words, 6, 13, draft, 8)); /* conflicting places */
    words[4] = spec_word("shore", 5);
    assert(!spec_phrase(names, words, 6, 8, draft, 8));  /* incomplete word */
    words[4] = spec_word(".", 1);
    words[3] = spec_word(" road", 5);
    assert(!spec_phrase(names, words, 6, 8, draft, 8));  /* ordinary prose */
    /* A short connector between place names is part of the phrase.
     * The old punctuation is never copied along with the words. */
    names[2] = 13;
    names[3] = 14;
    words[2] = spec_word(" and", 4);
    words[3] = spec_word(" Beach", 6);
    draft[2] = -1;
    assert(spec_phrase(names, words, 6, 8, draft, 8) == 2);
    assert(draft[0] == 13 && draft[1] == 14 && draft[2] == -1);
    assert(!spec_word(NULL, -9).kind);
    assert(!spec_word(NULL, 128).kind);
    puts("PASS phrase boundaries, repeated openings, request isolation and ambiguity");
}

static void test_copy(void)
{
    /* During training, repeated names have a two-token continuation.
     * Repeated nouns in parallel clauses change their verb instead.
     * Evaluation uses new words and token IDs for both classes. */
    struct copy_model m = {0};
    struct copy_data data = {0};
    assert(!copy_fit(&m, &data));
    const char *const examples[][9] = {
        {"Visit", " River", " and", " Stone", ".", " Try", " River", " and", " Stone"},
        {"Each", " shelf", " was", " blue", ".", " Another", " shelf", " has", " wheels"},
        {"Find", " Paula", " or", " Tanner", ".", " Ask", " Paula", " or", " Tanner"},
        {"Each", " plate", " was", " clean", ".", " Another", " plate", " needs", " soap"}
    };
    for (int i = 0; i < 64; ++i) {
        int32_t ids[] = {0,1,2,3,4,5,1,i%2 ? 6:2,i%2 ? 7:3};
        struct spec_word w[9];
        for (int j = 0; j < 9; ++j) {
            const char *piece = examples[i%2][j];
            w[j] = spec_word(piece, (int)strlen(piece));
        }
        assert(copy_collect(&data, ids, w, 9));
    }
    assert(data.positive && data.count > data.positive);
    assert(copy_fit(&m, &data));
    struct copy_model saved = m;
    for (int i = 2; i < 4; ++i) {
        int32_t ids[] = {900,901,902,903,904,905,901,-1,-1,-1};
        struct spec_word w[7];
        for (int j = 0; j < 7; ++j) {
            const char *piece = examples[i][j];
            w[j] = spec_word(piece, (int)strlen(piece));
        }
        for (int n = 0; n <= MAX_DRAFT; ++n) {
            ids[7] = ids[8] = -1;
            int k = copy_predict(&m, ids, w, 7, ids+7, n);
            assert(k == (i == 3 ? 0 : n < 2 ? n : 2));
            if (k > 0) assert(ids[7] == 902);
            if (k > 1) assert(ids[8] == 903);
            assert(ids[7+k] == -1);
        }
    }
    assert(!memcmp(&m, &saved, sizeof(m)));

    /* Even confident candidates may disagree. Return only the extent of
     * the shared continuation. The trailing occurrence has no successor. */
    memset(&m, 0, sizeof(m));
    for (int j = 0; j < COPY_SPAN; ++j)
        m.intercept[j] = 8;
    const char *const pieces[] = {" Pine", " and", " Birch", ".", " Pine", " and", " Oak", ".", " Pine"};
    struct spec_word w[9];
    for (int j = 0; j < 9; ++j)
        w[j] = spec_word(pieces[j], (int)strlen(pieces[j]));
    int32_t ids[] = {1,2,3,4,1,2,5,4,1};
    int32_t out[MAX_DRAFT] = {0};
    assert(copy_predict(&m, ids, w, 9, out, MAX_DRAFT) == 1 && out[0] == 2 && out[1] == 0);
    ids[5] = 6;
    w[5] = spec_word(" or", 3);
    assert(copy_predict(&m, ids, w, 9, out, MAX_DRAFT) == 0);
    puts("PASS neural copy span fit, unseen words, prefix isolation and ambiguity");
}

int main(void)
{
    test_copy();
    test_phrases();
    test_learning();
    test_neural();
    assert(spec_window(10, 1, 8, false) == 0);
    assert(spec_window(10, 6, 8, false) == 4);
    assert(spec_window(1, 64, 8, false) == 8);
    assert(spec_window(32, 64, 0, false) == 0);

    /* Models can draft after the first prediction. Each batch reserves
     * one slot for a correction or bonus token from the target. */
    assert(spec_window(1, 1, 8, true) == 0);
    assert(spec_window(1, 2, 8, true) == 0);
    assert(spec_window(1, 3, 8, true) == 1);
    assert(spec_window(1, 4, 8, true) == 2);
    assert(spec_window(1, 4, 8, false) == 0);
    assert(spec_window(1, 4, 1, true) == 1);
    assert(spec_window(1, 64, 0, true) == 0);
    assert(spec_window(1, 64, 8, true) == 8);
    for (int p = MIN_MATCH; p <= 64; ++p)
        for (int steps = 1; steps <= 64; ++steps)
            for (int k = 0; k <= MAX_DRAFT; ++k)
                assert(spec_window(p, steps, k, true) == spec_window(p, steps, k, false));

    /* No short-request optimization may exclude a possible draft. Try
     * every split of all binary histories through twelve tokens. */
    for (int n = 1; n <= 12; ++n) {
        for (int mask = 0; mask < (1 << n); ++mask) {
            int32_t h[12], draft[MAX_DRAFT];
            for (int i = 0; i < n; ++i)
                h[i] = (mask >> i) & 1;
            for (int p = 1; p < n; ++p) {
                int capacity = spec_window(p, n - p, MAX_DRAFT, false);
                for (int i = p + 1; i < n - 1; ++i)
                    assert(spec_draft(h, i, draft, n - i - 1) <= capacity);
            }
        }
    }

    /* A single short phrase is weak evidence. Two matching continuations
     * can support a short prefix, up to the point where they diverge. */
    int32_t a[40] = {1,2,3,4,5,6,7, 1,2,3,4,5,6,8, 1,2,3,4};
    check(a, 18, 8, 2, (int32_t[]){5,6});
    a[11] = 9;
    check(a, 18, 8, 0, NULL);
    check(a, 11, 8, 0, NULL);
    check(a, 10, 8, 0, NULL);
    check(a, 9, 8, 0, NULL);
    check(a, 1, 8, 0, NULL);

    /* A longer match overrides conflicting evidence at shorter lengths. */
    int32_t b[40] = {1,2,3,4,5,6,7,8,9, 3,4,5,6,0, 1,2,3,4,5,6};
    check(b, 20, 8, 6, (int32_t[]){7,8,9,3,4,5});

    /* Repetition arising entirely in the generated output. */
    int32_t c[32] = {99,1,2,1,2,1,2,1,2,1,2};
    for (int k = 0; k <= MAX_DRAFT; ++k)
        check(c, 11, k, k, (int32_t[]){1,2,1,2,1,2,1,2});
    int32_t d[32] = {3,3,3,3,3,3,3,3,3};
    check(d, 9, 8, 8, (int32_t[]){3,3,3,3,3,3,3,3});
    puts("PASS prompt-lookup draft test");
}
