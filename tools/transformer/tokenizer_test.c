/* Host checks using the supplied Stories vocabulary. */
#include "transformer.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "Tokenizer check failed at line %d: %s\n", __LINE__, #expr); \
    exit(1); \
} } while (0)

static void roundtrip(const lt_model *m, const char *text, const uint32_t *ids, size_t len)
{
    char out[512];
    uint32_t tokens[LT_CONTEXT];
    size_t count, total = 0;
    CHECK(!lt_encode(m, text, tokens, &count));
    CHECK(count == len && !memcmp(tokens, ids, len * sizeof(*ids)));
    for (size_t i = 0; i < count; ++i) {
        size_t n;
        CHECK(!lt_decode(m, tokens[i], i == 1, out + total, sizeof(out) - total, &n));
        total += n;
    }
    CHECK(total == strlen(text) && !memcmp(out, text, total));
}

int main(int argc, char **argv)
{
    CHECK(argc == 2);
    FILE *file = fopen(argv[1], "rb");
    CHECK(file && !fseek(file, 0, SEEK_END));
    long end = ftell(file);
    CHECK(end > 0 && !fseek(file, 0, SEEK_SET));
    size_t bytes = (size_t)end;
    uint8_t *data = malloc(bytes);
    lt_model *m = malloc(sizeof(*m));
    CHECK(file && data && m && fread(data, 1, bytes, file) == bytes && !fclose(file));
    CHECK(!lt_parse(m, data, bytes));

    roundtrip(m, "", (uint32_t[]){1}, 1);
    roundtrip(m, "Once upon a time,", (uint32_t[]){1,9038,2501,263,931,29892}, 6);
    roundtrip(m, "The little girl", (uint32_t[]){1,450,2217,7826}, 4);
    roundtrip(m, " Hello  world", (uint32_t[]){1,29871,15043,29871,3186}, 5);
    roundtrip(m, "  ", (uint32_t[]){1,1678}, 2);
    roundtrip(m, "caf\xc3\xa9", (uint32_t[]){1,274,28059}, 3);
    roundtrip(m, "\xf0\x9f\x90\xa3\n", (uint32_t[]){1,29871,243,162,147,166,13}, 7);
    roundtrip(m, " \x80", (uint32_t[]){1,259,131}, 3);
    char out[6] = {0};
    size_t n;
    CHECK(!lt_decode(m, 9038, 0, out, 5, &n) && n == 5 && !strcmp(out, " Once"));
    CHECK(lt_decode(m, 9038, 1, out, 3, &n) == ENOSPC && n == 0);
    CHECK(!lt_decode(m, m->eos, 0, out, 0, &n) && !n);
    CHECK(lt_decode(m, LT_VOCAB, 0, out, sizeof(out), &n) == EINVAL);
    for (unsigned i = 0; i < 256; ++i) {
        CHECK(!lt_decode(m, 3+i, 0, out, 1, &n));
        CHECK(n == 1 && (unsigned char)out[0] == i);
    }

    /* Width is checked after merges. A long string of spaces is a short prompt.
     * A newline has no mergeable vocabulary entry. */
    char prompt[2 * LT_CONTEXT];
    uint32_t tokens[LT_CONTEXT];
    memset(prompt, ' ', 2 * m->context - 1);
    prompt[2 * m->context - 1] = 0;
    CHECK(!lt_encode(m, prompt, tokens, &n) && n < m->context);
    memset(prompt, '\n', m->context);
    prompt[m->context-2] = 0;
    CHECK(!lt_encode(m, prompt, tokens, &n) && n == m->context);
    prompt[m->context-2] = '\n';
    prompt[m->context-1] = 0;
    CHECK(lt_encode(m, prompt, tokens, &n) == E2BIG && n == 0);
    m->pieces[13].data = "<0xFF>";
    CHECK(lt_encode(m, "\n", tokens, &n) == EINVAL);
    CHECK(lt_decode(m, 13, 0, out, sizeof(out), &n) == EINVAL);
    free(m);
    free(data);
    puts("PASS Stories prompt IDs, whitespace, byte fallback and context limits");
    return 0;
}
