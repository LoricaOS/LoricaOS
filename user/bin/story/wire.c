#include "wire.h"
#include <errno.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

int story_socket(const char *path, int listener)
{
    struct sockaddr_un addr = { .sun_family = AF_UNIX };
    if (!*path || strlen(path) >= sizeof(addr.sun_path)) {
        errno = *path ? ENAMETOOLONG : EINVAL;
        return -1;
    }
    strcpy(addr.sun_path, path);
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0)
        return -1;
    if (listener ? bind(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0
                 : connect(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0)
        return fd;
    int err = errno;
    close(fd);
    errno = err;
    return -1;
}

int story_read(int fd, void *data, size_t len)
{
    unsigned char *p = data;
    while (len) {
        ssize_t n = read(fd, p, len);
        if (n <= 0)
            return n ? errno : ECONNRESET;
        len -= n;
        p += n;
    }
    return 0;
}

int story_write(int fd, const void *data, size_t len)
{
    const unsigned char *p = data;
    while (len) {
        ssize_t n = write(fd, p, len);
        if (n <= 0)
            return n ? errno : EPIPE;
        len -= n;
        p += n;
    }
    return 0;
}

int story_send(int fd, const char *prompt, uint32_t steps)
{
    size_t n = strlen(prompt);
    if (n > STORY_MAX_PROMPT)
        return E2BIG;
    if (!steps != !n)
        return EINVAL;
    uint32_t header[] = {steps, (uint32_t)n};
    int err = story_write(fd, header, sizeof(header));
    return err ? err : story_write(fd, prompt, n);
}

int story_receive(int fd, char piece[STORY_PIECE])
{
    int32_t n;
    int err = story_read(fd, &n, sizeof(n));
    if (err)
        return -err;
    if (n > STORY_PIECE || n < -4095)
        return -EPROTO;
    if (n <= 0)
        return n;
    err = story_read(fd, piece, n);
    return err ? -err : n;
}
