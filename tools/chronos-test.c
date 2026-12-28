/* Run Chronos with no host clock, network or settings I/O. */
#include <arpa/inet.h>
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <setjmp.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

enum scenario {
    ENABLED, MISSING, DISABLED, OPEN_ERROR, READ_ERROR, INVALID, EMPTY,
    NONCE_SHORT, TIMEOUT, WRONG_SOURCE, WRONG_NONCE, DENIED, UNSYNCED,
    BAD_VERSION, TOGGLED_OFF, CLOCK_ERROR, WAIT_DHCP, BEFORE_EPOCH,
    UNIX_EPOCH, ERA_END, HOURLY, LATE_WAKE, MISSED_POLL, NO_MONOTONIC
};
static enum scenario scenario;
enum { FILE_FD = 7, NET_FD = 8 };
static const char *file;
static int online, sent, settings, sets, interrupted;
static int startup_waits;
static int polls;
#define SECOND 1000000000LL
#define HOUR (3600 * SECOND)
static int64_t elapsed_ns;
static char events[512];
static jmp_buf done;
static struct sockaddr_in server;

static int mock_open(const char *path, int flags)
{
    assert(flags == O_RDONLY && !file);
    if (!strcmp(path, "/etc/aegis/ntp")) {
        ++settings;
        if (scenario == MISSING) { errno = ENOENT; return -1; }
        if (scenario == OPEN_ERROR) { errno = EACCES; return -1; }
        file = "on\n";
        if (scenario == DISABLED || (scenario == TOGGLED_OFF && sent)) file = "off\n";
        if (scenario == INVALID) file = "on\nx";
        if (scenario == EMPTY) file = "";
    } else {
        assert(!strcmp(path, "/dev/urandom"));
        file = scenario == NONCE_SHORT ? "123" : "12345678";
    }
    return FILE_FD;
}

static ssize_t mock_read(int fd, void *buf, size_t len)
{
    assert(fd == FILE_FD && file && len);
    if (!interrupted++) { errno = EINTR; return -1; }
    if (scenario == READ_ERROR && !strcmp(file, "\n")) { errno = EIO; return -1; }
    if (!*file) return 0;
    *(char *)buf = *file++;
    return 1;
}

static int mock_close(int fd)
{
    if (fd == NET_FD) {
        assert(online);
        online = 0;
    } else {
        assert(fd == FILE_FD && file);
        file = NULL;
    }
    return 0;
}

static ssize_t mock_send(int fd, const unsigned char *pkt, size_t len,
                         const struct sockaddr *addr)
{
    assert(fd == NET_FD && online && sent == sets);
    assert(!polls || sent < polls);
    assert(len == 48 && pkt[0] == 0x23 && !memcmp(pkt + 40, "12345678", 8));
    memcpy(&server, addr, sizeof server);
    assert(server.sin_port == htons(123) && server.sin_family == AF_INET);
    sent++;
    return 48;
}

static ssize_t mock_receive(int fd, unsigned char *pkt, size_t len,
                            struct sockaddr *addr, socklen_t *alen)
{
    assert(fd == NET_FD && online && sent && len == 48 && *alen == sizeof server);
    if (scenario == TIMEOUT) { errno = ETIMEDOUT; return -1; }
    if (scenario == WRONG_SOURCE) server.sin_port = htons(99);
    memcpy(addr, &server, sizeof server);
    pkt[0] = scenario == BAD_VERSION ? 4 : 0x24;
    pkt[1] = scenario == DENIED ? 0 : scenario == UNSYNCED ? 16 : 2;
    memcpy(pkt + 24, "12345678", 8);
    if (scenario == WRONG_NONCE) pkt[24] ^= 1;
    uint32_t stamp = scenario == BEFORE_EPOCH ? 2208988799U :
                     scenario == UNIX_EPOCH ? 2208988800U :
                     scenario == ERA_END ? UINT32_MAX : 3908988800U;
    uint32_t fraction = scenario == ERA_END ? UINT32_MAX : 0;
    if (polls) {
        elapsed_ns += SECOND / 4;  /* A quarter-second exchange. */
        stamp += elapsed_ns / SECOND;
        /* All simulated times are exact multiples of an eighth second. */
        fraction = (uint32_t)((elapsed_ns % SECOND) / (SECOND / 8)) << 29;
    }
    stamp = htonl(stamp);
    fraction = htonl(fraction);
    memcpy(pkt + 40, &stamp, sizeof stamp);
    memcpy(pkt + 44, &fraction, sizeof fraction);
    return 48;
}

static int mock_gettime(clockid_t id, struct timespec *ts)
{
    assert(id == CLOCK_MONOTONIC);
    if (scenario == NO_MONOTONIC) { errno = EINVAL; return -1; }
    ts->tv_sec = 12345 + elapsed_ns / SECOND;
    ts->tv_nsec = elapsed_ns % SECOND;
    return 0;
}

static int mock_settime(clockid_t id, const struct timespec *ts)
{
    time_t expected = scenario == UNIX_EPOCH ? 0 :
                      scenario == ERA_END ? 2085978495 : 1700000000;
    assert(id == CLOCK_REALTIME && ts->tv_sec == expected + elapsed_ns / SECOND);
    assert(ts->tv_nsec == (scenario == ERA_END ? 999999999 : elapsed_ns % SECOND));
    assert(settings == 2 * sent && sent == sets + 1);
    sets++;
    if (scenario == CLOCK_ERROR) { errno = EPERM; return -1; }
    return 0;
}

/* Interrupt each interval after 25 ms. The next call must finish exactly
 * the remaining time, including the fractional second of a long wait. */
static int mock_nanosleep(const struct timespec *req, struct timespec *rem)
{
    static int64_t interval;
    int64_t requested = req->tv_sec * 1000000000LL + req->tv_nsec;
    if (!interval) {
        interval = requested;
        int64_t left = interval - 25000000;
        if (rem) {
            rem->tv_sec = left / 1000000000;
            rem->tv_nsec = left % 1000000000;
        }
        errno = EINTR;
        return -1;
    }
    assert(requested == interval - 25000000);
    int64_t elapsed = interval;
    interval = 0;
    if (polls) {
        elapsed_ns += elapsed + SECOND / 8;  /* Scheduler jitter. */
        if (scenario == LATE_WAKE && sent == 1) elapsed_ns += HOUR - SECOND;
        if (scenario == MISSED_POLL && sent == 1) elapsed_ns += HOUR;
        if (sent == polls) longjmp(done, 1);
        return 0;
    }
    if (elapsed == 100000000) {
        ++startup_waits;
        return 0;
    }
    assert(elapsed % 1000000000 == 0);
    longjmp(done, (int)(elapsed / 1000000000));
}

#define access(path, flags) (scenario == WAIT_DHCP ? -1 : 0)
#define nanosleep mock_nanosleep
#define open mock_open
#define read mock_read
#define close mock_close
#define socket(domain, type, protocol) (online = 1, NET_FD)
#define setsockopt(fd, level, name, val, len) ((void)(val), 0)
#define sendto(fd, pkt, len, flags, addr, alen) mock_send(fd, pkt, len, addr)
#define recvfrom(fd, pkt, len, flags, addr, alen) mock_receive(fd, pkt, len, addr, alen)
#define clock_gettime mock_gettime
#define clock_settime mock_settime
#define sleep(seconds) ((void)mock_nanosleep(&(struct timespec){seconds, 0}, NULL))
#define fprintf(stream, ...) snprintf(events + strlen(events), sizeof events - strlen(events), __VA_ARGS__)
#define perror(prefix) fprintf(stderr, "%s: %s\n", prefix, strerror(errno))
#define main chronos_main
#include "../user/bin/chronos/main.c"
#undef main

static void run(enum scenario test, int expect_send, const char *message)
{
    scenario = test;
    sent = sets = settings = interrupted = startup_waits = 0;
    polls = 0;
    elapsed_ns = 0;
    events[0] = 0;
    int success = test == ENABLED || test == MISSING || test == WAIT_DHCP ||
                  test == UNIX_EPOCH || test == ERA_END;
    switch (setjmp(done)) {
    case 0: chronos_main(); assert(0);
    case 60: assert(!success); break;
    case 3600: assert(success); break;
    default: assert(0);
    }
    assert(!online && !file && sent == expect_send);
    assert(startup_waits == (test == WAIT_DHCP ? 300 : 0));
    assert(sets == (success || test == CLOCK_ERROR));
    assert((strstr(events, "time synced") != NULL) == success);
    assert(message ? strstr(events, message) != NULL : !events[0]);
}

static void repeat(enum scenario test, int count, int64_t expected_ns)
{
    scenario = test;
    polls = count;
    sent = sets = settings = interrupted = 0;
    elapsed_ns = 0;
    events[0] = 0;
    if (!setjmp(done)) {
        chronos_main();
        assert(0);
    }
    assert(!online && !file && sent == count && sets == count);
    assert(elapsed_ns == expected_ns);
}

int main(void)
{
    run(ENABLED, 1, "time synced: 2023-11-14 22:13:20 UTC");
    run(WAIT_DHCP, 1, "time synced");
    run(BEFORE_EPOCH, 1, "invalid NTP timestamp");
    run(UNIX_EPOCH, 1, "time synced: 1970-01-01 00:00:00 UTC");
    run(ERA_END, 1, "time synced: 2036-02-07 06:28:15 UTC");
    run(MISSING, 1, "time synced");
    run(DISABLED, 0, NULL);
    run(OPEN_ERROR, 0, "open /etc/aegis/ntp");
    run(READ_ERROR, 0, "read /etc/aegis/ntp");
    run(INVALID, 0, "invalid /etc/aegis/ntp");
    run(EMPTY, 0, "invalid /etc/aegis/ntp");
    run(NONCE_SHORT, 0, "/dev/urandom");
    run(TIMEOUT, 1, "recvfrom");
    run(WRONG_SOURCE, 1, "unexpected source");
    run(WRONG_NONCE, 1, "failed validation");
    run(DENIED, 1, "failed validation");
    run(UNSYNCED, 1, "failed validation");
    run(BAD_VERSION, 1, "failed validation");
    run(TOGGLED_OFF, 1, NULL);
    run(CLOCK_ERROR, 1, "clock_settime");
    /* Only the last wake's jitter remains after a month of hourly polls. */
    repeat(HOURLY, 720, 720 * HOUR + SECOND / 8);
    /* Waking just before or after the next deadline must not cause a burst. */
    repeat(LATE_WAKE, 2, 3 * HOUR - SECOND / 2);
    repeat(MISSED_POLL, 2, 3 * HOUR + SECOND / 2);
    repeat(NO_MONOTONIC, 2, 2 * (HOUR + SECOND / 4 + SECOND / 8));
    puts("chronos: PASS");
}
