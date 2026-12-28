/* LoricaOS DHCP client for the preferred adapter (eth0 on older kernels). */
#include <sys/socket.h>
#include <sys/time.h>
#include <fcntl.h>
#include <stdio.h>
#include <time.h>
#include "../../lib/aegis_netcfg.h"

enum { DISCOVER = 1, OFFER = 2, REQUEST = 3, ACK = 5, NAK = 6 };

typedef struct __attribute__((packed)) {
    uint8_t  op;          /* 1=BOOTREQUEST */
    uint8_t  htype;       /* 1=Ethernet */
    uint8_t  hlen;        /* 6 */
    uint8_t  hops;        /* 0 */
    uint32_t xid;         /* transaction id */
    uint16_t secs;        /* 0 */
    uint16_t flags;       /* 0x8000 = broadcast flag */
    uint32_t ciaddr;      /* client IP (0 in SELECTING) */
    uint32_t yiaddr;      /* 'your' IP (filled by server) */
    uint32_t siaddr;      /* server IP */
    uint32_t giaddr;      /* gateway IP */
    uint8_t  chaddr[16];  /* client hardware address */
    uint8_t  sname[64];   /* server name (unused) */
    uint8_t  file[128];   /* boot file (unused) */
    uint32_t magic;       /* 0x63825363 big-endian */
    uint8_t  options[308];
} dhcp_pkt_t;

_Static_assert(offsetof(dhcp_pkt_t, options) == 240, "DHCP fixed header");

typedef struct {
    uint32_t ip, mask, gateway, server, dns;
    uint32_t seconds;
    int has_dns;
} lease_t;

static uint8_t s_mac[6];

static uint32_t
make_xid(void)
{
    uint32_t x = ((uint32_t)s_mac[2] << 24) | ((uint32_t)s_mac[3] << 16) |
                 ((uint32_t)s_mac[4] <<  8) |  (uint32_t)s_mac[5];
    return x ^ (uint32_t)time(NULL);
}

/* Parse into a candidate. Unrelated or incomplete packets must not change
 * the current lease or the server used for the next renewal. */
static int
parse_options(const uint8_t *opts, size_t len, lease_t *lease)
{
    int type = 0;
    size_t i = 0;
    while (i < len) {
        uint8_t tag = opts[i++];
        if (tag == 255) return type;
        if (tag == 0) continue;
        if (i == len) return 0;
        uint8_t olen = opts[i++];
        if (olen > len - i) return 0;

        switch (tag) {
        case 1:
            if (olen == 4) memcpy(&lease->mask, opts + i, 4);
            break;
        case 3:
            if (olen >= 4) memcpy(&lease->gateway, opts + i, 4);
            break;
        case 6:
            if (olen >= 4) {
                memcpy(&lease->dns, opts + i, 4);
                lease->has_dns = 1;
            }
            break;
        case 51:
            if (olen == 4) {
                uint32_t tmp;
                memcpy(&tmp, opts + i, 4);
                lease->seconds = ntohl(tmp);
            }
            break;
        case 53:
            if (olen == 1) type = opts[i];
            break;
        case 54:
            if (olen == 4) memcpy(&lease->server, opts + i, 4);
            break;
        }
        i += olen;
    }
    return 0;
}

static void
make_packet(dhcp_pkt_t *p, uint32_t xid, uint8_t type,
            uint32_t offered_ip, uint32_t server_ip)
{
    memset(p, 0, sizeof(*p));
    p->op = 1;
    p->htype = 1;
    p->hlen = sizeof s_mac;
    p->xid = htonl(xid);
    p->flags = htons(0x8000);
    memcpy(p->chaddr, s_mac, sizeof s_mac);
    p->magic = htonl(0x63825363u);

    uint8_t *opt = p->options;
    int off = 0;
    opt[off++] = 53; opt[off++] = 1; opt[off++] = type;
    opt[off++] = 55; opt[off++] = 4;
    opt[off++] = 1; opt[off++] = 3; opt[off++] = 6; opt[off++] = 51;
    if (offered_ip) {
        opt[off++] = 50; opt[off++] = 4;
        memcpy(opt + off, &offered_ip, 4); off += 4;
    }
    if (server_ip) {
        opt[off++] = 54; opt[off++] = 4;
        memcpy(opt + off, &server_ip, 4); off += 4;
    }
    opt[off++] = 61; opt[off++] = 7; opt[off++] = 1;
    memcpy(opt + off, s_mac, 6); off += 6;
    opt[off++] = 255;
}

static int
open_udp_sock(unsigned index)
{
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return -1;

    int yes = 1;
    struct timeval tv = { 0, 500000 };  /* 500ms receive timeout */

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family      = AF_INET;
    addr.sin_port        = htons(68);
    addr.sin_addr.s_addr = INADDR_ANY;
    /* Pin broadcasts and replies before binding port 68. The legacy API
     * has one adapter and does not support SO_BINDTODEVICE. */
    char device[] = "eth0";
    if (index) device[3] += index - 1;
    if ((index && setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, device, sizeof device) < 0) ||
        setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &yes, sizeof(yes)) < 0 ||
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) < 0 ||
        bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static int
exchange(int fd, const dhcp_pkt_t *pkt, uint32_t dest, int expected,
         lease_t *lease)
{
    struct sockaddr_in dst = {
        .sin_family = AF_INET, .sin_port = htons(67), .sin_addr.s_addr = dest,
    };
    for (int retry = 0; retry < 3; retry++) {
        if (sendto(fd, pkt, sizeof *pkt, 0, (struct sockaddr *)&dst,
                   sizeof dst) != (ssize_t)sizeof *pkt) continue;
        for (;;) {
            dhcp_pkt_t reply;
            struct sockaddr_in from;
            socklen_t fromlen = sizeof from;
            ssize_t n = recvfrom(fd, &reply, sizeof reply, 0,
                                 (struct sockaddr *)&from, &fromlen);
            if (n < 0) break;
            if ((size_t)n < offsetof(dhcp_pkt_t, options) ||
                reply.op != 2 || reply.magic != pkt->magic || reply.xid != pkt->xid ||
                reply.htype != pkt->htype || reply.hlen != pkt->hlen ||
                memcmp(reply.chaddr, s_mac, sizeof s_mac)) continue;

            /* A renewal can omit unchanged network options. */
            lease_t candidate = pkt->ciaddr ? *lease : (lease_t){
                .mask = htonl(0xffffff00u), .seconds = 3600,
            };
            candidate.ip = reply.yiaddr;
            int type = parse_options(reply.options, (size_t)n - offsetof(dhcp_pkt_t, options),
                                     &candidate);
            if (expected == ACK && type == NAK) return 0;
            if (type != expected || !candidate.ip) continue;
            if (!candidate.server)
                candidate.server = expected == OFFER ? from.sin_addr.s_addr : lease->server;
            *lease = candidate;
            return 1;
        }
    }
    return 0;
}

static int
try_acquire(int fd, lease_t *lease)
{
    uint32_t xid = make_xid();
    dhcp_pkt_t pkt;
    make_packet(&pkt, xid, DISCOVER, 0, 0);
    if (!exchange(fd, &pkt, INADDR_BROADCAST, OFFER, lease)) return 0;
    make_packet(&pkt, xid, REQUEST, lease->ip, lease->server);
    return exchange(fd, &pkt, INADDR_BROADCAST, ACK, lease);
}

static int
try_renew(int fd, lease_t *lease)
{
    dhcp_pkt_t pkt;
    /* Renew by unicast with ciaddr instead of options 50 and 54. */
    make_packet(&pkt, make_xid(), REQUEST, 0, 0);
    pkt.flags = 0;
    pkt.ciaddr = lease->ip;
    return exchange(fd, &pkt, lease->server, ACK, lease);
}

static int
write_resolv_conf(const char *dns)
{
    int fd = open("/etc/resolv.conf", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return -1;
    int failed = (dns && dprintf(fd, "nameserver %s\n", dns) < 0) ||
                 dprintf(fd, "nameserver 1.1.1.1\nnameserver 8.8.8.8\n") < 0;
    return close(fd) < 0 || failed ? -1 : 0;
}

static int
same_link(const netcfg_adapter_t *adapter)
{
    if (!adapter->index) return 1;
    netcfg_adapter_t current;
    return netcfg_get(0, &current) == 0 && current.index == adapter->index &&
           current.info.link != NETCFG_LINK_DOWN &&
           current.info.generation == adapter->info.generation &&
           !memcmp(current.info.mac, adapter->info.mac, sizeof current.info.mac) &&
           current.metric == adapter->metric;
}

static int
wait_for_renewal(const netcfg_adapter_t *adapter, unsigned seconds)
{
    /* Count late wakes and link checks toward the half-lease interval.
     * If the monotonic clock fails, nanosleep still reports the unslept
     * fraction after an interruption. */
    const int64_t second = 1000000000;
    int64_t left = (seconds < 2 ? 1 : seconds / 2) * second;
    struct timespec last, now;
    int timed = clock_gettime(CLOCK_MONOTONIC, &last) == 0;
    while (left > 0) {
        int64_t step = adapter->index && left > 4 * second ? 4 * second : left;
        struct timespec delay = { step / second, step % second }, rem;
        if (nanosleep(&delay, &rem) < 0) {
            if (errno != EINTR) return 0;
            step -= rem.tv_sec * second + rem.tv_nsec;
        }
        if (!same_link(adapter)) return 0;
        if (timed && clock_gettime(CLOCK_MONOTONIC, &now) == 0) {
            step = (now.tv_sec - last.tv_sec) * second + now.tv_nsec - last.tv_nsec;
            last = now;
        } else timed = 0;
        left -= step;
    }
    return 1;
}

static int
apply_config(const netcfg_adapter_t *adapter, const lease_t *lease)
{
    if (!same_link(adapter)) return 0;
    if (netcfg_set(*adapter, lease->ip, lease->mask, lease->gateway) < 0) {
        perror("[DHCP] netcfg set");
        return 0;
    }

    char ip[INET_ADDRSTRLEN], gw[INET_ADDRSTRLEN], dns[INET_ADDRSTRLEN];
    inet_ntop(AF_INET, &lease->ip, ip, sizeof ip);
    inet_ntop(AF_INET, &lease->gateway, gw, sizeof gw);
    if (lease->has_dns) inet_ntop(AF_INET, &lease->dns, dns, sizeof dns);
    if (write_resolv_conf(lease->has_dns ? dns : NULL) < 0) {
        perror("[DHCP] /etc/resolv.conf");
        return 0;
    }
    dprintf(2, "[DHCP] acquired %s/%d gw %s lease %us%s%s\n",
            ip, netcfg_prefix(lease->mask), gw, lease->seconds,
            lease->has_dns ? " dns " : "", lease->has_dns ? dns : "");
    return 1;
}

int
main(void)
{
    unsigned delay = 4;
    for (;;) {
        netcfg_adapter_t adapter;
        if (netcfg_get(0, &adapter) < 0) {
            if (errno != ENODEV && errno != EAGAIN) {
                perror("[DHCP] netcfg get");
                return 1;
            }
            sleep(4);
            continue;
        }
        if (!netcfg_has_mac(&adapter.info) || adapter.info.link == NETCFG_LINK_DOWN) {
            sleep(4);
            continue;
        }
        memcpy(s_mac, adapter.info.mac, sizeof s_mac);

        int fd = open_udp_sock(adapter.index);
        lease_t lease = {0};
        if (fd < 0 || !try_acquire(fd, &lease) || !apply_config(&adapter, &lease)) {
            if (fd >= 0) close(fd);
            dprintf(2, "[DHCP] retry in %us\n", delay);
            sleep(delay);
            if (delay < 32) delay *= 2;
            continue;
        }

        delay = 4;
        while (wait_for_renewal(&adapter, lease.seconds)) {
            lease_t previous = lease;
            if (!try_renew(fd, &lease)) break;
            if ((previous.ip != lease.ip || previous.mask != lease.mask ||
                 previous.gateway != lease.gateway || previous.dns != lease.dns ||
                 previous.has_dns != lease.has_dns) && !apply_config(&adapter, &lease))
                break;
            dprintf(2, "[DHCP] renewed lease\n");
        }
        dprintf(2, "[DHCP] restarting lease acquisition\n");
        close(fd);
    }
}
