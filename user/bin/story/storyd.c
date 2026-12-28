/* One foreground Qwen worker. A connection owns the KV sequence, while the
 * model, pool, logits buffer and GPU weights live for the entire process. */
#define _POSIX_C_SOURCE 200809L
#include "model.h"
#include "wire.h"
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

struct worker {
    lt_model *model;
    lc_pool *pool;
    float *scores;
    story_gpu gpu;
    int accelerated;
};

struct chat {
    lt_session *session;
    uint32_t last;
};

static volatile sig_atomic_t stopping;
static void stop(int sig)
{
    (void)sig;
    stopping = 1;
}

static uint64_t now(void)
{
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t))
        return 0;
    return (uint64_t)t.tv_sec * 1000000000 + t.tv_nsec;
}

static int generate(struct worker *w, struct chat *c, int fd,
                    const char *text, uint32_t steps, int *fatal)
{
    uint64_t start = now();
    const lt_model *m = w->model;
    uint32_t tokens[LT_CONTEXT];
    size_t n, pos = lt_position(c->session);
    int err = pos ? lt_encode_followup(m, text, tokens, &n)
                  : lt_encode_chat(m, text, tokens, &n);
    if (err)
        return err;
    /* lt_step scored the last piece but has not consumed it. When a reply
     * hit its budget, retain that piece too, then close the assistant turn. */
    size_t tail = pos ? (c->last == m->eos ? 1 : 2) : 0;
    if (!n || pos + tail + n - 1 + steps > m->context)
        return E2BIG;
    if (tail) {
        memmove(tokens + tail, tokens, n * sizeof(tokens[0]));
        tokens[0] = c->last;
        tokens[tail - 1] = m->eos;
        n += tail;
    }

    /* After this point a failed batch or a short write can leave a partial
     * turn. End the connection instead of accepting a follow-up on it. */
    *fatal = 1;
    if (stopping)
        return EINTR;
    story_gpu before = w->gpu;
    if (!c->session) {
        if ((err = lt_session_create(&c->session, m, w->pool)) ||
            (w->accelerated && (err = story_gpu_enable(&w->gpu, c->session, m))))
            return err;
    }
    /* Give Vigil a shutdown point between device batches or CPU rows. */
    for (size_t at = 0; at < n - 1;) {
        size_t chunk = w->accelerated ? LT_PREFILL_ROWS : 1;
        if (chunk > n - 1 - at)
            chunk = n - 1 - at;
        if (stopping)
            return EINTR;
        if ((err = lt_prefill(c->session, tokens + at, chunk)))
            return err;
        at += chunk;
    }
    uint64_t ready = now(), first = 0;
    uint32_t token = tokens[n-1];
    for (uint32_t i = 0; i < steps; i++) {
        if (stopping)
            return EINTR;
        if ((err = lt_step(c->session, token, w->scores, &token)))
            return err;
        if (!i)
            first = now();
        if (token == m->eos || token == m->bos) {
            token = m->eos;
            break;
        }
        char piece[STORY_PIECE];
        size_t bytes;
        if ((err = lt_decode(m, token, 0, piece, sizeof(piece), &bytes)))
            return err;
        uint32_t size = bytes;
        if (bytes && ((err = story_write(fd, &size, sizeof(size))) ||
                      (err = story_write(fd, piece, bytes))))
            return err;
    }
    c->last = token;
    *fatal = 0;
    fprintf(stderr, "[STORYD] cached=%zu prefix=%zu scored=%zu batches=%u uploads=%u "
                    "bytes=%zu prefill_ns=%llu first_ns=%llu\n",
            pos, n-1, lt_position(c->session) - pos - (n-1),
            w->gpu.prefill_batches - before.prefill_batches, w->gpu.uploads - before.uploads,
            w->gpu.bytes - before.bytes, (unsigned long long)(ready - start),
            (unsigned long long)(first - start));
    return 0;
}

static int readable(int fd)
{
    struct pollfd p = { .fd = fd, .events = POLLIN };
    while (!stopping) {
        int n = poll(&p, 1, 500);
        if (n > 0)
            return 1;
        if (n < 0 && errno != EINTR)
            return -1;
    }
    return 0;
}

static void converse(struct worker *w, int fd)
{
    struct chat c = {0};
    char prompt[STORY_MAX_PROMPT + 1];
    while (readable(fd) > 0) {
        uint32_t header[2];
        if (story_read(fd, header, sizeof(header)))
            break;
        uint32_t steps = header[0], len = header[1];
        int fatal = 0;
        int32_t status = 0;
        if (len > STORY_MAX_PROMPT) {
            status = -E2BIG;
            fatal = 1;
        } else if (!steps && !len) {
            lt_session_destroy(c.session);
            c = (struct chat){0};
        } else {
            if (story_read(fd, prompt, len))
                break;
            prompt[len] = 0;
            if (!steps || !len || memchr(prompt, 0, len))
                status = -EINVAL;
            else if (steps > w->model->context)
                status = -E2BIG;
            else
                status = -generate(w, &c, fd, prompt, steps, &fatal);
        }
        if (story_write(fd, &status, sizeof(status)) || fatal)
            break;
    }
    lt_session_destroy(c.session);
}

static int serve(struct worker *w, const char *path)
{
    int listener = story_socket(path, 1);
    if (listener < 0)
        return errno;
    int err = 0;
    if (listen(listener, 4))
        err = errno;
    else
        fprintf(stderr, "[STORYD] ready backend=%s context=%u layers=%u\n",
                w->accelerated ? "gpu" : "cpu", w->model->context, w->model->n_layers);
    while (!err) {
        int ready = readable(listener);
        if (ready <= 0) {
            if (ready < 0)
                err = errno;
            break;
        }
        int fd = accept(listener, NULL, NULL);
        if (fd < 0) {
            if (errno != EINTR && errno != ECONNABORTED)
                err = errno;
            continue;
        }
        converse(w, fd);
        close(fd);
    }
    close(listener);
#ifndef STORY_AEGIS
    unlink(path); /* Aegis removes the name itself on close. */
#endif
    return err;
}

int main(int argc, char **argv)
{
    const char *model = "/usr/share/story/model.gguf", *path = STORY_SOCKET;
    struct worker w = {0};
#ifdef STORY_AEGIS
    w.accelerated = 1; /* The dedicated RTX service image. */
#endif
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--gpu"))
            w.accelerated = 1;
        else if (!strcmp(argv[i], "--cpu"))
            w.accelerated = 0;
        else if (!strcmp(argv[i], "--model") && i + 1 < argc)
            model = argv[++i];
        else if (!strcmp(argv[i], "--socket") && i + 1 < argc)
            path = argv[++i];
        else {
            fprintf(stderr, "Usage: storyd [--gpu|--cpu] [--model FILE] [--socket PATH]\n");
            return !strcmp(argv[i], "--help") ? 0 : 2;
        }
    }
    struct sigaction sa = {.sa_handler = stop};
    sigemptyset(&sa.sa_mask);
    if (sigaction(SIGINT, &sa, NULL) || sigaction(SIGTERM, &sa, NULL) ||
        signal(SIGPIPE, SIG_IGN) == SIG_ERR) {
        perror("storyd: signals");
        return 1;
    }
    int err = story_load(&w.model, model);
    if (!err && w.model->arch != LT_QWEN2)
        err = ENOTSUP;
    if (!err && !w.accelerated) {
        w.scores = malloc(w.model->vocab * sizeof(float));
        if (!w.scores)
            err = ENOMEM;
    }
    if (!err)
        err = lc_pool_create(&w.pool, 4, LC_AUTO);
    if (!err)
        err = serve(&w, path);
    int release = story_gpu_destroy(&w.gpu);
    lc_pool_destroy(w.pool);
    free(w.scores);
    story_free(w.model);
    if (err || release) {
        fprintf(stderr, "storyd: %s\n", strerror(err ? err : release));
        return 1;
    }
    fprintf(stderr, "[STORYD] stopped\n");
    return 0;
}
