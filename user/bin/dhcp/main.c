/* LoricaOS IPv4 service. Vigil grants NET_SOCKET and NET_ADMIN.
 * One event loop, independent leases, one system resolver.
 * All deadlines are monotonic milliseconds; chronos can step the wall clock. */
#include <arpa/inet.h>
#include <errno.h>
#include <poll.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "../../lib/netcfg.h"
#include "../../lib/network_profile.h"

enum { DISCOVER = 1, OFFER = 2, REQUEST = 3, ACK = 5, NAK = 6 };
enum { MAX_DNS = 3, LINK_MS = 250, PROFILE_MS = 2000 };
#define RESOLV_CONF "/etc/resolv.conf"

typedef struct __attribute__((packed)) {
    uint8_t op, htype, hlen, hops;
    uint32_t xid;
    uint16_t secs, flags;
    uint32_t ciaddr, yiaddr, siaddr, giaddr;
    uint8_t chaddr[16], sname[64], file[128];
    uint32_t magic;
    uint8_t options[308];
} dhcp_pkt_t;
_Static_assert(offsetof(dhcp_pkt_t, options) == 240, "BOOTP header and cookie");

typedef struct {
    uint32_t ip, mask, gateway, dns[MAX_DNS]; /* network byte order */
} config_t;

typedef struct {
    config_t config;
    uint32_t server;
    uint32_t seconds, t1, t2; /* host byte order */
} lease_t;

typedef enum { IDLE, SELECTING, REQUESTING, BOUND, RENEWING, REBINDING } phase_t;

typedef struct {
    netcfg_info_t net;
    network_profile_t profile;
    uint32_t dns[MAX_DNS], metric;
    unsigned index;
    int wireless;
    int ready, fd;
    const char *error;
    int64_t check_at, profile_at;

    phase_t state;
    uint32_t xid;
    lease_t lease; /* selected offer until the first ACK */
    int tries;
    int64_t send_at, requested_at, renew_at, rebind_at, expire_at;
} client_t;

static struct {
    client_t clients[NETCFG_MAX];
    unsigned count;
    uint32_t published_dns[MAX_DNS];
    int resolver_known;
} service;

static int64_t
now_ms(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) < 0) return -1;
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void
warn_once(client_t *c, const char *message)
{
    if (!c->error || strcmp(c->error, message))
        dprintf(2, "[DHCP] %s\n", message);
    c->error = message;
}

static int
prefix_len(uint32_t mask)
{
    uint32_t m = ntohl(mask);
    int n = 0;
    while (m & 0x80000000u) { n++; m <<= 1; }
    return m ? -1 : n;
}

static int
unicast(uint32_t addr)
{
    unsigned first = ntohl(addr) >> 24;
    return first && first != 127 && first < 224;
}

/* Parse into a candidate, never the live lease. A truncated option list,
 * including one cut off by recvfrom, cannot produce a message type. */
static lease_t
parse_options(const uint8_t *opts, int len, uint8_t *msg_type_out)
{
    lease_t lease = {0};
    uint8_t type = 0;
    int dns = 0;
    *msg_type_out = 0;
    for (int i = 0; i < len;) {
        int tag = opts[i++];
        if (!tag) continue;
        if (tag == 255) {
            *msg_type_out = type;
            break;
        }
        if (i == len) break;
        int n = opts[i++];
        if (n > len - i) break;
        const uint8_t *value = opts + i;
        i += n;
        if (tag == 53) {
            if (n != 1 || type || !*value) break;
            type = *value;
        } else if (tag == 3 || tag == 6) {
            if (!n || n % 4) break;
            for (int j = 0; j < n; j += 4) {
                uint32_t ip;
                memcpy(&ip, value + j, 4);
                if (!unicast(ip)) continue;
                if (tag == 3 && !lease.config.gateway) lease.config.gateway = ip;
                if (tag == 6 && dns < MAX_DNS) lease.config.dns[dns++] = ip;
            }
        } else if (tag == 1 || tag == 51 || tag == 54 || tag == 58 || tag == 59) {
            if (n != 4) break;
            uint32_t v;
            memcpy(&v, value, 4);
            if (tag == 1) {
                if (prefix_len(v) <= 0) break;
                lease.config.mask = v;
            } else if (tag == 54) {
                if (lease.server || !unicast(v)) break;
                lease.server = v;
            } else if (tag == 51) lease.seconds = ntohl(v);
            else if (tag == 58) lease.t1 = ntohl(v);
            else lease.t2 = ntohl(v);
        }
    }
    return lease;
}

/* Always rename a complete file, including an empty one for no DNS. Aegis
 * ext2 unlink does not distinguish a missing destination from EPERM. */
static int
write_resolv_conf(const uint32_t dns[MAX_DNS])
{
    if (service.resolver_known && !memcmp(service.published_dns, dns, sizeof(service.published_dns)))
        return 0;

    char data[MAX_DNS * 32];
    size_t len = 0;
    for (int i = 0; i < MAX_DNS && dns[i]; i++) {
        char ip[INET_ADDRSTRLEN];
        if (!inet_ntop(AF_INET, &dns[i], ip, sizeof(ip))) return -1;
        int n = snprintf(data + len, sizeof(data) - len, "nameserver %s\n", ip);
        if (n < 0 || (size_t)n >= sizeof(data) - len) return -1;
        len += n;
    }
    char tmp[] = RESOLV_CONF ".dhcp.XXXXXX";
    int fd = mkstemp(tmp);
    if (fd < 0) return -1;
    size_t pos = 0;
    while (pos < len) {
        ssize_t n = write(fd, data + pos, len - pos);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        pos += (size_t)n;
    }
    int ok = pos == len && fchmod(fd, 0644) == 0 && fsync(fd) == 0;
    if (!ok || rename(tmp, RESOLV_CONF)) {
        close(fd);
        unlink(tmp);
        return -1;
    }
    /* On Aegis a root-file fsync drains the owning filesystem, including
     * the rename. Keep that descriptor open through publication. */
    service.resolver_known = 0;
    int synced = fsync(fd) == 0;
    if (close(fd) || !synced) return -1;
    memcpy(service.published_dns, dns, sizeof(service.published_dns));
    service.resolver_known = 1;
    return 0;
}

/* Never let a late reply on a secondary LAN overwrite the default's DNS.
 * Do not mix name servers from independent networks, even when the selected
 * network offers none. Use the same route decision as the kernel. */
static int publish_dns(void)
{
    if (service.count <= 1) return write_resolv_conf(service.clients[0].dns);
    netcfg_adapter_t preferred;
    if (netcfg_adapter(0,&preferred) || !preferred.index ||
        preferred.index > service.count) return -1;
    client_t *owner = &service.clients[preferred.index-1];
    if (preferred.info.link == NET_LINK_DOWN || !preferred.info.ip ||
        memcmp(owner->net.mac,preferred.info.mac,6))
        return write_resolv_conf((uint32_t[MAX_DNS]){0});
    return write_resolv_conf(owner->dns);
}

static int
set_address(client_t *c, const config_t *config)
{
    uint32_t metric = c->profile.metric ? c->profile.metric : NETCFG_METRIC;
    if (c->net.ip == config->ip && c->net.mask == config->mask &&
        c->net.gateway == config->gateway && (!c->index || c->metric == metric)) return 0;
    netcfg_adapter_t row = {.info=c->net, .index=c->index, .metric=metric};
    row.info.ip=config->ip;
    row.info.mask=config->mask;
    row.info.gateway=config->gateway;
    long rc = c->index ? syscall(SYS_NETCFG,7,(long)&row,0,(int)sizeof row) :
        syscall(SYS_NETCFG,0,(long)config->ip,(long)config->mask,(long)config->gateway);
    if (rc < 0) {
        warn_once(c, "cannot set IPv4 configuration");
        return -1;
    }
    c->net = row.info;
    c->metric = metric;
    return 0;
}

static void
close_socket(client_t *c)
{
    if (c->fd >= 0) close(c->fd);
    c->fd = -1;
}

static void
stop_dhcp(client_t *c)
{
    close_socket(c);
    c->ready = 0;
    c->state = IDLE;
    c->lease = (lease_t){0};
}

/* Always attempt both cleanups. No lease is usable after a NAK, expiry,
 * carrier loss, change of profile/interface, or partially failed configuration. */
static int
deconfigure(client_t *c)
{
    stop_dhcp(c);
    const config_t empty = {0};
    int rc = set_address(c, &empty);
    memset(c->dns,0,sizeof c->dns);
    if (publish_dns() < 0) {
        warn_once(c, "cannot clear resolver configuration");
        rc = -1;
    }
    return rc;
}

static int
apply_config(client_t *c, const config_t *config)
{
    uint32_t override[MAX_DNS] = { c->profile.dns };
    if (set_address(c, config) == 0) {
        memcpy(c->dns,override[0] ? override : config->dns,sizeof c->dns);
        if (publish_dns() == 0) {
            c->error = NULL;
            return 0;
        }
        warn_once(c, "cannot publish resolver configuration");
    }
    deconfigure(c);
    return -1;
}

static void
begin(client_t *c, phase_t state, int64_t now)
{
    if (state != REQUESTING) c->xid++;
    c->state = state;
    c->tries = 0;
    c->send_at = now;
}

static void
check_interface(client_t *c, int64_t now)
{
    netcfg_info_t net = {0};
    netcfg_adapter_t row = {0};
    const char *problem = NULL;
    int rc = c->index ? netcfg_adapter(c->index,&row) : netcfg_read(&net);
    if (rc < 0 || (c->index && row.index != c->index)) {
        problem = errno == ENODEV ? "no interface" : "cannot read interface";
        net = c->net; /* still retract any configuration we installed */
    } else if (c->index) {
        net=row.info;
        c->metric=row.metric;
        c->wireless=row.wireless;
    }
    if (!problem && !memcmp(net.mac, (uint8_t[6]){0}, 6)) {
        problem = "no interface";
    }

    /* Old kernels report UNKNOWN in the former padding. Compare generations
     * for the same adapter only: two UP samples can hide a disconnect. */
    int same_mac = !memcmp(c->net.mac, net.mac, 6);
    int known = !problem && (net.link == NET_LINK_UP || net.link == NET_LINK_DOWN);
    int flap = same_mac && c->net.link == NET_LINK_UP && net.link == NET_LINK_UP &&
               c->net.generation != net.generation;
    int changed = !same_mac || c->net.link != net.link || flap;
    c->check_at = now + (known ? LINK_MS : PROFILE_MS);
    if (!problem && !changed && now < c->profile_at) {
        if (c->profile_at < c->check_at) c->check_at = c->profile_at;
        return;
    }
    if (known && changed) {
        if (flap) dprintf(2, "[DHCP] link down\n");
        dprintf(2, "[DHCP] link %s\n", net.link == NET_LINK_UP ? "up" : "down");
    }

    /* Only reread policy on the slower timer or an interface event: a profile
     * saved while disconnected must take effect before we reconnect. */
    c->profile_at = now + PROFILE_MS;
    network_profile_t p = {0};
    if (!problem && (network_profile_load_for(net.mac,c->wireless,&p) < 0 ||
                     (p.mode != PROFILE_DHCP && p.mode != PROFILE_STATIC &&
                      p.mode != PROFILE_OFF))) {
        problem = c->wireless ? "cannot load Wi-Fi profile" : "cannot load wired profile";
    }
    /* Only a missing profile defaults to DHCP. Invalid or unreadable settings
     * use the same cleanup as OFF, without reporting a successful change. */
    if (problem) p = (network_profile_t){ .mode = PROFILE_OFF };

    int same = c->ready && same_mac && (!flap || p.mode == PROFILE_OFF) &&
               c->net.ip == net.ip && c->net.mask == net.mask &&
               c->net.gateway == net.gateway && c->profile.mode == p.mode &&
               c->profile.ip == p.ip && c->profile.mask == p.mask &&
               c->profile.gateway == p.gateway;
    c->net = net;
    int policy_changed = c->profile.dns != p.dns || c->profile.metric != p.metric;
    c->profile = p;
    if (p.mode == PROFILE_OFF) {
        if (!same && deconfigure(c) < 0) return;
        if (problem) {
            warn_once(c, problem);
        } else if (!same || c->error) {
            dprintf(2, "[DHCP] disabled\n");
            c->error = NULL;
        }
    } else if (net.link == NET_LINK_DOWN) {
        /* Leave ready clear so even an unchanged profile restarts on link-up. */
        deconfigure(c);
        return;
    } else if (same && !policy_changed) {
        return;
    } else if (same && p.mode == PROFILE_DHCP) {
        /* DNS and route preference can change without replacing a lease. */
        if (c->state == BOUND || c->state == RENEWING || c->state == REBINDING)
            apply_config(c, &c->lease.config);
        return;
    } else if (p.mode == PROFILE_STATIC) {
        if (flap) {
            if (deconfigure(c) < 0) return;
        } else stop_dhcp(c);
        config_t config = { .ip = p.ip, .mask = p.mask, .gateway = p.gateway };
        if (apply_config(c, &config) < 0) return;
        char ip[INET_ADDRSTRLEN];
        inet_ntop(AF_INET, &p.ip, ip, sizeof(ip));
        dprintf(2, "[DHCP] static %s/%d dev %s\n", ip, prefix_len(p.mask),netcfg_name(c->index));
    } else {
        if (deconfigure(c) < 0) return;
        begin(c, SELECTING, now);
    }
    c->ready = 1;
}

static int
open_udp_sock(unsigned index)
{
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return -1;
    int yes = 1;
    struct sockaddr_in addr = { .sin_family = AF_INET, .sin_port = htons(68) };
    /* Aegis follows Linux SO_BINDTODEVICE (25). Bind before claiming :68
     * so DHCP replies on another adapter cannot enter this receive queue. */
    if ((index && setsockopt(fd,SOL_SOCKET,25,netcfg_name(index),5) < 0) ||
        setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &yes, sizeof(yes)) < 0 ||
        bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static int
send_packet(client_t *c)
{
    dhcp_pkt_t pkt = {
        .op = 1, .htype = 1, .hlen = 6, .xid = htonl(c->xid),
        .magic = htonl(0x63825363u)
    };
    memcpy(pkt.chaddr, c->net.mac, 6);
    if (c->state == SELECTING || c->state == REQUESTING)
        pkt.flags = htons(0x8000);
    else
        pkt.ciaddr = c->lease.config.ip;

    uint8_t opts[] = { 53, 1, c->state == SELECTING ? DISCOVER : REQUEST,
                       55, 6, 1, 3, 6, 51, 58, 59, 61, 7, 1 };
    memcpy(pkt.options, opts, sizeof(opts));
    uint8_t *out = pkt.options + sizeof(opts);
    memcpy(out, c->net.mac, 6);
    out += 6;
    if (c->state == REQUESTING) {
        *out++ = 50; *out++ = 4;
        memcpy(out, &c->lease.config.ip, 4); out += 4;
        *out++ = 54; *out++ = 4;
        memcpy(out, &c->lease.server, 4); out += 4;
    }
    *out = 255;

    struct sockaddr_in dst = { .sin_family = AF_INET, .sin_port = htons(67) };
    dst.sin_addr.s_addr = c->state == RENEWING ? c->lease.server : INADDR_BROADCAST;
    return sendto(c->fd, &pkt, sizeof(pkt), 0, (struct sockaddr *)&dst,
                  sizeof(dst)) == (ssize_t)sizeof(pkt) ? 0 : -1;
}

static void
accept_lease(client_t *c, lease_t *lease, int64_t now)
{
    int64_t duration = (int64_t)lease->seconds * 1000;
    int64_t t1 = lease->t1 ? (int64_t)lease->t1 * 1000 : duration / 2;
    int64_t t2 = lease->t2 ? (int64_t)lease->t2 * 1000 : duration * 7 / 8;
    if (t1 >= t2 || t2 >= duration) {
        t1 = duration / 2;
        t2 = duration * 7 / 8;
    }
    if (lease->seconds == UINT32_MAX) {
        c->renew_at = c->rebind_at = c->expire_at = INT64_MAX;
    } else {
        if (now >= c->requested_at + duration) return;
        c->renew_at = c->requested_at + t1;
        c->rebind_at = c->requested_at + t2;
        c->expire_at = c->requested_at + duration;
    }
    if (apply_config(c, &lease->config) < 0) return;
    /* Legacy sys_netcfg may wait for the gateway's ARP response. A short lease
     * must still be live by the time we announce it. */
    now = now_ms();
    if (now < 0 || now >= c->expire_at) {
        warn_once(c, "lease no longer valid after configuration");
        deconfigure(c);
        return;
    }
    char ip[INET_ADDRSTRLEN], gw[INET_ADDRSTRLEN];
    inet_ntop(AF_INET, &lease->config.ip, ip, sizeof(ip));
    inet_ntop(AF_INET, &lease->config.gateway, gw, sizeof(gw));
    dprintf(2, "[DHCP] %s %s/%d gw %s lease %us dev %s\n",
            c->state == REQUESTING ? "acquired" : "renewed", ip,
            prefix_len(lease->config.mask), gw, lease->seconds, netcfg_name(c->index));
    c->lease = *lease;
    c->state = BOUND;
    close_socket(c);
}

static void
receive_packet(client_t *c, int64_t now)
{
    dhcp_pkt_t pkt;
    struct sockaddr_in from = {0};
    socklen_t fromlen = sizeof(from);
    ssize_t n = recvfrom(c->fd, &pkt, sizeof(pkt), MSG_DONTWAIT,
                         (struct sockaddr *)&from, &fromlen);
    if (n < 0) {
        if (errno != EINTR && errno != EAGAIN && errno != EWOULDBLOCK) {
            warn_once(c, "receive failed; retrying");
            close_socket(c);
        }
        return;
    }
    int header = (int)offsetof(dhcp_pkt_t, options);
    if (n < header || fromlen < sizeof(from) || from.sin_family != AF_INET ||
        from.sin_port != htons(67) || pkt.op != 2 || pkt.htype != 1 ||
        pkt.hlen != 6 || pkt.magic != htonl(0x63825363u) ||
        pkt.xid != htonl(c->xid) || memcmp(pkt.chaddr, c->net.mac, 6)) return;

    uint8_t type;
    lease_t candidate = parse_options(pkt.options, (int)n - header, &type);
    /* Option 54 identifies the server even through a relay. */
    if (!type || !candidate.server) return;
    /* A reply queued before disconnect can beat the next carrier poll. */
    if (c->net.link == NET_LINK_UP) {
        check_interface(c, now);
        if (c->fd < 0) return; /* transaction cancelled */
    }
    candidate.config.ip = pkt.yiaddr;
    if (c->state == SELECTING) {
        if (type != OFFER || !unicast(pkt.yiaddr)) return;
        c->lease = candidate;
        begin(c, REQUESTING, now);
        return;
    }
    if (c->state != REBINDING && candidate.server != c->lease.server) return;
    if (type == NAK) {
        warn_once(c, "lease rejected (NAK); restarting");
        deconfigure(c);
        return;
    }
    if (type != ACK || !candidate.seconds) return;
    if (!pkt.yiaddr && c->state != REQUESTING)
        candidate.config.ip = c->lease.config.ip;
    if (candidate.config.ip != c->lease.config.ip) return;
    /* A missing mask can reuse the negotiated subnet. Omitted router and
     * resolver options, on the other hand, withdraw those settings. */
    if (!candidate.config.mask) candidate.config.mask = c->lease.config.mask;
    uint32_t hosts = ~candidate.config.mask;
    uint32_t host = candidate.config.ip & hosts;
    if (!candidate.config.mask || (ntohl(hosts) > 1 && (!host || host == hosts))) return;
    accept_lease(c, &candidate, now);
}

/* Never discard an unexpired lease merely because a socket or server failed.
 * T2/expiry take priority over retries, including on very short leases. */
static int64_t
advance(client_t *c, int64_t now)
{
    if (now >= c->check_at) check_interface(c, now);
    if (c->state == IDLE) return c->check_at;
    int64_t deadline = c->check_at;
    if (c->state == BOUND || c->state == RENEWING || c->state == REBINDING) {
        if (now >= c->expire_at) {
            warn_once(c, "lease expired; restarting");
            deconfigure(c);
            return c->check_at;
        }
        if (now >= c->rebind_at && c->state != REBINDING)
            begin(c, REBINDING, now);
        else if (now >= c->renew_at && c->state == BOUND)
            begin(c, RENEWING, now);
        int64_t next = c->state == BOUND ? c->renew_at :
                       c->state == RENEWING ? c->rebind_at : c->expire_at;
        if (next < deadline) deadline = next;
        if (c->state == BOUND) return deadline;
    }
    if (now >= c->send_at) {
        if (c->tries >= 3 && c->state == REQUESTING) {
            if (c->fd >= 0) warn_once(c, "no lease; retrying");
            begin(c, SELECTING, now);
        } else if (c->tries == 3 && c->state == SELECTING && c->fd >= 0) {
            warn_once(c, "no offer; retrying");
        }
        if (c->fd < 0) c->fd = open_udp_sock(c->index);
        if (c->fd < 0 || send_packet(c) < 0) {
            warn_once(c, "cannot send DHCP packet; retrying");
            close_socket(c);
        } else if (c->state != SELECTING) {
            c->requested_at = now;
        }
        c->send_at = now + (1000 << c->tries);
        if (c->tries < 5) c->tries++;
    }
    return c->send_at < deadline ? c->send_at : deadline;
}

static void
wait_for_event(int64_t deadline)
{
    int64_t now = now_ms();
    if (now < 0 || now >= deadline) return;
    int wait = (int)(deadline - now); /* at most PROFILE_MS */
    struct pollfd fds[NETCFG_MAX];
    client_t *owners[NETCFG_MAX];
    unsigned n=0;
    for (unsigned i=0; i<service.count; ++i) {
        client_t *c=&service.clients[i];
        if (c->fd < 0) continue;
        owners[n]=c;
        fds[n++]=(struct pollfd){.fd=c->fd,.events=POLLIN};
    }
    if (!n) {
        struct timespec delay = { wait / 1000, (wait % 1000) * 1000000L };
        nanosleep(&delay, NULL);
        return;
    }
    /* Aegis poll has 10 ms ticks. Recompute the deadline after each wake
     * (even unrelated traffic or EINTR) and never block in recvfrom. */
    int rc = poll(fds, n, wait < 10 ? 10 : wait);
    if (rc == 0 || (rc < 0 && errno == EINTR)) return;
    for (unsigned i=0; i<n; ++i) {
        if (rc >= 0 && !fds[i].revents) continue;
        client_t *c=owners[i];
        if (rc < 0 || !(fds[i].revents & POLLIN)) {
            warn_once(c, "socket wait failed; retrying");
            close_socket(c);
            continue;
        }
        now=now_ms();
        if (now >= 0 && now < deadline) receive_packet(c,now);
    }
}

int
main(void)
{
    uint32_t seed = (uint32_t)now_ms() ^ ((uint32_t)getpid() << 16);
    int64_t discover_at=0;
    for (;;) {
        int64_t now = now_ms();
        if (now < 0) {
            dprintf(2,"[DHCP] monotonic clock unavailable\n");
            for (unsigned i=0; i<service.count; ++i) deconfigure(&service.clients[i]);
            return 1;
        }
        /* Devices are registered for the lifetime of a boot. Discover
         * late registrations without disturbing existing clients. */
        if (now >= discover_at) {
            discover_at=now+PROFILE_MS;
            while (service.count < NETCFG_MAX) {
                netcfg_adapter_t row;
                if (netcfg_adapter(service.count+1,&row)) break;
                client_t *c=&service.clients[service.count++];
                *c=(client_t){.fd=-1, .index=row.index, .xid=seed ^ (row.index<<24)};
                if (!row.index) break;
            }
            if (!service.count) {
                warn_once(&service.clients[0],"no interface");
                publish_dns();
            }
        }
        int64_t deadline=discover_at;
        for (unsigned i=0; i<service.count; ++i) {
            int64_t due=advance(&service.clients[i], now);
            if (due < deadline) deadline=due;
        }
        wait_for_event(deadline);
    }
}
