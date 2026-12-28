#ifndef LORICA_AEGIS_NETCFG_H
#define LORICA_AEGIS_NETCFG_H

#include <arpa/inet.h>
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>

/* Addresses are in network byte order. Older kernels zeroed the link and
 * generation bytes. A configured address can survive a carrier loss. */
enum { NETCFG_LINK_UNKNOWN, NETCFG_LINK_DOWN, NETCFG_LINK_UP };
typedef struct {
    uint8_t  mac[6];
    uint8_t  link;
    uint8_t  generation;
    uint32_t ip;
    uint32_t mask;
    uint32_t gateway;
} netcfg_info_t;
_Static_assert(sizeof(netcfg_info_t) == 20 && offsetof(netcfg_info_t, ip) == 8,
               "sys_netcfg(1) ABI");

#define SYS_NETCFG 500
#define NETCFG_MAX 4

typedef struct {
    netcfg_info_t info;
    uint32_t metric;
    uint8_t index, wireless, preferred, reserved;
} netcfg_adapter_t;
_Static_assert(sizeof(netcfg_adapter_t) == 28, "sys_netcfg(6/7) ABI");

/* Index 0 requests the preferred adapter. Aegis 1.6 returns EINVAL for
 * unknown operations and only supports eth0. Mark that result with index
 * zero so callers keep using the legacy socket and write APIs together. */
static inline long netcfg_get(unsigned index, netcfg_adapter_t *row)
{
    if (syscall(SYS_NETCFG, 6L, (long)row, (long)index, (long)sizeof *row) < 0) {
        if (errno != EINVAL || index > 1) return -1;
        memset(row, 0, sizeof *row);
        return syscall(SYS_NETCFG, 1L, (long)&row->info, 0L, 0L);
    }
    if (!row->index || row->index > NETCFG_MAX || (index && row->index != index)) {
        errno = EIO;
        return -1;
    }
    /* Earlier indexed kernels can resample carrier between selection and
     * reporting. Retry if the chosen interface lost preference meanwhile. */
    if (!index && !row->preferred) {
        errno = EAGAIN;
        return -1;
    }
    return 0;
}

/* Keep the observed MAC, link generation and route metric. Never retry
 * an indexed write against eth0, even if the assignment returns EINVAL. */
static inline long netcfg_set(netcfg_adapter_t row, uint32_t ip, uint32_t mask,
                              uint32_t gateway)
{
    if (!row.index)
        return syscall(SYS_NETCFG, 0L, (long)ip, (long)mask, (long)gateway);
    row.info.ip = ip;
    row.info.mask = mask;
    row.info.gateway = gateway;
    return syscall(SYS_NETCFG, 7L, (long)&row, 0L, (long)sizeof row);
}

static inline int netcfg_has_mac(const netcfg_info_t *info)
{
    static const uint8_t zero[6] = {0};
    return memcmp(info->mac, zero, sizeof zero) != 0;
}

/* Both TCP diagnostics wait up to 30 seconds for the interface and DHCP. */
static inline int netcfg_wait_ip(netcfg_info_t *info)
{
    netcfg_adapter_t row;
    for (int i = 0; i < 30; i++) {
        if (netcfg_get(0, &row) == 0) {
            *info = row.info;
            if (info->ip && info->link != NETCFG_LINK_DOWN) return 0;
        } else if (errno != ENODEV && errno != EAGAIN) {
            return -1;
        }
        sleep(1);
    }
    errno = ETIMEDOUT;
    return -1;
}

static inline int netcfg_prefix(uint32_t mask)
{
    uint32_t m = ntohl(mask);
    int n = 0;
    while (m & 0x80000000u) { n++; m <<= 1; }
    return n;
}

#endif
