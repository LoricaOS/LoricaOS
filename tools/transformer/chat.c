/* No model, reference file or GPU access here. Exercise the actual daemon
 * started separately by Vigil. Expected text comes from full-prefix FP64. */
#define _POSIX_C_SOURCE 200809L
#include "wire.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define CHECK(test) do { if (!(test)) { \
    fprintf(stderr, "[STORY] FAIL line=%d %s errno=%d\n", __LINE__, #test, errno); \
    exit(1); \
} } while (0)

static int connect_daemon(void)
{
    for (unsigned i = 0; i < 600; i++) {
        int fd = story_socket(STORY_SOCKET, 0);
        if (fd >= 0)
            return fd;
        CHECK(errno == ECONNREFUSED || errno == ENOENT);
        struct timespec pause = {0, 100000000};
        nanosleep(&pause, NULL);
    }
    CHECK(0);
    return -1;
}

static void ask(int fd, const char *label, const char *prompt, unsigned budget, const char *expected)
{
    char piece[STORY_PIECE];
    CHECK(!story_send(fd, prompt, budget));
    size_t consumed = 0;
    int n;
    while ((n = story_receive(fd, piece)) > 0) {
        CHECK(consumed + n <= strlen(expected));
        CHECK(!memcmp(expected + consumed, piece, n));
        consumed += n;
    }
    CHECK(!n && consumed == strlen(expected));
    fprintf(stderr, "[CHAT] %s reply=%s\n", label, expected);
}

/* Reconnect through the shipped shell client, using its line mode. The
 * first question must have no earlier history, then start a new chat. */
static void cli(const char *remember, const char *recall, const char *fresh)
{
    int in[2], out[2];
    CHECK(!pipe(in) && !pipe(out));
    pid_t child = fork();
    CHECK(child >= 0);
    if (!child) {
        if (dup2(in[0], STDIN_FILENO) < 0 || dup2(out[1], STDOUT_FILENO) < 0)
            _exit(126);
        close(in[0]);
        close(in[1]);
        close(out[0]);
        close(out[1]);
        char *argv[] = {"story", "--connect", "--steps", "6", NULL};
        execv("/bin/story", argv);
        _exit(127);
    }
    close(in[0]);
    close(out[1]);
    CHECK(dprintf(in[1], "%s\n/reset\r\n%s\n%s\n/quit\r\nignored\n", recall, remember, recall) > 0);
    CHECK(!close(in[1]));
    char expected[32], transcript[32] = {0};
    int n = snprintf(expected, sizeof(expected), "%s\nOK\nmango\n", fresh);
    CHECK(n > 0 && (size_t)n < sizeof(expected));
    CHECK(!story_read(out[0], transcript, n));
    CHECK(!strcmp(transcript, expected));
    char extra;
    CHECK(read(out[0], &extra, 1) == 0);
    CHECK(!close(out[0]));
    int status;
    CHECK(waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status));
    fprintf(stderr, "[CHAT] cli replies=%s,OK,mango\n", fresh);
}

int main(void)
{
    const char *remember = "Remember the word mango. Reply only OK.";
    const char *recall = "Which word did I ask you to remember? Reply with just the word.";
    char piece[STORY_PIECE];
    /* The two pinned models give different context-free answers. */
    struct stat sb;
    CHECK(!stat("/usr/share/story/model.gguf", &sb));
    CHECK(sb.st_size == 1066227232 || sb.st_size == 428730208);
    const char *fresh = sb.st_size == 1066227232 ? "word" : "memory";
    int fd = connect_daemon();
    ask(fd, "first", remember, 6, "OK");
    CHECK(!story_send(fd, recall, 8192));
    CHECK(story_receive(fd, piece) == -E2BIG);
    ask(fd, "recall", recall, 6, "mango");
    ask(fd, "reset", "", 0, "");
    ask(fd, "fresh", recall, 6, fresh);
    ask(fd, "reset", "", 0, "");
    /* Consume a reply that ran out of tokens before IM_END. */
    ask(fd, "limited", remember, 1, "OK");
    ask(fd, "after-limit", recall, 6, "mango");
    CHECK(!close(fd));
    cli(remember, recall, fresh);
    fprintf(stderr, "[STORY] PASS\n");
    return 0;
}
