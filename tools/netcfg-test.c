/* Exercise the real DHCP exchange and netcfg clients without host networking. */
#include <assert.h>
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#ifndef SO_BINDTODEVICE
#define SO_BINDTODEVICE 25 /* Aegis value on hosts without this option */
#endif
static long mock_syscall(long nr, long op, long a, long b, long c);
static ssize_t mock_send(const void *buf, size_t len, const struct sockaddr *dst);
static ssize_t mock_receive(void *buf, struct sockaddr *src);
static int mock_open(const char *path, int flags, ...);
static int mock_option(int fd, int level, int option, const void *value, socklen_t size);
static int mock_bind(int fd, const struct sockaddr *addr, socklen_t size);

#define SECOND 1000000000LL
static int64_t elapsed_ns, wake_delay, link_delay;
static int interrupts, clock_error;

static int mock_gettime(clockid_t id, struct timespec *ts)
{
    assert(id == CLOCK_MONOTONIC);
    if (clock_error) { errno = EINVAL; return -1; }
    ts->tv_sec = elapsed_ns / SECOND;
    ts->tv_nsec = elapsed_ns % SECOND;
    return 0;
}

static int mock_nanosleep(const struct timespec *req, struct timespec *rem)
{
    int64_t delay = req->tv_sec * SECOND + req->tv_nsec;
    assert(delay > 0 && req->tv_nsec >= 0 && req->tv_nsec < SECOND);
    if (link_delay) assert(delay <= 4 * SECOND);
    if (interrupts && delay > SECOND / 4) {
        interrupts--;
        elapsed_ns += SECOND / 4;
        delay -= SECOND / 4;
        if (rem) *rem = (struct timespec){ delay / SECOND, delay % SECOND };
        errno = EINTR;
        return -1;
    }
    elapsed_ns += delay + wake_delay;
    return 0;
}

static unsigned mock_sleep(unsigned seconds)
{
    struct timespec req = { seconds, 0 }, rem;
    return mock_nanosleep(&req, &rem) < 0 ? rem.tv_sec : 0;
}

#define clock_gettime mock_gettime
#define nanosleep mock_nanosleep
#define syscall mock_syscall
#define sleep mock_sleep
#define open mock_open
#define socket(domain, type, protocol) dup(STDOUT_FILENO)
#define setsockopt mock_option
#define bind mock_bind
#define sendto(fd, buf, len, flags, dst, size) ((void)(fd), mock_send(buf, len, dst))
#define recvfrom(fd, buf, len, flags, src, size) ((void)(size), mock_receive(buf, src))
#define main dhcp_main
#include "../user/bin/dhcp/main.c"
#undef main
#define main ip_main
#include "../user/bin/ip/main.c"
#undef main

static int denied, reads, writes;
static FILE *resolver;
static netcfg_info_t iface = { .mac = {2, 0, 0, 0, 0, 1} };
static int indexed, stop_after_config, write_error, pinned, binds;
static netcfg_adapter_t adapters[] = {
    { .info = { .mac = {2,0,0,0,0,1}, .link = NETCFG_LINK_DOWN }, .index = 1, .metric = 100 },
    { .info = { .mac = {2,0,0,0,0,2}, .link = NETCFG_LINK_UP, .generation = 8 },
      .index = 2, .metric = 50, .preferred = 1 },
};

static int mock_option(int fd, int level, int option, const void *value, socklen_t size)
{
    assert(fd >= 0 && level == SOL_SOCKET);
    if (option == SO_BINDTODEVICE) {
        assert(indexed && !binds && size == 5 && !memcmp(value, "eth1", 5));
        pinned++;
    } else assert(option == SO_BROADCAST || option == SO_RCVTIMEO);
    return 0;
}

static int mock_bind(int fd, const struct sockaddr *addr, socklen_t size)
{
    assert(fd >= 0 && size == sizeof(struct sockaddr_in) && pinned == indexed);
    assert(((const struct sockaddr_in *)addr)->sin_port == htons(68));
    binds++;
    return 0;
}

static long mock_syscall(long nr, long op, long a, long b, long c)
{
    assert(nr == 500);
    if (denied) { errno = EPERM; return -1; }
    if (op == 6) {
        assert(c == 28 && b >= 0 && b <= 4);
        if (!indexed) { errno = EINVAL; return -1; }
        elapsed_ns += link_delay;
        if (stop_after_config && writes == 2) { errno = EIO; return -1; }
        if (b > 2) { errno = ENODEV; return -1; }
        *(netcfg_adapter_t *)a = adapters[b ? b-1 : adapters[0].preferred ? 0 : 1];
        return 0;
    }
    if (op == 7) {
        netcfg_adapter_t *row = (netcfg_adapter_t *)a;
        assert(indexed && !b && c == 28 && row->index == 2 && row->metric == 50);
        assert(row->info.generation == 8 && !memcmp(row->info.mac, adapters[1].info.mac, 6));
        if (write_error) { errno = write_error; return -1; }
        adapters[1] = *row;
        writes++;
        return 0;
    }
    assert(!indexed);
    if (op == 1) {
        assert(!b && !c);
        if (++reads < 2) { errno = ENODEV; return -1; }
        netcfg_info_t *info = (netcfg_info_t *)a;
        *info = iface;
        if (reads == 3) info->ip = inet_addr("10.0.0.7");
    } else {
        assert(op == 0 && a == inet_addr("10.0.0.7"));
        assert(b == inet_addr("255.255.240.0") && c == inet_addr("10.0.0.1"));
        iface.ip = a;
        iface.mask = b;
        iface.gateway = c;
        writes++;
    }
    return 0;
}

static int mock_open(const char *path, int flags, ...)
{
    assert(!strcmp(path, "/etc/resolv.conf") && (flags & O_TRUNC));
    assert(writes && !resolver);
    resolver = tmpfile();
    assert(resolver);
    return dup(fileno(resolver));
}

static dhcp_pkt_t sent;
static int packets, replies;
static ssize_t mock_send(const void *buf, size_t len, const struct sockaddr *dst)
{
    assert(len == sizeof sent);
    sent = *(const dhcp_pkt_t *)buf;
    const struct sockaddr_in *addr = (const struct sockaddr_in *)dst;
    assert(addr->sin_port == htons(67));
    uint32_t server = inet_addr(packets == 2 ? "10.0.0.2" : "10.0.0.4");
    assert(addr->sin_addr.s_addr == (packets < 2 ? INADDR_BROADCAST : server));
    assert(sent.op == 1 && sent.htype == 1 && sent.hlen == 6);
    const uint8_t *mac = indexed ? adapters[1].info.mac : iface.mac;
    assert(!memcmp(sent.chaddr, mac, 6) && sent.magic == htonl(0x63825363u));
    assert(sent.options[2] == (packets ? REQUEST : DISCOVER));
    if (packets == 1) {
        /* Without option 54 in the offer, request from its source address. */
        const uint8_t selection[] = {50, 4, 10, 0, 0, 7, 54, 4, 10, 0, 0, 2};
        assert(!memcmp(sent.options + 9, selection, sizeof selection));
    }
    if (packets >= 2) {
        assert(!sent.flags && sent.ciaddr == inet_addr("10.0.0.7"));
        assert(sent.options[9] == 61);
    }
    packets++;
    return (ssize_t)len;
}

static ssize_t mock_receive(void *buf, struct sockaddr *src)
{
    assert(++replies <= 8);
    ((struct sockaddr_in *)src)->sin_addr.s_addr = inet_addr("10.0.0.2");
    dhcp_pkt_t *p = buf;
    *p = sent;
    p->op = 2;
    p->yiaddr = inet_addr("10.0.0.7");
    uint8_t opts[] = {
        53, 1, packets == 1 ? OFFER : packets == 4 ? NAK : ACK,
        1, 4, 255, 255, 240, 0, 3, 4, 10, 0, 0, 1,
        6, 4, 10, 0, 0, 3, 51, 4, 0, 0, 1, 44, 255,
    };
    memcpy(p->options, opts, sizeof opts);
    if (replies == 1) p->chaddr[0] ^= 1;
    if (replies == 2) p->xid ^= 1;
    if (replies == 3) return offsetof(dhcp_pkt_t, options) + 6;
    if (packets == 3) {
        if (replies == 6) {
            /* A partial ACK must not pollute the next candidate's DNS. */
            const uint8_t partial[] = {53, 1, ACK, 6, 4, 10, 0, 0, 99, 1, 4, 255};
            memcpy(p->options, partial, sizeof partial);
            return offsetof(dhcp_pkt_t, options) + sizeof partial;
        }
        /* A new server ID supersedes the source. Unchanged options are omitted. */
        const uint8_t renew[] = {53, 1, ACK, 51, 4, 0, 0, 2, 88, 54, 4, 10, 0, 0, 4, 255};
        memcpy(p->options, renew, sizeof renew);
        return offsetof(dhcp_pkt_t, options) + sizeof renew;
    }
    return offsetof(dhcp_pkt_t, options) + sizeof opts;
}

/* Run both aliases against the configuration the DHCP client actually wrote. */
static const char *ip_output(char *prog, char *arg, char *subcommand, int expected)
{
    char *argv[] = {prog, arg, subcommand, NULL};
    static char text[1024];
    FILE *out = tmpfile();
    int saved = dup(STDOUT_FILENO);
    assert(out && saved >= 0 && !fflush(stdout));
    assert(dup2(fileno(out), STDOUT_FILENO) >= 0);
    assert(ip_main(subcommand ? 3 : arg ? 2 : 1, argv) == expected && !fflush(stdout));
    assert(dup2(saved, STDOUT_FILENO) >= 0 && !close(saved));
    rewind(out);
    size_t n = fread(text, 1, sizeof text, out);
    assert(n < sizeof text && feof(out) && !fclose(out));
    text[n] = '\0';
    return text;
}

int main(void)
{
    netcfg_info_t info = {0};
    assert(!netcfg_has_mac(&info));
    assert(!netcfg_wait_ip(&info) && elapsed_ns == 2 * SECOND && netcfg_has_mac(&info));
    assert(netcfg_wait_ip(&info) < 0 && errno == ETIMEDOUT && elapsed_ns == 32 * SECOND);
    netcfg_adapter_t legacy;
    assert(!netcfg_get(0, &legacy) && !legacy.index);
    int fd = open_udp_sock(legacy.index);
    assert(fd >= 0 && !pinned && binds == 1 && !close(fd));
    denied = 1;
    assert(netcfg_wait_ip(&info) < 0 && errno == EPERM && elapsed_ns == 32 * SECOND);
    char *argv[] = { "/bin/ip", NULL };
    assert(ip_main(1, argv) == 1);

    lease_t lease = {0};
    memcpy(s_mac, info.mac, sizeof s_mac);
    assert(try_acquire(3, &lease) && replies == 5);
    assert(lease.server == inet_addr("10.0.0.2") && lease.seconds == 300);
    assert(netcfg_prefix(lease.mask) == 20);
    assert(!apply_config(&legacy, &lease) && !writes && !resolver);
    denied = 0;
    assert(apply_config(&legacy, &lease) && writes == 1 && resolver);
    rewind(resolver);
    const char dns[] = "nameserver 10.0.0.3\nnameserver 1.1.1.1\nnameserver 8.8.8.8\n";
    char text[sizeof dns];
    assert(fread(text, 1, sizeof text, resolver) == sizeof dns - 1 && feof(resolver));
    assert(!memcmp(text, dns, sizeof dns - 1));
    fclose(resolver);
    resolver = NULL;

    const char *view = ip_output("/bin/ip", "addr", NULL, 0);
    assert(strstr(view, "inet 10.0.0.7/20 scope global eth0"));
    assert(strstr(view, "gateway 10.0.0.1"));
    view = ip_output("/bin/ip", "link", "show", 0);
    assert(strstr(view, "link/ether 02:00:00:00:00:01"));
    assert(!strstr(view, "inet ") && !strstr(view, "gateway"));
    view = ip_output("/bin/ifconfig", NULL, NULL, 0);
    assert(strstr(view, "inet 10.0.0.7  netmask 255.255.240.0"));
    assert(strstr(view, "gateway 10.0.0.1"));
    assert(strstr(ip_output("ip", "address", "show", 0), "inet 10.0.0.7/20"));
    assert(strstr(ip_output("ifconfig", "-a", NULL, 0), "inet 10.0.0.7"));

    /* Unsupported commands must fail before querying or printing anything. */
    int queries = reads;
    assert(!*ip_output("ip", "route", NULL, 2));
    assert(!*ip_output("ip", "addr", "add", 2));
    assert(!*ip_output("ip", "link", "set", 2));
    assert(!*ip_output("ifconfig", "eth0", "down", 2));
    assert(!*ip_output("ifconfig", "-x", NULL, 2));
    assert(reads == queries && writes == 1);

    /* A buffered write can fail only on flush. Give stdout a read end. */
    pid_t child = fork();
    assert(child >= 0);
    if (!child) {
        int fds[2];
        assert(!pipe(fds) && dup2(fds[0], STDOUT_FILENO) >= 0);
        assert(ip_main(1, argv) == 1 && ferror(stdout));
        _exit(0);  /* Discard any unflushed output. */
    }
    int status;
    assert(waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status));

    assert(try_renew(3, &lease) && lease.seconds == 600 && replies == 7);
    assert(lease.server == inet_addr("10.0.0.4"));
    assert(netcfg_prefix(lease.mask) == 20 && lease.gateway == inet_addr("10.0.0.1"));
    assert(lease.has_dns && lease.dns == inet_addr("10.0.0.3"));
    assert(!try_renew(3, &lease) && lease.seconds == 600 && replies == 8);

    /* A stale address on a disconnected eth0 must not mask a live eth1. */
    indexed = 1;
    adapters[0].info.ip = inet_addr("192.0.2.27");
    adapters[0].info.mask = inet_addr("255.255.255.0");
    view = ip_output("ip", "link", "show", 0);
    assert(strstr(view, "2: eth0: <BROADCAST,MULTICAST>"));
    assert(strstr(view, "3: eth1: <BROADCAST,MULTICAST,UP>"));
    assert(!strstr(view, "inet ") && !strstr(view, "gateway"));
    view = ip_output("ifconfig", "-a", NULL, 0);
    assert(strstr(view, "eth0: flags=<BROADCAST,MULTICAST>"));
    assert(strstr(view, "eth1: flags=<UP,BROADCAST,RUNNING,MULTICAST>"));

    netcfg_adapter_t adapter;
    assert(!netcfg_get(0, &adapter) && adapter.index == 2);
    adapters[1].info.generation++;
    assert(!apply_config(&adapter, &lease));
    adapters[1].info.generation--;
    adapters[1].preferred = 0;
    assert(netcfg_get(0, &adapter) < 0 && errno == EAGAIN);
    adapters[1].preferred = 1;
    assert(!netcfg_get(0, &adapter));
    write_error = EINVAL;
    assert(!apply_config(&adapter, &lease) && !resolver && writes == 1);
    write_error = 0;

    /* Drive the daemon through acquisition, then stop on a status error. */
    packets = replies = binds = elapsed_ns = 0;
    stop_after_config = 1;
    assert(dhcp_main() == 1 && pinned == 1 && binds == 1 && elapsed_ns == 4 * SECOND);
    assert(writes == 2 && resolver && !fclose(resolver));
    stop_after_config = 0;
    assert(!netcfg_wait_ip(&info) && info.ip == lease.ip && info.mac[5] == 2);
    view = ip_output("ip", "addr", NULL, 0);
    assert(strstr(view, "inet 192.0.2.27/24 scope global eth0"));
    assert(strstr(view, "inet 10.0.0.7/20 scope global eth1"));
    assert(strstr(view, "gateway 10.0.0.1"));
    assert(wait_for_renewal(&adapter, 20) && elapsed_ns == 14 * SECOND);

    /* A 10 ms late wake and a 10 ms link check on every poll should add
     * at most one such pair to each half-day renewal interval. */
    wake_delay = link_delay = SECOND / 100;
    for (int i = 0; i < 30; i++) {
        int64_t start = elapsed_ns;
        assert(wait_for_renewal(&adapter, 86400));
        assert(elapsed_ns - start >= 43200 * SECOND);
        assert(elapsed_ns - start <= 43200 * SECOND + wake_delay + link_delay);
    }
    link_delay = 0;

    /* A late wake past the deadline must end the wait immediately. */
    wake_delay = 9 * SECOND;
    int64_t start = elapsed_ns;
    assert(wait_for_renewal(&adapter, 20) && elapsed_ns - start == 13 * SECOND);
    wake_delay = 0;

    /* Preserve fractional progress on interruption, even without a clock. */
    for (clock_error = 0; clock_error <= 1; clock_error++) {
        start = elapsed_ns;
        interrupts = 3;
        assert(wait_for_renewal(&adapter, 20) && !interrupts);
        assert(elapsed_ns - start == 10 * SECOND);
    }
    clock_error = 0;

    start = elapsed_ns;
    adapters[1].preferred = 0;
    adapters[1].info.link = NETCFG_LINK_DOWN;
    adapters[0].preferred = 1;
    adapters[0].info.link = NETCFG_LINK_UP;
    assert(!wait_for_renewal(&adapter, 600) && elapsed_ns - start == 4 * SECOND);
    assert(!netcfg_wait_ip(&info) && info.ip == adapters[0].info.ip);
    adapters[0].info.link = NETCFG_LINK_DOWN;
    assert(netcfg_wait_ip(&info) < 0 && errno == ETIMEDOUT);
    puts("netcfg: PASS");
}
