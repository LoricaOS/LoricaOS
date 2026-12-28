/* Line input for the console setup tools and login. No stdio read-ahead:
 * a piped username, password and confirmation may arrive together. */
#ifndef LORICA_PASSWORD_INPUT_H
#define LORICA_PASSWORD_INPUT_H

#include <errno.h>
#include <stdio.h>
#include <termios.h>
#include <unistd.h>

static inline void wipe_secret(char *buf, size_t len)
{
    volatile char *p = buf;
    while (len--) *p++ = 0;
}

enum input_mode {
    INPUT_PLAIN,   /* editing, no manual echo */
    INPUT_MASKED,  /* editing, print asterisks */
    INPUT_LITERAL  /* login's admin credential, no editing or echo */
};

/* Require a terminator, including at exactly capacity - 1 bytes. Drain
 * invalid lines so a suffix cannot become the next response. */
static inline int read_input_line(int fd, char *buf, int capacity, enum input_mode mode)
{
    int len = 0, invalid = 0;
    char c;
    if (capacity < 1) return -1;
    while (read(fd, &c, 1) == 1) {
        if (c == '\n' || c == '\r') {
            if (invalid) break;
            buf[len] = '\0';
            return len;
        }
        if (mode != INPUT_LITERAL) {
            /* ISIG is disabled during masked input so cancellation goes
             * through terminal restoration, including Ctrl-C and Ctrl-D. */
            if (c == 3 || c == 4 || c == 26 || c == 28) break;
            if (c == '\b' || c == 127) {
                if (!invalid && len > 0) {
                    buf[--len] = '\0';
                    if (mode == INPUT_MASKED && write(1, "\b \b", 3) != 3) break;
                }
                continue;
            }
        }
        if (invalid || c == '\0' || len == capacity - 1) {
            invalid = 1;
            continue;
        }
        buf[len++] = c;
        if (mode == INPUT_MASKED && write(1, "*", 1) != 1) break;
    }
    wipe_secret(buf, capacity);
    return -1;
}

/* Return zero only for an explicit empty response. The caller decides
 * whether that is allowed. A pipe never gets asterisks or erase sequences. */
static inline int install_prompt(const char *prompt, char *buf, int capacity,
                                 enum input_mode mode)
{
    struct termios saved;
    int len = -1;
    int tty = tcgetattr(0, &saved) == 0;
    int mask = tty && mode == INPUT_MASKED;
    if (!tty && errno != ENOTTY) goto out;
    if (mask) {
        struct termios raw = saved;
        raw.c_lflag &= ~(ECHO | ECHONL | ICANON | ISIG);
        raw.c_cc[VMIN] = 1;
        raw.c_cc[VTIME] = 0;
        if (tcsetattr(0, TCSANOW, &raw) < 0) goto out;
    }
    if (fputs(prompt, stdout) != EOF && fflush(stdout) == 0)
        len = read_input_line(0, buf, capacity, mask ? INPUT_MASKED : INPUT_PLAIN);
    if (mask) {
        int rc;
        do { rc = tcsetattr(0, TCSANOW, &saved); } while (rc < 0 && errno == EINTR);
        if (rc < 0) len = -1;
    }
    if (mask || !tty) putchar('\n');
out:
    if (len < 0) {
        if (capacity > 0) wipe_secret(buf, capacity);
        fprintf(stderr, "Input cancelled, incomplete or too long (max %d bytes).\n",
                capacity - 1);
    }
    return len;
}

#endif
