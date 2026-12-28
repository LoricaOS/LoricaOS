/* Token-level prompt lookup. The caller provides just the current request's
 * verified prefix; no state or predictions survive a request boundary. */
#ifndef QWEN4_SPEC_H
#define QWEN4_SPEC_H

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

enum { MIN_MATCH = 4, SINGLE_MATCH = 6, MAX_MATCH = 8, MAX_DRAFT = 8 };

/* A model can propose immediately after the first output token, even
 * with a one-token prompt. Only pure lookup needs a repeated prefix. */
static int spec_window(int n, int steps, int requested, bool has_model)
{
    int first = has_model || n >= MIN_MATCH ? 1 : MIN_MATCH + 1 - n;
    int possible = steps - first - 1; /* reserve the target's bonus token */
    return possible <= 0 ? 0 : possible < requested ? possible : requested;
}

static int spec_draft(const int32_t *history, int n, int32_t *draft, int limit)
{
    /* Only propose the continuation on which all equally long matches
     * agree. A single observation needs a longer match than a repeated
     * pattern. Short coincidental word pairs are poor predictors. */
    int best = MIN_MATCH - 1, period = 0, votes = 0, count = 0;
    for (int d = 1; d <= n - best; ++d) {
        int match = 0;
        while (match < n - d && match < MAX_MATCH &&
               history[n - match - 1] == history[n - d - match - 1])
            ++match;
        if (match > best) {
            best = match;
            period = d;
            votes = 1;
            count = limit < best ? limit : best;
        } else if (period && match == best) {
            ++votes;
            int i = 0;
            while (i < count && history[n - period + i % period] == history[n - d + i % d])
                ++i;
            count = i;
        }
    }
    if (!period || (votes == 1 && best < SINGLE_MATCH))
        return 0;
    /* An overlapping match can describe a short repeating sequence. */
    for (int i = 0; i < count; ++i)
        draft[i] = history[n - period + i % period];
    return count;
}

/* A shorter token match is useful when the text supplies boundaries.
 * Recognize repeated sentence openings and closed names such as "in
 * Salt Lake City,". Leave punctuation, split words and ambiguous
 * continuations to the target. Word data comes from confirmed IDs only. */
enum { PHRASE_OTHER, PHRASE_STOP, PHRASE_WORD, PHRASE_NAME };
struct spec_word {
    char text[32];
    uint8_t kind, space;
};

static struct spec_word spec_word(const char *piece, int bytes)
{
    struct spec_word w = {0};
    if (bytes <= 0 || bytes >= (int)sizeof(w.text))
        return w;
    if (bytes == 1 && strchr(".,;:!?\n", *piece) && *piece) {
        w.kind = PHRASE_STOP;
        return w;
    }
    w.space = *piece == ' ';
    piece += w.space;
    bytes -= w.space;
    if (!bytes)
        return w;
    for (int i = 0; i < bytes; ++i)
        if (!((piece[i] >= 'A' && piece[i] <= 'Z') ||
              (piece[i] >= 'a' && piece[i] <= 'z')))
            return w;
    w.kind = *piece >= 'A' && *piece <= 'Z' ? PHRASE_NAME : PHRASE_WORD;
    memcpy(w.text, piece, bytes);
    return w;
}

static int spec_phrase(const int32_t *history, const struct spec_word *word,
                       int prompt, int n, int32_t *draft, int limit)
{
    if (n < 5 || limit <= 0 || !word[n-1].space || word[n-1].kind < PHRASE_WORD ||
        word[n-2].kind < PHRASE_WORD)
        return 0;
    int start = -1;
    for (int j = 0; j <= n-5; ++j) {
        if (history[j+1] != history[n-1] || strcmp(word[j].text, word[n-2].text))
            continue;
        if (start >= 0)
            return 0;
        start = j;
    }
    if (start < 0)
        return 0;
    int next = start + 2, count = 0;
    int opening = start == 0 && word[0].kind == PHRASE_NAME &&
                  word[n-3].kind == PHRASE_STOP && word[n-1].text[3];
    if (opening) {
        /* Leading whitespace often changes the first ID after a full stop.
         * Only copy the prompt itself and at most the length of the match. */
        while (count < 2 && next+count < prompt && word[next+count].kind >= PHRASE_WORD &&
               word[next+count].space)
            ++count;
    } else {
        if (word[n-1].kind != PHRASE_NAME)
            return 0;
        while (count < 3 && next+count < n-2 && word[next+count].kind >= PHRASE_WORD &&
               word[next+count].space)
            ++count;
        if (!count || next+count >= n-2 || word[next+count].kind != PHRASE_STOP ||
            word[next+count-1].kind != PHRASE_NAME)
            return 0;
    }
    if (count > limit)
        count = limit;
    for (int j = 0; j < count; ++j)
        draft[j] = history[next+j];
    return count;
}

#endif
