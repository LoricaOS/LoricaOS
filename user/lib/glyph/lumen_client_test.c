#include "lumen_client.h"
#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

/* Read the Lumen 1.3.1 wire layout independently of the client's structs. */
static void *serve_panel(void *arg)
{
    int fd = *(int *)arg;
    uint32_t hdr[2];
    uint16_t req[4];
    assert(lumen_read_full(fd, hdr, sizeof hdr) == 0);
    assert(hdr[0] == 5 && hdr[1] == sizeof req);  /* CREATE_PANEL */
    assert(lumen_read_full(fd, req, sizeof req) == 0);
    assert(req[0] == 320 && req[1] == 48);
    assert(req[2] == 0 && req[3] == 0);  /* bottom anchor and padding */

    /* Return the panel position and a shared pixel buffer via SCM_RIGHTS. */
    FILE *pixels = tmpfile();
    assert(pixels);
    int buffer = fileno(pixels);
    assert(ftruncate(buffer, 320 * 48 * 4) == 0);
    uint32_t reply[] = {0, 24, 0, 7, 320, 48, 240, 542};
    struct iovec iov = {reply, sizeof reply};
    _Alignas(struct cmsghdr) char control[CMSG_SPACE(sizeof(int))] = {0};
    struct msghdr msg = {
        .msg_iov = &iov, .msg_iovlen = 1,
        .msg_control = control, .msg_controllen = sizeof control,
    };
    struct cmsghdr *cmsg = CMSG_FIRSTHDR(&msg);
    cmsg->cmsg_level = SOL_SOCKET;
    cmsg->cmsg_type = SCM_RIGHTS;
    cmsg->cmsg_len = CMSG_LEN(sizeof(int));
    memcpy(CMSG_DATA(cmsg), &buffer, sizeof buffer);
    assert(sendmsg(fd, &msg, 0) == (ssize_t)sizeof reply);

    uint32_t frame[3], pixel;
    assert(lumen_read_full(fd, frame, sizeof frame) == 0);
    assert(frame[0] == 2 && frame[1] == 4 && frame[2] == 7);  /* DAMAGE */
    assert(pread(buffer, &pixel, sizeof pixel, 0) == sizeof pixel);
    assert(pixel == 0x123456);
    assert(lumen_read_full(fd, frame, sizeof frame) == 0);
    assert(frame[0] == 4 && frame[1] == 4 && frame[2] == 7);  /* DESTROY */
    fclose(pixels);
    return NULL;
}

int main(void)
{
    int fd[2];
    pthread_t server;
    alarm(10);
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, fd) == 0);
    assert(pthread_create(&server, NULL, serve_panel, &fd[1]) == 0);
    lumen_window_t *panel = lumen_panel_create(fd[0], 320, 48);
    assert(panel && panel->id == 7 && panel->w == 320 && panel->h == 48);
    assert(panel->x == 240 && panel->y == 542);
    *(uint32_t *)panel->backbuf = 0x123456;
    lumen_window_present(panel);
    lumen_window_destroy(panel);
    assert(pthread_join(server, NULL) == 0);
    close(fd[0]);
    close(fd[1]);
    puts("Glyph Lumen panel exchange: PASS");
    return 0;
}
