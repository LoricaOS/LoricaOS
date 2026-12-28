#ifndef LANTERN_INTERACTIVE_H
#define LANTERN_INTERACTIVE_H

/* One shared viewport and a small bidirectional sequenced control socket.
 * L_FRAME and successful L_DOCUMENT replies transfer ownership to the
 * shell. L_ACK gives the viewport back to WebKit. */
#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

enum { L_MOVE = 1, L_BUTTON, L_SCROLL, L_KEY, L_GO, L_BACK, L_FORWARD,
       L_RELOAD, L_ACK, L_CLOSE, L_FRAME, L_LOCATION, L_ERROR, L_RESIZE,
       L_SAVE_PAGE, L_DOCUMENT, L_ALIVE };
/* Only the shell can ask the launcher to replace a disconnected view. */
enum { L_RELAUNCH = 75 };
/* L_SAVE_PAGE.x is the navigation seen by the user. L_DOCUMENT.value
 * is a positive byte count or a negative error (no ACK on errors).
 * The shell selects an extension from .x and owns the destination. */
enum { DOC_BINARY, DOC_HTML, DOC_TEXT, DOC_PNG, DOC_JPEG, DOC_PDF, DOC_JSON };
enum { DOC_MISSING = -1, DOC_TOO_LARGE = -2 };
enum { L_SHIFT = 1, L_CTRL = 2, L_ALT = 4 };
enum { L_CAN_BACK = 1, L_CAN_FORWARD = 2, L_LOADING = 4 };
enum { L_WIDTH = 640, L_HEIGHT = 400, L_BYTES = L_WIDTH * L_HEIGHT * 4 };

/* Aegis supports up to 2048 pages per memfd. The active viewport
 * occupies just width * height * 4 bytes at the start of the mapping.
 * L_RESIZE and L_FRAME carry width and height in x/y and the resize
 * generation in value. The initial 640x400 viewport is generation 0. */
enum { L_MAX_WIDTH = 4096, L_MAX_HEIGHT = 4096, L_CAPACITY = 8 * 1024 * 1024 };

static inline int lantern_size(int w, int h)
{
    return w > 0 && h > 0 && w <= L_MAX_WIDTH && h <= L_MAX_HEIGHT &&
           w <= L_CAPACITY / 4 / h;
}

typedef struct {
    int type, x, y, value, down, mods;
    char text[1024];
} lantern_msg;

static inline int lantern_descriptor(const char *name)
{
    const char *s = getenv(name);
    if (!s || *s < '0' || *s > '9') { errno = EINVAL; return -1; }
    char *end;
    long fd = strtol(s, &end, 10);
    if (*end || fd < 3 || fd > INT32_MAX) { errno = EINVAL; return -1; }
    if (fcntl((int)fd, F_SETFD, FD_CLOEXEC)) return -1;
    return (int)fd;
}

static inline int lantern_channel(void)
{
    return lantern_descriptor("LANTERN_CHANNEL");
}

static inline uint32_t *lantern_pixels(int writable)
{
    int fd = lantern_descriptor("LANTERN_PIXELS");
    if (fd < 0) return NULL;
    struct stat st;
    void *p = MAP_FAILED;
    if (!fstat(fd, &st) && st.st_size == L_CAPACITY)
        p = mmap(NULL, L_CAPACITY, PROT_READ | (writable ? PROT_WRITE : 0), MAP_SHARED, fd, 0);
    int saved = errno;
    close(fd);
    errno = saved;
    return p == MAP_FAILED ? NULL : (uint32_t *)p;
}

/* One complete packet, retry later, or a closed channel / protocol error. */
static inline int lantern_send(int fd, const lantern_msg *m)
{
    size_t size = offsetof(lantern_msg, text);
    if (m->type == L_GO || m->type == L_LOCATION || m->type == L_ERROR) {
        const char *end = memchr(m->text, 0, sizeof(m->text));
        if (!end) { errno = EMSGSIZE; return -1; }
        size += (size_t)(end - m->text);
    }
    ssize_t n;
    do n = send(fd, m, size, MSG_NOSIGNAL | MSG_DONTWAIT); while (n < 0 && errno == EINTR);
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return 0;
    return n == (ssize_t)size ? 1 : -1;
}

static inline int lantern_recv(int fd, lantern_msg *m)
{
    ssize_t n;
    do n = recv(fd, m, sizeof(*m), MSG_DONTWAIT); while (n < 0 && errno == EINTR);
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return 0;
    if (n < (ssize_t)offsetof(lantern_msg, text) || n >= (ssize_t)sizeof(*m)) return -1;
    m->text[(size_t)n - offsetof(lantern_msg, text)] = 0;
    return 1;
}

#endif
