/* Run both front-ends with fake sockets, signals and child processes only. */
#include <arpa/inet.h>
#include <assert.h>
#include <errno.h>
#include <setjmp.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

enum scenario {
    OK, EMPTY, READ_ERROR, WRITE_ERROR, WRITE_ZERO, CLOSE_ERROR,
    REAPER_ERROR, FORK_ERROR, RESET_ERROR, DUP_STDIN, DUP_STDOUT, EXEC_ERROR,
    KEY_FORK_ERROR, KEY_EXEC_ERROR, KEY_WAIT_ERROR
};
static enum scenario scenario;
static int accepts, reads, writes, closes, forks, dups, execs, reaps;
static char events[1024], reply[256];
static size_t sent;
static jmp_buf child;
enum { LISTENER = 8, CLIENT = 9 };

static int mock_accept(int fd)
{
    assert(fd == LISTENER);
    switch (++accepts) {
    case 1: errno = EINTR; return -1;
    case 2: errno = ECONNABORTED; return -1;
    case 3: return CLIENT;
    case 4: errno = EBADF; return -1; /* Stop the loop after one client. */
    default: assert(0);
    }
}

static int mock_close(int fd)
{
    if (fd == LISTENER) return 0;
    assert(fd == CLIENT && ++closes == 1);
    return scenario == CLOSE_ERROR ? -1 : 0;
}

static ssize_t mock_read(int fd, void *buf, size_t len)
{
    const char request[] = "GET / HTTP/1.0\r\n\r\n";
    assert(fd == CLIENT && len >= sizeof request);
    if (++reads == 1) { errno = EINTR; return -1; }
    assert(reads == 2);
    if (scenario == EMPTY) return 0;
    if (scenario == READ_ERROR) { errno = EIO; return -1; }
    memcpy(buf, request, sizeof request);
    return sizeof request - 1;
}

static ssize_t mock_write(int fd, const void *buf, size_t len)
{
    if (fd == 1 || fd == 2) {
        size_t used = strlen(events);
        assert(used + len < sizeof events);
        memcpy(events + used, buf, len);
        events[used + len] = 0;
        return (ssize_t)len;
    }
    assert(fd == CLIENT && ++writes < 40);
    if (writes == 2) { errno = EINTR; return -1; }
    if (writes > 2 && scenario == WRITE_ZERO) return 0;
    if (writes > 2 && scenario == WRITE_ERROR) { errno = EPIPE; return -1; }
    if (len > 7) len = 7;
    assert(sent + len < sizeof reply);
    memcpy(reply + sent, buf, len);
    sent += len;
    return (ssize_t)len;
}

static pid_t mock_fork(void)
{
    if (++forks == 1) return scenario == KEY_FORK_ERROR ? -1 : 42;
    assert(forks == 2);
    return scenario == FORK_ERROR ? -1 : 0;
}

static pid_t mock_waitpid(pid_t pid, int *st, int flags)
{
    if (pid == 42) {
        if (scenario == KEY_WAIT_ERROR) { errno = ECHILD; return -1; }
        *st = scenario == KEY_EXEC_ERROR ? 127 << 8 : 0;
        return pid;
    }
    assert(pid == -1 && flags == WNOHANG);
    if (++reaps == 1) { errno = EINTR; return -1; }
    if (reaps == 2) return 43;
    errno = ECHILD;
    return -1;
}

static int mock_dup2(int from, int to)
{
    assert(from == CLIENT && to == dups++);
    return (to == 0 && scenario == DUP_STDIN) ||
           (to == 1 && scenario == DUP_STDOUT) ? -1 : to;
}

static int mock_execve(const char *path)
{
    assert(!strcmp(path, "/bin/tinysshd") && dups == 2 && closes == 1);
    execs++;
    if (scenario == EXEC_ERROR) return -1;
    longjmp(child, 1);
}

#define socket(domain, type, protocol) LISTENER
#define setsockopt(fd, level, name, val, len) ((void)(val), 0)
#define bind(fd, addr, len) ((void)(addr), 0)
#define listen(fd, backlog) 0
#define accept(fd, addr, len) mock_accept(fd)
#define sleep(seconds) ((void)0)
#define read mock_read
#define write mock_write
#define close mock_close
#define signal(sig, fn) (scenario == RESET_ERROR ? SIG_ERR : SIG_DFL)
#define sigaction(sig, act, old) (scenario == REAPER_ERROR ? -1 : 0)
#define umask(mask) ((void)0)
#define fork mock_fork
#define waitpid mock_waitpid
#define dup2 mock_dup2
#define execve(path, argv, envp) ((void)(argv), mock_execve(path))
#define _exit(status) longjmp(child, status)
#define main httpd_main
#define log_str httpd_log
#include "../user/bin/httpd/main.c"
#undef log_str
#undef main
#define main sshd_main
#include "../user/bin/sshd/main.c"
#undef main

static void reset(enum scenario test)
{
    scenario = test;
    accepts = reads = writes = closes = forks = dups = execs = reaps = 0;
    sent = g_children = 0;
    events[0] = 0;
}

static void test_http(void)
{
    reset(OK);
    assert(httpd_main() == 1 && accepts == 4 && closes == 1);
    assert(sent == sizeof RESPONSE - 1 && !memcmp(reply, RESPONSE, sent));
    assert(strstr(events, "write done") && strstr(events, "accept failed"));
    for (int i = EMPTY; i <= WRITE_ZERO; i++) {
        reset(i);
        assert(httpd_main() == 1 && accepts == 4 && closes == 1);
        assert(!strstr(events, "write done"));
        if (i == EMPTY || i == READ_ERROR) {
            assert(!writes && !strstr(events, "read done"));
            assert(strstr(events, i == EMPTY ? "empty request" : "read failed"));
        } else {
            assert(sent == 7 && strstr(events, "write failed"));
        }
    }
    reset(CLOSE_ERROR);
    assert(httpd_main() == 1 && strstr(events, "close failed"));
    assert(!strstr(events, "httpd: closed"));
    reset(RESET_ERROR);
    assert(httpd_main() == 1 && !strstr(events, "listening"));
}

static void test_ssh_child(enum scenario test)
{
    reset(test);
    switch (setjmp(child)) {
    case 0:
        sshd_main();
        assert(0);
    case 1: /* Successful exec. */
        assert(test == OK && execs == 1);
        break;
    case 127:
        assert(test != OK);
        if (test == EXEC_ERROR)
            assert(execs == 1 && strstr(events, "exec /bin/tinysshd failed"));
        else
            assert(!execs && strstr(events, "handler setup failed"));
        break;
    default:
        assert(0);
    }
    assert(strstr(events, "[SSHD] listening on :22"));
    assert(strstr(events, "SSH sessions unavailable"));
}

int main(void)
{
    test_http();
    for (int i = KEY_FORK_ERROR; i <= KEY_WAIT_ERROR; i++) {
        reset(i);
        assert(sshd_main() == 1 && !accepts && !strstr(events, "listening"));
        assert(strstr(events, "host key setup"));
    }
    reset(REAPER_ERROR);
    assert(sshd_main() == 1 && !accepts && !strstr(events, "listening"));
    assert(strstr(events, "SIGCHLD setup failed"));

    reset(FORK_ERROR);
    assert(sshd_main() == 1 && accepts == 4 && closes == 1 && !g_children);
    assert(strstr(events, "handler fork failed") && strstr(events, "accept failed"));

    test_ssh_child(OK);
    test_ssh_child(RESET_ERROR);
    test_ssh_child(DUP_STDIN);
    test_ssh_child(DUP_STDOUT);
    test_ssh_child(CLOSE_ERROR);
    test_ssh_child(EXEC_ERROR);

    g_children = 2;
    errno = EIO;
    sigchld_handler(SIGCHLD);
    assert(errno == EIO && reaps == 3 && g_children == 1);
    puts("socket services: PASS");
}
