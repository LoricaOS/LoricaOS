#ifndef LORICA_TCP_PROBE_H
#define LORICA_TCP_PROBE_H

#include <errno.h>
#include <string.h>
#include <sys/socket.h>

/* Both probes use blocking TCP sockets. Only retry interrupted calls and
 * advance past exactly the bytes the socket accepted. */
static inline int tcp_send_all(int fd, const char *data, size_t len)
{
    while (len) {
        ssize_t n = send(fd, data, len, MSG_NOSIGNAL);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) {
            if (!n) errno = EIO;
            return -1;
        }
        data += n;
        len -= (size_t)n;
    }
    return 0;
}

static inline ssize_t tcp_recv(int fd, void *data, size_t len)
{
    ssize_t n;
    do n = recv(fd, data, len, 0); while (n < 0 && errno == EINTR);
    return n;
}

/* nettest accepts a redirect as a response. dltest needs the file itself. */
static inline int probe_http_status(const char *line)
{
    size_t len = strcspn(line, "\r\n");
    if (len < 12 || line[len] != '\r' || line[len + 1] != '\n') return 0;
    if (strncmp(line, "HTTP/1.0 ", 9) && strncmp(line, "HTTP/1.1 ", 9)) return 0;
    if (line[9] < '1' || line[9] > '5' || strspn(line + 9, "0123456789") != 3 ||
        (len > 12 && line[12] != ' ')) return 0;
    return (line[9] - '0') * 100 + (line[10] - '0') * 10 + line[11] - '0';
}

#endif
