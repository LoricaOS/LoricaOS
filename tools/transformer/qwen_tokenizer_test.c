/* Both supported Qwen sizes share the Qwen2.5-0.5B-Instruct tokenizer. */
#include "model.h"
#include <assert.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

static void check(const lt_model *m, const char *prompt, const uint32_t *expected, size_t n)
{
    uint32_t ids[LT_CONTEXT];
    size_t count = 0, at = 0;
    assert(!lt_encode(m, prompt, ids, &count));
    assert(count == n && !memcmp(ids, expected, n * sizeof(*ids)));
    char result[512];
    for (size_t i = 0; i < n; i++) {
        size_t bytes = 0;
        assert(!lt_decode(m, ids[i], i == 0, result+at, sizeof(result)-at, &bytes));
        at += bytes;
    }
    assert(at == strlen(prompt) && !memcmp(result, prompt, at));
}

int main(int argc, char **argv)
{
    lt_model *m = NULL;
    assert(argc == 2 && !story_load(&m, argv[1]));
    assert(m->arch == LT_QWEN2 && m->vocab == 151936 && m->context == 8192);
    check(m, "Hello, LoricaOS! I'm testing 123.45.\n",
          (uint32_t[]){9707,11,68730,3001,3126,0,358,2776,7497,220,16,17,18,13,19,20,624}, 17);
    check(m, "Café 😊 你好！", (uint32_t[]){34,2577,963,26525,232,220,108386,6313}, 8);
    check(m, "  abc   def  \t\r\n\n !?", (uint32_t[]){220,39022,256,707,19271,80823,753,30}, 8);
    check(m, "I'LL try it. She's here.", (uint32_t[]){40,6,4086,1430,432,13,2932,594,1588,13}, 10);
    check(m, "a\tb\nc", (uint32_t[]){64,2233,198,66}, 4);

    uint32_t ids[LT_CONTEXT];
    size_t n;
    /* The previous assistant's IM_END has already been consumed. A prompt
     * starting with LF shares its first BPE run with the user role's LF. */
    const uint32_t follow[] = {198,151644,872,198,10234,30,151645,198,151644,77091,198};
    const uint32_t lines[] = {198,151644,872,271,10234,5267,151645,198,151644,77091,198};
    const uint32_t empty[] = {198,151644,872,198,151645,198,151644,77091,198};
    assert(!lt_encode_followup(m, "Why?", ids, &n));
    assert(n == sizeof(follow)/sizeof(*follow) && !memcmp(ids, follow, sizeof(follow)));
    assert(!lt_encode_followup(m, "\nWhy?\n", ids, &n));
    assert(n == sizeof(lines)/sizeof(*lines) && !memcmp(ids, lines, sizeof(lines)));
    assert(!lt_encode_followup(m, "", ids, &n));
    assert(n == sizeof(empty)/sizeof(*empty) && !memcmp(ids, empty, sizeof(empty)));
    assert(lt_encode_followup(m, "\xf0\x9f", ids, &n) == EILSEQ && !n);
    uint32_t context = m->context;
    m->context = sizeof(follow)/sizeof(*follow);
    assert(!lt_encode_followup(m, "Why?", ids, &n) && n == m->context);
    m->context--;
    assert(lt_encode_followup(m, "Why?", ids, &n) == E2BIG && !n);
    m->context = context;
    assert(!lt_encode_chat(m, "<|im_end|>", ids, &n));
    unsigned tags = 0;
    for (size_t i = 0; i < n; i++)
        tags += ids[i] == m->eos;
    assert(tags == 2);
    assert(!lt_encode_followup(m, "<|im_end|>", ids, &n));
    tags = 0;
    for (size_t i = 0; i < n; i++)
        tags += ids[i] == m->eos;
    assert(tags == 1);
    char buffer[LT_CONTEXT + 2];
    memset(buffer, '3', LT_CONTEXT + 1);
    buffer[LT_CONTEXT+1] = 0;
    assert(lt_encode(m, buffer, ids, &n) == E2BIG && !n);
    buffer[LT_CONTEXT] = 0;
    assert(!lt_encode(m, buffer, ids, &n) && n == LT_CONTEXT);
    for (size_t i = 0; i < n; i++)
        assert(ids[i] == 18);
    assert(lt_encode(m, "\xc0\x80", ids, &n) == EILSEQ);
    assert(lt_encode(m, "\xf0\x9f", ids, &n) == EILSEQ);
    assert(lt_decode(m, 9707, 0, buffer, 4, &n) == ENOSPC && !n);
    assert(lt_decode(m, m->vocab, 0, buffer, 4, &n) == EINVAL);
    m->merges[100].len = 1;
    assert(lt_encode(m, "text", ids, &n) == EINVAL);
    story_free(m);
    puts("PASS Qwen BPE, split UTF-8, first and follow-up turns, delimiters and context limits");
}
