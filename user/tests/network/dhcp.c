/* Offline DHCP service fixture: no host sockets, syscalls, config files or
 * sleeps. Compile this translation unit alone (production main.c is included).
 * cc -std=gnu11 -Wall -Wextra -Werror dhcp.c -o "$tmp/dhcp" && "$tmp/dhcp" */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <assert.h>
#include <errno.h>
#include <poll.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static long fixture_syscall(long, ...);
static int fixture_socket(int, int, int);
static int fixture_setsockopt(int, int, int, const void *, socklen_t);
static int fixture_bind(int, const struct sockaddr *, socklen_t);
static ssize_t fixture_sendto(int, const void *, size_t, int, const struct sockaddr *, socklen_t);
static ssize_t fixture_recvfrom(int, void *, size_t, int, struct sockaddr *, socklen_t *);
static int fixture_poll(struct pollfd *, nfds_t, int);
static int fixture_clock(clockid_t, struct timespec *);
static int fixture_sleep(const struct timespec *, struct timespec *);
static int fixture_mkstemp(char *);
static int fixture_fchmod(int, mode_t);
static int fixture_sync(int);
static ssize_t fixture_write(int, const void *, size_t);
static int fixture_close(int);
static int fixture_rename(const char *, const char *);
static int fixture_unlink(const char *);
static int fixture_log(int, const char *, ...);

#define syscall fixture_syscall
#define socket fixture_socket
#define setsockopt fixture_setsockopt
#define bind fixture_bind
#define sendto fixture_sendto
#define recvfrom fixture_recvfrom
#define poll fixture_poll
#define clock_gettime fixture_clock
#define nanosleep fixture_sleep
#define mkstemp fixture_mkstemp
#define fchmod fixture_fchmod
#define fsync fixture_sync
#define write fixture_write
#define close fixture_close
#define rename fixture_rename
#define unlink fixture_unlink
#define dprintf fixture_log
#define main daemon_main
#include "../../bin/dhcp/main.c"
#undef main

enum { UDP = 4, TMP = 5 };
static struct {
    int64_t ms;
    netcfg_info_t net;
    network_profile_t profile;
    netcfg_adapter_t preferred;
    int read_error, bad_profile, deny_set, set_delay_ms, reads, sets, loads;
    int udp_open, fail_setup, fail_send, sends, queued, noise;
    dhcp_pkt_t sent, reply;
    uint32_t destination;
    int reply_len;
    char resolver[128], staging[128], log[4096];
    int temp_open, readable, fail_write, fail_rename, renamed, cleared, syncs;
} f;
#define client (service.clients[0])

static int fixture_log(int fd, const char *fmt, ...)
{
    assert(fd == 2);
    size_t pos = strlen(f.log);
    va_list args;
    va_start(args, fmt);
    int n = vsnprintf(f.log + pos, sizeof(f.log) - pos, fmt, args);
    va_end(args);
    assert(n >= 0 && (size_t)n < sizeof(f.log) - pos);
    return n;
}

static long fixture_syscall(long nr, ...)
{
    assert(nr == SYS_NETCFG);
    va_list args;
    va_start(args, nr);
    int op = va_arg(args, int);
    if (op==6) {
        netcfg_adapter_t *out=(netcfg_adapter_t *)va_arg(args,long);
        assert(va_arg(args,int)==0 && va_arg(args,int)==sizeof *out);
        va_end(args);
        *out=f.preferred;
        return 0;
    }
    if (op == 1) {
        netcfg_info_t *out = (netcfg_info_t *)va_arg(args, long);
        va_end(args);
        f.reads++;
        if (f.read_error) { errno = f.read_error; return -1; }
        *out = f.net;
        return 0;
    }
    assert(op == 0);
    f.sets++;
    if (f.deny_set) { va_end(args); errno = EPERM; return -1; }
    f.net.ip = (uint32_t)va_arg(args, long);
    f.net.mask = (uint32_t)va_arg(args, long);
    f.net.gateway = (uint32_t)va_arg(args, long);
    if (f.net.ip) f.ms += f.set_delay_ms;
    va_end(args);
    return 0;
}

int network_profile_load_for(const uint8_t mac[6], int wireless, network_profile_t *p)
{
    assert(!wireless);
    assert(!memcmp(mac, f.net.mac, 6));
    f.loads++;
    if (f.bad_profile) { errno = EINVAL; return -1; }
    *p = f.profile;
    return 0;
}

static int fixture_mkstemp(char *path)
{
    assert(!f.temp_open && !strcmp(path, RESOLV_CONF ".dhcp.XXXXXX"));
    f.temp_open = 1;
    f.readable = 0;
    f.staging[0] = 0;
    return TMP;
}

static int fixture_fchmod(int fd, mode_t mode)
{
    assert(fd == TMP && f.temp_open && mode == 0644);
    f.readable = 1;
    return 0;
}

static int fixture_sync(int fd)
{
    assert(fd == TMP && f.temp_open && f.readable);
    f.syncs++;
    return 0;
}

static ssize_t fixture_write(int fd, const void *buf, size_t len)
{
    assert(fd == TMP && f.temp_open);
    size_t pos = strlen(f.staging);
    if (f.fail_write && pos) { errno = ENOSPC; return -1; }
    if (len > 5) len = 5; /* force short writes */
    assert(pos + len < sizeof(f.staging));
    memcpy(f.staging + pos, buf, len);
    f.staging[pos + len] = 0;
    return (ssize_t)len;
}

static int fixture_close(int fd)
{
    if (fd == UDP) { assert(f.udp_open); f.udp_open = 0; }
    else { assert(fd == TMP && f.temp_open); f.temp_open = 0; }
    return 0;
}

static int fixture_rename(const char *old, const char *new_path)
{
    assert(!strcmp(old, RESOLV_CONF ".dhcp.XXXXXX") && !strcmp(new_path, RESOLV_CONF));
    assert(f.temp_open && f.readable);
    if (f.fail_rename) { errno = EIO; return -1; }
    strcpy(f.resolver, f.staging);
    if (!f.resolver[0]) f.cleared++;
    f.staging[0] = 0;
    f.renamed++;
    return 0;
}

static int fixture_unlink(const char *path)
{
    /* Never unlink the live file, even when starting without a resolver. */
    assert(!strcmp(path, RESOLV_CONF ".dhcp.XXXXXX") && !f.temp_open);
    f.staging[0] = 0;
    return 0;
}

static int fixture_socket(int family, int type, int protocol)
{
    assert(!f.udp_open && family == AF_INET && type == SOCK_DGRAM && !protocol);
    f.udp_open = 1;
    return UDP;
}

static int fixture_setsockopt(int fd, int level, int opt, const void *value, socklen_t len)
{
    assert(fd == UDP && level == SOL_SOCKET && opt == SO_BROADCAST);
    assert(len == sizeof(int) && *(const int *)value);
    return f.fail_setup ? -1 : 0;
}

static int fixture_bind(int fd, const struct sockaddr *addr, socklen_t len)
{
    const struct sockaddr_in *a = (const struct sockaddr_in *)addr;
    assert(fd == UDP && len == sizeof(*a) && a->sin_family == AF_INET);
    assert(a->sin_port == htons(68) && a->sin_addr.s_addr == INADDR_ANY);
    return 0;
}

static ssize_t fixture_sendto(int fd, const void *buf, size_t len, int flags,
                              const struct sockaddr *addr, socklen_t addrlen)
{
    const struct sockaddr_in *a = (const struct sockaddr_in *)addr;
    assert(fd == UDP && f.udp_open && !flags && len == sizeof(f.sent));
    assert(addrlen == sizeof(*a) && a->sin_family == AF_INET && a->sin_port == htons(67));
    f.destination = a->sin_addr.s_addr;
    memcpy(&f.sent, buf, len);
    assert(f.sent.op == 1 && !memcmp(f.sent.chaddr, f.net.mac, 6));
    f.sends++;
    return f.fail_send ? -1 : (ssize_t)len;
}

static ssize_t fixture_recvfrom(int fd, void *buf, size_t len, int flags,
                                struct sockaddr *addr, socklen_t *addrlen)
{
    struct sockaddr_in *a = (struct sockaddr_in *)addr;
    assert(fd == UDP && f.udp_open && flags == MSG_DONTWAIT && *addrlen >= sizeof(*a));
    assert(f.queued || f.noise);
    f.queued = 0;
    if (f.noise) return 1;
    assert(len >= (size_t)f.reply_len);
    *a = (struct sockaddr_in){ .sin_family = AF_INET, .sin_port = htons(67) };
    *addrlen = sizeof(*a);
    memcpy(buf, &f.reply, f.reply_len);
    return f.reply_len;
}

static int fixture_poll(struct pollfd *p, nfds_t count, int timeout)
{
    assert(timeout > 0 && timeout <= 2000 && count == 1);
    assert(p->fd == UDP && f.udp_open && p->events == POLLIN);
    if (f.queued || f.noise) {
        p->revents = POLLIN;
        if (f.noise) f.ms += 10;
        return 1;
    }
    f.ms += timeout;
    return 0;
}

static int fixture_clock(clockid_t id, struct timespec *ts)
{
    assert(id == CLOCK_MONOTONIC);
    ts->tv_sec = f.ms / 1000;
    ts->tv_nsec = (f.ms % 1000) * 1000000L;
    return 0;
}

static int fixture_sleep(const struct timespec *ts, struct timespec *unused)
{
    (void)unused;
    long delay = ts->tv_sec * 1000 + ts->tv_nsec / 1000000;
    assert(delay > 0 && delay <= 2000);
    f.ms += delay;
    return 0;
}

static void reset(void)
{
    memset(&f, 0, sizeof(f));
    memset(&service,0,sizeof(service));
    service.count=1;
    f.net.mac[0] = 0x52;
    f.net.mac[5] = 1;
    f.profile.mode = PROFILE_DHCP;
    client = (client_t){ .fd = -1 };
}

/* Drive real timeout selection, including retries, profile checks and expiry. */
static void until(int64_t target)
{
    assert(f.ms <= target);
    for (int i = 0; i < 4096; i++) {
        int64_t deadline = advance(&client, f.ms);
        if (f.ms == target) return;
        assert(deadline > f.ms);
        wait_for_event(deadline < target ? deadline : target);
        assert(f.ms <= target);
    }
    assert(!"timer failed to advance");
}

static void reply(int type, int server, uint32_t seconds)
{
    f.reply = f.sent;
    f.reply.op = 2;
    f.reply.yiaddr = inet_addr("10.0.2.15");
    uint8_t options[] = {
        53, 1, type, 54, 4, 10, 0, 2, server, 1, 4, 255, 255, 255, 0,
        51, 4, seconds >> 24, seconds >> 16, seconds >> 8, seconds, 255
    };
    memcpy(f.reply.options, options, sizeof(options));
    f.reply_len = (int)offsetof(dhcp_pkt_t, options) + sizeof(options);
}

static void append(const uint8_t *options, int len)
{
    assert(f.reply_len + len <= (int)sizeof(f.reply));
    memcpy((uint8_t *)&f.reply + f.reply_len - 1, options, len);
    f.reply_len += len;
    ((uint8_t *)&f.reply)[f.reply_len - 1] = 255;
}

static void deliver(void)
{
    int64_t deadline = advance(&client, f.ms);
    assert(f.udp_open);
    f.queued = 1;
    wait_for_event(deadline);
    assert(!f.queued);
    advance(&client, f.ms);
}

static void request(void)
{
    until(f.ms);
    assert(client.state == SELECTING && f.sent.options[2] == DISCOVER);
    assert(f.sent.flags == htons(0x8000) && f.destination == INADDR_BROADCAST);
    uint32_t xid = f.sent.xid;
    reply(OFFER, 2, 8);
    deliver();
    assert(client.state == REQUESTING && f.sent.options[2] == REQUEST);
    assert(f.sent.xid == xid && !f.sent.ciaddr && f.destination == INADDR_BROADCAST);
    const uint8_t selected[] = {50,4,10,0,2,15,54,4,10,0,2,2,255};
    assert(!memcmp(f.sent.options + 20, selected, sizeof(selected)));
}

static void acquire(void)
{
    request();
    reply(ACK, 2, 8);
    const uint8_t opts[] = {3,4,10,0,2,2, 6,8,10,0,2,3,10,0,2,4,
                            58,4,0,0,0,2, 59,4,0,0,0,6};
    append(opts, sizeof(opts));
    deliver();
    assert(client.state == BOUND && !f.udp_open && f.net.ip == inet_addr("10.0.2.15"));
    assert(f.net.gateway == inet_addr("10.0.2.2"));
    assert(!strcmp(f.resolver, "nameserver 10.0.2.3\nnameserver 10.0.2.4\n"));
    assert(strstr(f.log, "[DHCP] acquired 10.0.2.15/24"));
}

static void test_lease(void)
{
    reset();
    f.net.ip = inet_addr("192.0.2.3");
    strcpy(f.resolver, "old");
    until(0);
    assert(!f.net.ip && !f.resolver[0]);
    acquire();
    f.net.generation++; /* UNKNOWN: padding is not evidence of carrier loss */
    until(2000);
    assert(f.reads == 2 && f.loads == 2 && !strstr(f.log, "[DHCP] link"));
    assert(client.state == RENEWING && f.destination == inet_addr("10.0.2.2"));
    assert(f.sent.ciaddr == f.net.ip && !f.sent.flags && f.sent.options[20] == 255);
    reply(ACK, 2, 4);
    f.reply.yiaddr = 0; /* retain the bound address */
    f.reply.options[13] = 254;
    const uint8_t opts[] = {3,4,10,0,2,8, 6,4,10,0,2,9, 58,4,0,0,0,20};
    append(opts, sizeof(opts));
    deliver();
    assert(client.state == BOUND && client.renew_at == 4000 && client.rebind_at == 5500);
    assert(f.net.mask == inet_addr("255.255.254.0") && f.net.gateway == inet_addr("10.0.2.8"));
    assert(!strcmp(f.resolver, "nameserver 10.0.2.9\n"));
    f.fail_send = 1;
    until(5000);
    assert(client.state == RENEWING && f.net.ip && f.resolver[0]);
    f.fail_send = 0;
    until(5500);
    assert(client.state == REBINDING && f.destination == INADDR_BROADCAST);
    assert(f.sent.ciaddr == f.net.ip && f.sent.options[20] == 255);
    reply(ACK, 7, 2);
    deliver();
    assert(client.state == BOUND && !f.resolver[0] && !f.net.gateway);
    until(6500);
    assert(f.destination == inet_addr("10.0.2.7"));
    until(7500);
    assert(!f.net.ip && !f.net.mask && !f.net.gateway && !f.udp_open);
    assert(strstr(f.log, "expired"));
    until(8000);
    assert(client.state == SELECTING);
}

static void disconnected(void)
{
    assert(client.state == IDLE && !f.udp_open && !client.lease.server);
    assert(!client.lease.config.ip && !client.lease.seconds);
    assert(!f.net.ip && !f.net.mask && !f.net.gateway && !f.resolver[0]);
}

static void test_link_dhcp(void)
{
    reset();
    f.net.link = NET_LINK_UP;
    acquire();
    until(2000);
    assert(client.state == RENEWING && f.udp_open);
    uint32_t xid = f.sent.xid;
    int sends = f.sends;
    size_t mark = strlen(f.log);
    f.net.link = NET_LINK_DOWN;
    f.net.generation++;
    until(2250);
    disconnected();
    int reads = f.reads, loads = f.loads;
    until(10250); /* past expiry; no retries, renewals or repeated cleanup */
    disconnected();
    assert(f.reads == reads + 32 && f.loads == loads + 4);
    assert(f.sends == sends && f.sets == 2 && f.renamed == 3);
    assert(!strcmp(f.log + mark, "[DHCP] link down\n"));

    f.net.link = NET_LINK_UP;
    f.net.generation++;
    until(10500);
    assert(client.state == SELECTING && f.sent.xid != xid && f.sends == sends + 1);
    assert(!f.net.ip && !f.resolver[0] && !client.lease.server);
    assert(!strcmp(f.log + mark, "[DHCP] link down\n[DHCP] link up\n"));
    acquire();

    /* A queued ACK can arrive before the next scheduled carrier check. */
    reset();
    f.net.link = NET_LINK_UP;
    request();
    reply(ACK, 2, 60);
    f.net.link = NET_LINK_DOWN;
    f.net.generation++;
    deliver();
    disconnected();
    assert(!f.sets && !strstr(f.log, "acquired"));
}

static void test_fast_flap(void)
{
    reset();
    f.net.link = NET_LINK_UP;
    f.net.generation = 254;
    acquire();
    uint32_t xid = f.sent.xid;
    size_t mark = strlen(f.log);
    f.net.generation = 0; /* down/up between polls, including counter wrap */
    until(250);
    assert(!strcmp(f.log + mark, "[DHCP] link down\n[DHCP] link up\n"));
    assert(client.state == SELECTING && f.sent.xid != xid && f.sends == 3);
    assert(!client.lease.server && !f.net.ip && !f.resolver[0]);
    acquire();
    until(2000);
    assert(client.state == BOUND && f.sends == 4 && f.sets == 3 && f.renamed == 4);

    f.net.mac[5]++;
    f.net.generation = 12; /* another adapter, not a flap */
    mark = strlen(f.log);
    until(2250);
    assert(client.state == SELECTING && !strcmp(f.log + mark, "[DHCP] link up\n"));
    assert(!memcmp(f.sent.chaddr, f.net.mac, 6));
}

static void test_link_profiles(void)
{
    reset();
    f.net.link = NET_LINK_DOWN;
    f.net.ip = inet_addr("192.0.2.20");
    strcpy(f.resolver, "old");
    until(4000);
    disconnected();
    assert(!f.sends && f.reads == 17 && f.loads == 3);
    f.profile = (network_profile_t){ .mode = PROFILE_STATIC, .ip = inet_addr("192.0.2.1"),
        .mask = inet_addr("255.255.255.0"), .dns = inet_addr("192.0.2.2") };
    until(6000);
    disconnected();
    assert(f.sets == 1 && f.renamed == 1 && !strcmp(f.log, "[DHCP] link down\n"));
    f.net.link = NET_LINK_UP;
    f.net.generation++;
    until(6250);
    assert(f.net.ip == f.profile.ip && !strcmp(f.resolver, "nameserver 192.0.2.2\n"));
    assert(strstr(f.log, "[DHCP] link up\n[DHCP] static 192.0.2.1/24 dev eth0\n"));
    until(8250);
    assert(f.sets == 2 && f.renamed == 2 && !f.sends);

    f.net.generation += 2;
    until(8500);
    assert(f.net.ip == f.profile.ip && !strcmp(f.resolver, "nameserver 192.0.2.2\n"));
    assert(f.sets == 4 && f.renamed == 4 && f.cleared == 2);
    f.net.link = NET_LINK_DOWN;
    f.net.generation++;
    until(8750);
    disconnected();
    /* OFF saved between checks must win over the previously active profile. */
    f.profile = (network_profile_t){ .mode = PROFILE_OFF };
    f.net.link = NET_LINK_UP;
    f.net.generation++;
    until(9000);
    const char *disabled = strstr(f.log, "[DHCP] disabled\n");
    assert(disabled);
    f.net.generation += 2;
    until(9250);
    disconnected();
    assert(!f.sends && f.sets == 5 && f.renamed == 5);
    assert(!strstr(disabled + 1, "[DHCP] disabled\n"));
}

static void test_link_cleanup_retry(void)
{
    reset();
    f.net.link = NET_LINK_UP;
    f.profile = (network_profile_t){ .mode = PROFILE_STATIC, .ip = inet_addr("192.0.2.1"),
        .mask = inet_addr("255.255.255.0"), .dns = inet_addr("192.0.2.2") };
    until(0);
    f.net.link = NET_LINK_DOWN; /* explicit state alone is sufficient */
    f.deny_set = f.fail_rename = 1;
    until(250);
    assert(f.sets == 2 && f.syncs == 3 && f.net.ip && f.resolver[0]);
    f.deny_set = f.fail_rename = 0;
    until(1750); /* don't keep retrying failed writes at carrier-poll frequency */
    assert(f.sets == 2 && f.syncs == 3);
    until(2250);
    disconnected();
    assert(f.sets == 3 && f.renamed == 2 && f.cleared == 1);
    f.net.link = NET_LINK_UP;
    until(2500);
    assert(f.net.ip == f.profile.ip && !strcmp(f.resolver, "nameserver 192.0.2.2\n"));
    assert(!f.sends && f.sets == 4 && f.renamed == 3);
}

static void test_replies(void)
{
    reset();
    request();
    reply(NAK, 8, 0); deliver();
    reply(ACK, 2, 4); f.reply_len--; deliver();
    reply(ACK, 2, 4); f.reply.chaddr[1]++; deliver();
    reply(ACK, 2, 4); f.reply.magic = 0; deliver();
    reply(ACK, 2, 4); f.reply.xid++; deliver();
    reply(ACK, 2, 4); f.reply.yiaddr = 0; deliver();
    reply(ACK, 2, 4); f.reply.options[13] = 253; deliver(); /* non-contiguous mask */
    reply(ACK, 2, 0); deliver();
    assert(client.state == REQUESTING && !f.net.ip && f.renamed == 1 && f.cleared == 1);
    reply(NAK, 2, 0); deliver();
    assert(client.state == IDLE && !f.udp_open);
    until(2000);
    acquire();
    until(4000);
    reply(NAK, 2, 0); deliver();
    assert(client.state == IDLE && !f.net.ip && !f.resolver[0] && !f.udp_open);
    assert(strstr(f.log, "NAK"));
}

static void test_profiles(void)
{
    reset();
    f.profile = (network_profile_t){ .mode = PROFILE_STATIC, .ip = inet_addr("192.0.2.1"),
        .mask = inet_addr("255.255.255.0"), .dns = inet_addr("192.0.2.2") };
    until(6000);
    assert(!f.sends && f.sets == 1 && f.renamed == 1 && f.loads == 4);
    assert(f.syncs == 2);
    assert(strstr(f.log, "[DHCP] static 192.0.2.1/24"));
    f.profile = (network_profile_t){ .mode = PROFILE_OFF };
    until(10000);
    assert(!f.sends && !f.net.ip && !f.resolver[0] && f.sets == 2 && f.cleared == 1);
    assert(strstr(f.log, "[DHCP] disabled"));
    f.profile.mode = PROFILE_DHCP;
    until(12000);
    request();
    reply(ACK, 2, UINT32_MAX);
    const uint8_t dns[] = {6,4,10,0,2,5};
    append(dns, sizeof(dns));
    deliver();
    assert(client.expire_at == INT64_MAX && !f.udp_open);
    f.profile.dns = inet_addr("192.0.2.5");
    until(14000);
    assert(!strcmp(f.resolver, "nameserver 192.0.2.5\n"));
    f.profile.dns = 0;
    until(16000);
    assert(!strcmp(f.resolver, "nameserver 10.0.2.5\n") && f.sends == 2);
    f.bad_profile = 1;
    until(24000);
    assert(!f.net.ip && !f.resolver[0] && f.sends == 2 && f.cleared == 2);
    const char *error = strstr(f.log, "cannot load wired profile");
    assert(error && !strstr(error + 1, "cannot load wired profile"));
    f.bad_profile = 0;
    f.net.mac[5]++;
    until(26000);
    assert(client.state == SELECTING && f.sent.chaddr[5] == f.net.mac[5]);
}

static void test_profile_failures(void)
{
    reset();
    f.profile = (network_profile_t){ .mode = PROFILE_STATIC, .ip = inet_addr("192.0.2.1"),
        .mask = inet_addr("255.255.255.0"), .dns = inet_addr("192.0.2.2") };
    f.deny_set = 1;
    until(0);
    assert(!f.net.ip && !f.resolver[0] && !strstr(f.log, "[DHCP] static"));
    f.deny_set = 0;
    until(2000);
    assert(f.net.ip && f.resolver[0] && !f.sends);
    f.profile = (network_profile_t){ .mode = PROFILE_OFF };
    f.deny_set = 1;
    until(4000);
    assert(f.net.ip && !f.resolver[0] && !strstr(f.log, "[DHCP] disabled"));
    f.deny_set = 0;
    until(6000);
    assert(!f.net.ip && strstr(f.log, "[DHCP] disabled"));
    f.profile.mode = PROFILE_DHCP;
    f.profile.dns = inet_addr("192.0.2.17");
    until(8000);
    request();
    reply(ACK, 2, 60); deliver();
    assert(!strcmp(f.resolver, "nameserver 192.0.2.17\n"));
    f.read_error = EPERM;
    until(12000);
    assert(!f.net.ip && !f.resolver[0] && strstr(f.log, "cannot read interface"));
}

static void test_failures(void)
{
    reset();
    strcpy(f.resolver, "old");
    uint32_t dns[MAX_DNS] = { inet_addr("192.0.2.3") };
    f.fail_write = 1;
    assert(write_resolv_conf(dns) < 0 && !strcmp(f.resolver, "old") && !f.staging[0]);
    f.fail_write = 0;
    f.fail_rename = 1;
    assert(write_resolv_conf(dns) < 0 && !strcmp(f.resolver, "old") && !f.staging[0]);
    f.fail_rename = 0;
    request();
    f.fail_rename = 1;
    reply(ACK, 2, 20);
    const uint8_t ns[] = {6,4,10,0,2,3};
    append(ns, sizeof(ns));
    deliver();
    assert(!f.net.ip && !f.resolver[0] && !strstr(f.log, "acquired"));
    assert(strstr(f.log, "cannot publish resolver"));
    reset();
    request();
    f.deny_set = 1;
    reply(ACK, 2, 20); deliver();
    assert(!f.net.ip && f.renamed == 1 && f.cleared == 1 && !strstr(f.log, "acquired"));
    assert(strstr(f.log, "cannot set IPv4"));
    reset();
    request();
    f.set_delay_ms = 1200;
    reply(ACK, 2, 1); deliver();
    assert(!f.net.ip && !strstr(f.log, "acquired"));
    reset();
    f.read_error = ENODEV;
    until(4000);
    assert(!f.sends && !f.loads && f.renamed == 1 && f.cleared == 1);
    f.read_error = 0;
    f.fail_setup = 1;
    until(6000);
    assert(!f.sends && !f.udp_open);
    f.fail_setup = 0;
    f.noise = 1;
    until(14000);
    assert(f.sends >= 3 && !f.net.ip && f.loads == 5);
    f.profile.mode = PROFILE_OFF;
    until(16000);
    assert(!f.udp_open && client.state == IDLE);
}

static void test_dns_owner(void)
{
    reset();
    service.count=2;
    client_t *backup=&service.clients[1];
    client.net=f.net;
    client.net.ip=inet_addr("10.8.1.15");
    client.dns[0]=inet_addr("198.51.100.53");
    backup->net=client.net;
    backup->net.ip=inet_addr("10.8.2.15");
    backup->net.mac[5]++;
    backup->dns[0]=inet_addr("198.51.100.54");
    f.preferred=(netcfg_adapter_t){.index=1,.metric=100,.preferred=1,.info=client.net};
    assert(!publish_dns() && !strcmp(f.resolver,"nameserver 198.51.100.53\n"));
    /* A secondary renewal must not change the selected LAN's resolver. */
    backup->dns[0]=inet_addr("198.51.100.55");
    assert(!publish_dns() && f.renamed==1);
    f.preferred.index=2;
    f.preferred.info=backup->net;
    assert(!publish_dns() && !strcmp(f.resolver,"nameserver 198.51.100.55\n"));
    backup->dns[0]=0;
    assert(!publish_dns() && !*f.resolver); /* no mixing if the preferred DNS is absent */
    backup->dns[0]=inet_addr("198.51.100.54");
    f.preferred.info.link=NET_LINK_DOWN;
    assert(!publish_dns() && !*f.resolver);
    f.preferred.index=3;
    assert(publish_dns()<0 && !*f.resolver);
}

int main(void)
{
    test_lease();
    test_dns_owner();
    test_link_dhcp();
    test_fast_flap();
    test_link_profiles();
    test_link_cleanup_retry();
    test_replies();
    test_profiles();
    test_profile_failures();
    test_failures();
    puts("DHCP: PASS (acquisition, renewal, rebind, expiry, NAK, carrier, profiles, DNS and failures)");
    return 0;
}
