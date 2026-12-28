#ifndef LORICA_BOOT_CMDLINE_H
#define LORICA_BOOT_CMDLINE_H

#include <fcntl.h>
#include <string.h>
#include <unistd.h>

/* Aegis exports up to 255 characters and a trailing newline. */
#define BOOT_CMDLINE_SIZE 512

/* A flag or key=value must occupy one whole whitespace-delimited token. */
static inline int cmdline_has_token(const char *line, const char *token)
{
    const char *space = " \t\n\r\v\f";
    size_t len = strlen(token);
    if (!len) return 0;
    while (*line) {
        line += strspn(line, space);
        size_t n = strcspn(line, space);
        if (n == len && !memcmp(line, token, len)) return 1;
        line += n;
    }
    return 0;
}

/* Never interpret the end of a short or truncated read as a token boundary.
 * An unreadable or oversized command line enables no optional flags. */
static inline void read_boot_cmdline(char line[static BOOT_CMDLINE_SIZE])
{
    int fd = open("/proc/cmdline", O_RDONLY);
    size_t used = 0;
    if (fd >= 0) {
        while (used < BOOT_CMDLINE_SIZE) {
            ssize_t n = read(fd, line + used, BOOT_CMDLINE_SIZE - used);
            if (n < 0) { used = 0; break; }
            if (!n) break;
            used += (size_t)n;
        }
        close(fd);
    }
    line[used < BOOT_CMDLINE_SIZE ? used : 0] = '\0';
}

/* One-off checks in diagnostics and recovery. Vigil reads once for all gates. */
static inline int boot_has_token(const char *token)
{
    char line[BOOT_CMDLINE_SIZE];
    read_boot_cmdline(line);
    return cmdline_has_token(line, token);
}

#endif
