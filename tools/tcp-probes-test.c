/* Run both TCP probes with scripted transfers and no external connections. */
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define syscall(nr, op, a, b, c) ((void)(a), (void)(b), (void)(c), -1L)
#include "../user/lib/aegis_netcfg.h"
#undef syscall
#include "../user/lib/boot_cmdline.h"

enum scenario { OK, FRAGMENTED, SEND_ZERO, SEND_ERROR, RECV_ERROR };
enum { SOCK = 7, CONSOLE = 8 };
static enum scenario scenario;
static int sends, reads, closes;
static const char *response;
static char request[256], events[512];
static size_t sent, remaining;

static ssize_t mock_send(int fd, const void *buf, size_t len, int flags)
{
    assert(fd == SOCK && ++sends < 64 && len && sent + len < sizeof request);
    assert(flags == MSG_NOSIGNAL);
    if (scenario == FRAGMENTED && sends == 2) { errno = EINTR; return -1; }
    if (scenario == SEND_ZERO && sends > 1) return 0;
    if (scenario == SEND_ERROR && sends > 1) { errno = EPIPE; return -1; }
    if ((scenario == FRAGMENTED || scenario == SEND_ZERO || scenario == SEND_ERROR)
        && len > 5) len = 5;
    memcpy(request + sent, buf, len);
    sent += len;
    request[sent] = '\0';
    return (ssize_t)len;
}

static ssize_t mock_recv(int fd, void *buf, size_t len, int flags)
{
    assert(fd == SOCK && ++reads < 512 && len && !flags);
    if (scenario == FRAGMENTED && (reads == 1 || reads == 10)) {
        errno = EINTR;
        return -1;
    }
    size_t n = remaining;
    if (!n && scenario == RECV_ERROR) { errno = ECONNRESET; return -1; }
    if (scenario == FRAGMENTED && n) n = 1;
    if (n > len) n = len;
    memcpy(buf, response, n);
    response += n;
    remaining -= n;
    return (ssize_t)n;
}

static ssize_t mock_write(int fd, const void *buf, size_t len)
{
    size_t used = strlen(events);
    assert(fd == CONSOLE && used + len < sizeof events);
    memcpy(events + used, buf, len);
    events[used + len] = '\0';
    return (ssize_t)len;
}

static int mock_close(int fd)
{
    assert(fd == SOCK && ++closes == 1);
    return 0;
}

#define netcfg_wait_ip(info) ((info)->ip = htonl(0x0a000001), (void)(info), 0)
#define boot_has_token(token) 1
#define open(path, flags) CONSOLE
#define socket(domain, type, protocol) SOCK
#define connect(fd, addr, len) ((void)(addr), 0)
#define send mock_send
#define recv mock_recv
#define close mock_close
#define write mock_write
#define dprintf(fd, ...) snprintf(events + strlen(events), sizeof events - strlen(events), __VA_ARGS__)
#define main dltest_main
#include "../user/bin/dltest/main.c"
#undef main
#define main nettest_main
#include "../user/bin/nettest/main.c"
#undef main

static void run_bytes(int (*probe)(void), enum scenario test, const char *reply, size_t size, int ok)
{
    scenario = test;
    response = reply;
    remaining = size;
    sent = sends = reads = closes = 0;
    events[0] = '\0';
    int result = probe();
    assert(result == !ok && closes == 1);
    if (probe == dltest_main) {
        assert(!!strstr(events, "[DLTEST] DONE") == ok);
        assert(!!strstr(events, "[DLTEST] bytes=") == ok);
    }
    if (test == SEND_ZERO || test == SEND_ERROR) {
        assert(sent == 5 && !reads);
    } else {
        const char *expected = probe == dltest_main
            ? "GET /ttest.bin HTTP/1.0\r\nHost: herald.byexec.com\r\n"
              "User-Agent: LoricaOS/dltest\r\nConnection: close\r\n\r\n"
            : "GET / HTTP/1.0\r\nHost: 1.1.1.1\r\n"
              "User-Agent: LoricaOS/nettest\r\nConnection: close\r\n\r\n";
        assert(!strcmp(request, expected));
    }
}

static void run(int (*probe)(void), enum scenario test, const char *reply, int ok)
{
    run_bytes(probe, test, reply, strlen(reply), ok);
}

int main(void)
{
    /* A reset after some data is not EOF. A premature EOF isn't success either. */
    run(dltest_main, RECV_ERROR, "HTTP/1.0 200 OK\r\n\r\nhel", 0);
    run(dltest_main, OK, "HTTP/1.0 200 OK\r\nContent-Length: 5\r\n\r\nhel", 0);
    run(dltest_main, OK, "HTTP/1.0 200 OK\r\nContent-Length: 1\r\n\r\nhello", 0);
    run(dltest_main, OK, "HTTP/1.0 200 OK\r\n\r", 0);
    run(dltest_main, OK, "HTTP/1.0 200 OK\r\n\r\n", 0);
    run(dltest_main, OK, "HTTP/1.0 404 Not Found\r\n\r\nerror", 0);
    run(dltest_main, OK, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n\r\n", 0);
    run(dltest_main, OK, "HTTP/1.1 200 OK\r\nContent-Length: 18446744073709551617\r\n\r\nx", 0);
    run(dltest_main, OK, "HTTP/1.1 200 OK\r\nContent-Length: 1x\r\n\r\nx", 0);
    run(dltest_main, OK, "HTTP/1.1 200 OK\r\nContent-Length: 5\r\nContent-Length: 1\r\n\r\nx", 0);
    run(dltest_main, OK, "HTTP/1.0 200 OK\r\n\r\nhello", 1);
    assert(strstr(events, "bytes=5 ") && strstr(events, "fnv=0xa430d84680aabd0b"));
    /* Exercise embedded zeros, high bytes and the 16 KiB receive boundary. */
    static char binary[32768 + 128] = "HTTP/1.0 200 OK\r\nContent-Length: 32768\r\n\r\n";
    size_t start = strlen(binary);
    for (int i = 0; i < 32768; i++) binary[start + i] = (char)i;
    run_bytes(dltest_main, OK, binary, start + 32768, 1);
    assert(strstr(events, "bytes=32768 ") && strstr(events, "fnv=0xff235a2901aba325"));
    run(nettest_main, RECV_ERROR, "", 0);
    run(nettest_main, RECV_ERROR, "HTTP/", 0);
    run(nettest_main, OK, "HTTP/1.1 invalid\r\n\r\n", 0);
    run(nettest_main, OK, "HTTP/1.1 2000 Bad status\r\n\r\n", 0);
    run(nettest_main, OK, "HTTP/1.1 301 Moved Permanently\r\n\r\n", 1);
    for (int i = 0; i < 2; i++) {
        int (*probe)(void) = i ? nettest_main : dltest_main;
        run(probe, OK, "", 0);
        run(probe, SEND_ZERO, "", 0);
        run(probe, SEND_ERROR, "", 0);
        run(probe, FRAGMENTED, "HTTP/1.1 200 OK\r\ncOnTeNt-LeNgTh:\t5\r\n\r\nhello", 1);
        if (!i) assert(strstr(events, "bytes=5 ") && strstr(events, "fnv=0xa430d84680aabd0b"));
        else assert(strstr(events, "HTTP/1.1 200 OK"));
    }
    puts("TCP probes: PASS");
}
