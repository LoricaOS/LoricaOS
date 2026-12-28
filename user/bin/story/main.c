/* Greedy text generation with optional device projections. */
#define _POSIX_C_SOURCE 200809L
#include "transformer.h"
#include "wire.h"
#include <signal.h>
#include <unistd.h>
#include "model.h"
#include <errno.h>
#include <locale.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

static void usage(FILE *out)
{
    fputs("Usage: story [--model FILE] [--steps N] [--threads N] [--gpu] [--chat] [prompt]\n"
          "       story --connect [--socket PATH] [--steps N] [prompt]\n"
          "--connect without a prompt opens a multi-turn chat (/reset, /quit).\n"
          "Defaults to /usr/share/story/model.gguf, 32 new tokens and 4 threads.\n"
          "--gpu requires the Aegis NVIDIA profile and runs transformer layers on the GPU.\n"
          "--chat wraps a Qwen2.5 Instruct prompt and prints only the reply.\n"
          "Example: story --steps 16 \"Once upon a time,\"\n", out);
}

static int number(const char *s, unsigned limit, unsigned *out)
{
    char *end;
    if (*s < '0' || *s > '9')
        return 0;
    unsigned long n = strtoul(s, &end, 10);
    if (*end || !n || n > limit)
        return 0;
    *out = (unsigned)n;
    return 1;
}

/* A byte-fallback token can be only part of a UTF-8 character. Keep the
 * decoder across pieces, filtering terminal controls even in the prompt. */
static int display(mbstate_t *state, const char *s, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        wchar_t ch;
        size_t n = mbrtowc(&ch, s + i, 1, state);
        if (n == (size_t)-2)
            continue;
        if (n == (size_t)-1) {
            memset(state, 0, sizeof(*state));
            ch = '?';
        }
        if ((ch < 32 && ch != '\n' && ch != '\t') || (ch >= 127 && ch <= 159))
            ch = '?';
        if (printf("%lc", (wint_t)ch) < 0)
            return EIO;
    }
    return fflush(stdout) ? EIO : 0;
}

static int request(int fd, const char *prompt, unsigned steps)
{
    int err = story_send(fd, prompt, steps);
    if (err)
        return err;
    mbstate_t state = {0};
    char piece[STORY_PIECE];
    int n;
    while ((n = story_receive(fd, piece)) > 0) {
        if ((err = display(&state, piece, n)))
            return err;
    }
    if (n < 0)
        return -n;
    if (steps && (puts(mbsinit(&state) ? "" : "?") < 0 || fflush(stdout)))
        return EIO;
    return 0;
}

static int client(const char *path, const char *prompt, unsigned steps)
{
    if (signal(SIGPIPE, SIG_IGN) == SIG_ERR)
        return errno;
    int fd = story_socket(path, 0);
    if (fd < 0)
        return errno;
    int err = 0;
    if (prompt) {
        err = request(fd, prompt, steps);
    } else {
        int tty = isatty(STDIN_FILENO);
        char line[STORY_MAX_PROMPT + 2];
        if (tty)
            fputs("Enter a message, /reset for a new chat, or /quit to leave.\n", stderr);
        for (;;) {
            if (tty)
                fputs("You> ", stderr);
            size_t len = 0;
            int ch;
            while ((ch = getchar()) != EOF && ch != '\n') {
                if (len < sizeof(line))
                    line[len++] = (char)ch;
            }
            if (ch == EOF && (ferror(stdin) || !len)) {
                if (ferror(stdin))
                    err = EIO;
                break;
            }
            if (len && line[len-1] == '\r')
                len--;
            if (len > STORY_MAX_PROMPT || memchr(line, 0, len)) {
                if (!tty) {
                    err = len > STORY_MAX_PROMPT ? E2BIG : EINVAL;
                    break;
                }
                fputs("story: invalid or oversized message\n", stderr);
                continue;
            }
            line[len] = '\0';
            if (!len)
                continue;
            if (!strcmp(line, "/quit"))
                break;
            int reset = !strcmp(line, "/reset");
            err = reset ? request(fd, "", 0) : request(fd, line, steps);
            if (err && tty && (err == E2BIG || err == EILSEQ)) {
                fputs(err == E2BIG ? "story: context full, try /reset or a shorter message\n"
                                  : "story: invalid UTF-8\n", stderr);
                err = 0;
            }
            if (err)
                break;
            if (reset && tty)
                fputs("New chat.\n", stderr);
        }
    }
    close(fd);
    return err;
}

static int generate(const lt_model *m, const char *prompt, unsigned steps, unsigned threads,
                    int gpu, int chat)
{
    uint32_t tokens[LT_CONTEXT];
    size_t count;
    int err = chat ? lt_encode_chat(m, prompt, tokens, &count)
                   : lt_encode(m, prompt, tokens, &count);
    if (err)
        return err;
    if (!count)
        return EINVAL;
    /* The last prompt token predicts the first generated token. */
    size_t calls = count - 1 + steps;
    if (calls > m->context)
        return E2BIG;

    lc_pool *pool = NULL;
    lt_session *session = NULL;
    story_gpu device = {0};
    float *logits = gpu ? NULL : malloc(m->vocab * sizeof(float));
    if (!gpu && !logits)
        return ENOMEM;
    mbstate_t state = {0};
    if ((err = lc_pool_create(&pool, threads, LC_AUTO)) ||
        (err = lt_session_create(&session, m, pool)) ||
        (gpu && (err = story_gpu_enable(&device, session, m))))
        goto done;

    if ((err = lt_prefill(session, tokens, count - 1)))
        goto done;
    uint32_t next = 0;
    for (size_t i = count - 1; i < calls; i++) {
        uint32_t input = i < count ? tokens[i] : next;
        if ((err = lt_step(session, input, logits, &next))) {
            if (i < count)
                goto done;
            break;
        }
        if (i + 1 == count && !chat && (err = display(&state, prompt, strlen(prompt))))
            break;
        if (next == m->eos || (m->arch == LT_QWEN2 && next == m->bos))
            break;
        char piece[128];
        size_t bytes;
        if ((err = lt_decode(m, next, i == 0, piece, sizeof(piece), &bytes)) ||
            (err = display(&state, piece, bytes)))
            break;
    }
    if (puts(mbsinit(&state) ? "" : "?") < 0 || fflush(stdout))
        err = EIO;
done:
    free(logits);
    lt_session_destroy(session);
    int release = story_gpu_destroy(&device);
    lc_pool_destroy(pool);
    return err ? err : release;
}

int main(int argc, char **argv)
{
    const char *path = "/usr/share/story/model.gguf";
    const char *socket_path = NULL;
    int remote = 0, local = 0;
    unsigned steps = 32, threads = 4;
    int i = 1, gpu = 0, chat = 0;
    while (i < argc && argv[i][0] == '-') {
        const char *arg = argv[i++];
        if (!strcmp(arg, "--help")) {
            usage(stdout);
            return 0;
        }
        if (!strcmp(arg, "--"))
            break;
        if (!strcmp(arg, "--connect")) {
            remote = 1;
            continue;
        }
        if (!strcmp(arg, "--gpu")) {
            gpu = 1;
            continue;
        }
        if (!strcmp(arg, "--chat")) {
            chat = 1;
            continue;
        }
        if (i == argc)
            goto invalid;
        if (!strcmp(arg, "--socket"))
            socket_path = argv[i];
        else if (!strcmp(arg, "--model")) {
            local = 1;
            path = argv[i];
        } else if (!strcmp(arg, "--steps")) {
            if (!number(argv[i], LT_CONTEXT, &steps))
                goto invalid;
        } else if (!strcmp(arg, "--threads")) {
            local = 1;
            if (!number(argv[i], 1024, &threads))
                goto invalid;
        } else {
            goto invalid;
        }
        i++;
    }
    if (argc - i > 1 || !*path)
        goto invalid;

    setlocale(LC_CTYPE, "C.UTF-8");
    if (remote) {
        if (local || gpu || chat)
            goto invalid;
        int err = client(socket_path ? socket_path : STORY_SOCKET, i == argc ? NULL : argv[i], steps);
        if (err)
            fprintf(stderr, "story: chat failed (%s)\n", strerror(err));
        return err ? 1 : 0;
    }
    if (socket_path)
        goto invalid;
    lt_model *m;
    int err = story_load(&m, path);
    if (err) {
        fprintf(stderr, "story: cannot load model (%s)\n", strerror(err));
        return 1;
    }
    const char *prompt = i == argc ? "" : argv[i];
    if (chat && m->arch != LT_QWEN2) {
        fputs("story: --chat requires a Qwen2.5 Instruct model\n", stderr);
        story_free(m);
        return 2;
    }
    if (!chat && m->arch == LT_QWEN2 && !*prompt) {
        fputs("story: provide a Qwen prompt or use --chat\n", stderr);
        story_free(m);
        return 2;
    }
    err = generate(m, prompt, steps, threads, gpu, chat);
    if (err == E2BIG)
        fprintf(stderr, "story: prompt and requested steps exceed %u tokens\n", m->context);
    else if (err)
        fprintf(stderr, "story: generation failed (%s)\n", strerror(err));
    story_free(m);
    return err ? 1 : 0;
invalid:
    usage(stderr);
    return 2;
}
