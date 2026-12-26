/* Read-only Aegis sys_netcfg: primary carrier, IPv4 and cached Wi-Fi state.
 * None of these is an internet reachability test. */
#ifndef LORICA_NETCFG_H
#define LORICA_NETCFG_H

#include <errno.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>

enum { SYS_NETCFG = 500 };
/* Two formerly zero bytes: old kernels and unsupported NICs read as
 * unknown. The transition counter wraps; compare only for a change. */
enum { NET_LINK_UNKNOWN = 0, NET_LINK_DOWN = 1, NET_LINK_UP = 2 };
typedef struct {
    uint8_t mac[6], link, generation;
    uint32_t ip, mask, gateway; /* network byte order */
} netcfg_info_t;
_Static_assert(sizeof(netcfg_info_t) == 20, "netcfg ABI");

static inline int netcfg_read(netcfg_info_t *info)
{
    return syscall(SYS_NETCFG, 1, (long)info, 0, 0);
}

enum { NETCFG_MAX = 4, NETCFG_METRIC = 100 };
typedef struct {
    netcfg_info_t info;
    uint32_t metric;
    uint8_t index, wireless, preferred, reserved;
} netcfg_adapter_t;
_Static_assert(sizeof(netcfg_adapter_t) == 28, "netcfg adapter ABI");

/* Zero selects the preferred adapter, 1..4 select eth0..eth3. An old
 * kernel only supports eth0; index zero on return identifies that ABI. */
static inline int netcfg_adapter(unsigned index, netcfg_adapter_t *out)
{
    netcfg_adapter_t a = {0};
    if (index > NETCFG_MAX) { errno=EINVAL; return -1; }
    if (syscall(SYS_NETCFG,6,(long)&a,(int)index,(int)sizeof a) < 0) {
        if (errno != EINVAL && errno != ENOSYS) return -1;
        if (index > 1) { errno=ENODEV; return -1; }
        if (netcfg_read(&a.info)) return -1;
        a.preferred=1;
        a.metric=NETCFG_METRIC;
    } else if (!a.index || a.index > NETCFG_MAX || (index && index != a.index) ||
               a.wireless > 1 || a.preferred > 1 || a.reserved || !a.metric ||
               a.metric > 65535 || a.info.link > NET_LINK_UP) {
        errno=EIO;
        return -1;
    }
    *out=a;
    return 0;
}

static inline const char *netcfg_name(unsigned index)
{
    static const char *const names[]={"eth0","eth0","eth1","eth2","eth3"};
    return index<=NETCFG_MAX ? names[index] : "?";
}

static inline unsigned netcfg_index(const char *name)
{
    for (unsigned i=1; i<=NETCFG_MAX; ++i)
        if (!strcmp(name,netcfg_name(i))) return i;
    return 0;
}

/* Passive kernel lookup; never sends a packet. */
static inline int netcfg_route(uint32_t destination)
{
    long rc = syscall(SYS_NETCFG,8,(long)destination,0,0);
    if (rc < 0) return -1;
    if (!rc || rc > NETCFG_MAX) { errno=EIO; return -1; }
    return (int)rc;
}

static inline int netcfg_has_route(const netcfg_info_t *info, uint32_t destination)
{
    return info->link != NET_LINK_DOWN && info->ip && (info->gateway ||
           (info->ip & info->mask) == (destination & info->mask));
}

static inline const char *netcfg_carrier(const netcfg_info_t *info)
{
    return info->link == NET_LINK_UP ? "up" :
           info->link == NET_LINK_DOWN ? "down" : "unknown";
}

/* sys_netcfg(2) returns a count, including zero for an empty cache.
 * It does not start a scan. ENODEV means no supported adapter; kernels
 * built without the Wi-Fi operations currently return EINVAL. */
enum { NETCFG_WIFI_MAX = 24 };
typedef struct {
    char ssid[33];
    uint8_t channel, sec, connected, association;
} netcfg_wifi_t;
_Static_assert(sizeof(netcfg_wifi_t) == 37, "netcfg Wi-Fi ABI");

static inline int netcfg_wifi_read(netcfg_wifi_t wifi[NETCFG_WIFI_MAX])
{
    long count = syscall(SYS_NETCFG, 2, (long)wifi, NETCFG_WIFI_MAX, 0);
    if (count < 0) return -1;
    if (count > NETCFG_WIFI_MAX) {
        errno = EIO;
        return -1;
    }
    for (int i = 0; i < count; ++i) {
        wifi[i].ssid[32] = 0;
        if (wifi[i].sec > 1 || wifi[i].connected > 1) {
            errno = EIO;
            return -1;
        }
    }
    return (int)count;
}
#endif
