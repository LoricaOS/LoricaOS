/* Only for the two-guest test. WPE runs in the Linux control VM. The
 * restricted guestfwd on the LoricaOS VM accepts one fixed request. */
#define _POSIX_C_SOURCE 200809L
#include "../view/frame.h"
#include <arpa/inet.h>
#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#ifdef LIVE_FETCH
int send_live(int fd);
#endif

static int read_exact(int fd, void *output, size_t bytes)
{
    unsigned char *p = output;
    while (bytes) {
        struct pollfd desc = { .fd = fd, .events = POLLIN };
        if (poll(&desc, 1, 90000) <= 0) return -1;
        ssize_t n = read(fd, p, bytes);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return -1;
        bytes -= (size_t)n;
        p += n;
    }
    return 0;
}

static int request(void)
{
    static const char request[] = "LANTERN GET https://example.com/\n";
    struct sockaddr_in addr = { .sin_family=AF_INET, .sin_port=htons(9923) };
    if (!inet_pton(AF_INET, "10.0.2.100", &addr.sin_addr)) return -1;
    int s = -1;
    for (int i=0; i<30; i++) {
        s = socket(AF_INET, SOCK_STREAM, 0);
        if (s < 0) return -1;
        if (!connect(s, (struct sockaddr *)&addr, sizeof(addr))) break;
        close(s);
        s = -1;
        struct timespec delay = {0, 300000000};
        nanosleep(&delay, NULL);
    }
    if (s < 0) return -1;
    int result = -1;
    unsigned char header[16];
    const size_t bytes = 640*400*4;
    unsigned char *frame = malloc(bytes);
    fprintf(stderr, "[LANTERN-QA] requesting Example Domain from Linux WPE guest\n");
    if (frame && write(s, request, sizeof(request)-1) == sizeof(request)-1 &&
#ifdef LIVE_FETCH
        !send_live(s) &&
#endif
        !read_exact(s, header, sizeof(header)) &&
        !memcmp(header, "LANTERN1\x80\x02\x00\x00\x90\x01\x00\x00", 16) &&
        !read_exact(s, frame, bytes))
        result = publish_frame(FRAME_PATH, 640, 400, frame, bytes, 640*4);
    free(frame);
    close(s);
    return result;
}

int main(void)
{
    errno = 0;
    if (request()) {
        perror("[LANTERN-QA] two-guest render failed");
        return 1;
    }
    if (setenv("LANTERN_RELAY", "1", 1)) return 1;
#ifdef LIVE_FETCH
    const char *title = "https://example.com/";
#else
    const char *title = "example.com  (offline copy)";
#endif
    execl("/bin/lantern-shell", "lantern-shell", title, (char *)NULL);
    perror("lantern-shell");
    return 1;
}
