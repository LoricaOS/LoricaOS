/* poll-test — userspace concurrent-pollers regression test.
 *
 * Modes:
 *   poll-test server <path>    : create AF_UNIX server, accept 2 clients,
 *                                write "A" to client #1, "B" to client #2,
 *                                sleep 2s, exit 0
 *   poll-test client <path>    : connect, poll for 1 byte (10s timeout),
 *                                read it, print "[POLL-TEST] got: <c>", exit 0
 *   poll-test all <path>       : fork server + 2 clients, check all exits.
 *   poll-test pipes            : two independent pollers on inherited pipes.
 *                                The live guest needs no named listener.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <poll.h>
#include <time.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <sys/types.h>
#include <errno.h>

static int connect_to(const char *path) {
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, path, sizeof(addr.sun_path) - 1);

    /* Retry up to ~5s while server is still binding. */
    for (int i = 0; i < 100; i++) {
        if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0)
            return fd;
        if (errno != ECONNREFUSED && errno != ENOENT) {
            close(fd);
            return -1;
        }
        struct timespec ts = { 0, 50 * 1000 * 1000 };  /* 50 ms */
        nanosleep(&ts, NULL);
    }
    close(fd);
    return -1;
}

static int readable(int fd) {
    struct pollfd pfd = { .fd = fd, .events = POLLIN };
    int r = poll(&pfd, 1, 10000);
    if (r != 1 || !(pfd.revents & POLLIN)) {
        dprintf(2, "[POLL-TEST] poll r=%d revents=0x%x\n", r, pfd.revents);
        return 0;
    }
    return 1;
}

static int receive(int fd, char expected) {
    if (!readable(fd)) return 1;
    char c;
    if (read(fd, &c, 1) != 1 || (expected && c != expected)) {
        dprintf(2, "[POLL-TEST] unexpected read\n");
        return 1;
    }
    return dprintf(1, "[POLL-TEST] got: %c\n", c) < 0;
}

static int child_failed(pid_t pid) {
    if (pid < 0) return 1;
    int status;
    pid_t result;
    do { result = waitpid(pid, &status, 0); } while (result < 0 && errno == EINTR);
    if (result != pid || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        dprintf(2, "[POLL-TEST] child %d failed: status=%d\n", pid, result == pid ? status : -1);
        return 1;
    }
    return 0;
}

static int poll_pipes(const char *self) {
    int data[2][2], ready[2];
    if (pipe(data[0]) || pipe(data[1]) || pipe(ready)) {
        perror("[POLL-TEST] pipe");
        return 1;
    }
    pid_t child[2];
    for (int i = 0; i < 2; i++) {
        child[i] = fork();
        if (child[i] < 0) perror("[POLL-TEST] fork");
        if (child[i] == 0) {
            /* As in a shell pipeline, install descriptors before exec and
             * let the new process perform all reads and writes. */
            if (dup2(data[i][0], 0) < 0) _exit(125);
            close(ready[0]);
            close(data[0][0]);
            close(data[1][0]);
            close(data[0][1]);
            close(data[1][1]);
            if (dup2(ready[1], 3) < 0) _exit(125);
            close(ready[1]);
            execl(self, self, "reader", i ? "B" : "A", (char *)NULL);
            _exit(127);
        }
    }
    close(ready[1]);
    /* Wait for both children to start, then give them time to enter poll.
     * Keep the writers open until both exit so a hangup cannot wake them. */
    char byte;
    int failed = read(ready[0], &byte, 1) != 1 || read(ready[0], &byte, 1) != 1;
    if (failed) dprintf(2, "[POLL-TEST] readers not ready\n");
    close(ready[0]);
    struct timespec settle = { 0, 100 * 1000 * 1000 };
    nanosleep(&settle, NULL);
    failed |= write(data[0][1], "A", 1) != 1;
    failed |= write(data[1][1], "B", 1) != 1;
    failed |= child_failed(child[0]);
    failed |= child_failed(child[1]);
    return failed;
}

int main(int argc, char **argv) {
    const char *self = argv[0][0] == '/' ? argv[0] : "/bin/poll-test";
    if (argc == 2 && strcmp(argv[1], "pipes") == 0) return poll_pipes(self);
    if (argc == 3 && strcmp(argv[1], "reader") == 0) {
        if (write(3, "R", 1) != 1) { perror("[POLL-TEST] ready"); return 1; }
        close(3);
        return receive(0, argv[2][0]);
    }
    if (argc < 3) {
        dprintf(2, "usage: poll-test pipes | {server|client|all} <path>\n");
        return 2;
    }
    const char *mode = argv[1];
    const char *path = argv[2];

    if (strcmp(mode, "server") == 0) {
        int sfd = socket(AF_UNIX, SOCK_STREAM, 0);
        if (sfd < 0) { dprintf(2, "[POLL-TEST] socket: %d\n", errno); return 1; }
        struct sockaddr_un a;
        memset(&a, 0, sizeof(a));
        a.sun_family = AF_UNIX;
        strncpy(a.sun_path, path, sizeof(a.sun_path) - 1);
        unlink(path);
        if (bind(sfd, (struct sockaddr *)&a, sizeof(a)) < 0) {
            dprintf(2, "[POLL-TEST] bind: %d\n", errno); return 1;
        }
        if (listen(sfd, 4) < 0) {
            dprintf(2, "[POLL-TEST] listen: %d\n", errno); return 1;
        }
        dprintf(1, "[POLL-TEST] server ready\n");
        /* A client that failed to fork or exec must not strand the server. */
        if (!readable(sfd)) return 1;
        int c1 = accept(sfd, NULL, NULL);
        if (c1 < 0 || !readable(sfd)) return 1;
        int c2 = accept(sfd, NULL, NULL);
        if (c2 < 0) {
            dprintf(2, "[POLL-TEST] accept failed: c1=%d c2=%d errno=%d\n",
                    c1, c2, errno);
            return 1;
        }
        dprintf(1, "[POLL-TEST] both accepted\n");
        if (write(c1, "A", 1) != 1 || write(c2, "B", 1) != 1) return 1;
        sleep(2);
        return 0;
    }

    if (strcmp(mode, "all") == 0) {
        pid_t srv = fork();
        if (srv < 0) { dprintf(2, "[POLL-TEST] fork srv: %d\n", errno); return 1; }
        if (srv == 0) {
            char *args[] = { (char *)self, "server", (char *)path, NULL };
            execv(self, args);
            dprintf(2, "[POLL-TEST] execv server failed: %d\n", errno);
            _exit(1);
        }

        /* Give the server a moment to bind/listen before clients connect.
         * connect_to retries on ECONNREFUSED so this is belt-and-suspenders. */
        struct timespec ts = { 1, 0 };
        nanosleep(&ts, NULL);

        pid_t c1 = fork();
        if (c1 == 0) {
            char *args[] = { (char *)self, "client", (char *)path, NULL };
            execv(self, args);
            _exit(1);
        }
        pid_t c2 = fork();
        if (c2 == 0) {
            char *args[] = { (char *)self, "client", (char *)path, NULL };
            execv(self, args);
            _exit(1);
        }

        int failed = child_failed(c1);
        failed |= child_failed(c2);
        failed |= child_failed(srv);
        return failed;
    }

    if (strcmp(mode, "client") == 0) {
        int fd = connect_to(path);
        if (fd < 0) { dprintf(1, "[POLL-TEST] connect failed\n"); return 1; }
        return receive(fd, 0);
    }

    return 2;
}
