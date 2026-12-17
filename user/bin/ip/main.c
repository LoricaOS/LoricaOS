/* ip / ifconfig — show network interface configuration.
 *
 * A single binary packaged as both /bin/ip and /bin/ifconfig. The output
 * format is chosen from argv[0]: "ifconfig" prints the classic net-tools
 * layout, anything else prints the iproute2-style `ip addr` layout.
 *
 * Config is read via sys_netcfg (NET_SOCKET), one row per adapter. All
 * addresses are in network byte order, so the raw bytes are already the
 * dotted-quad in order (see user/bin/bastion greeter status line).
 *
 * Supported invocations:
 *   ip                 ip a / ip addr / ip address   -> show addresses
 *   ip link                                          -> show link (MAC) only
 *   ip route           ip diagnose                   -> routes or passive checks
 *   ip wifi            ip wifi status                -> association and IPv4 status
 *   ip wifi list                                     -> cached names, no rescan
 *   ifconfig           ifconfig -a                    -> net-tools layout
 */
#include <unistd.h>
#include <string.h>
#include <stdio.h>
#include <stdint.h>
#include <errno.h>
#include "../../lib/netcfg.h"
#include "diagnose.h"

static const char *basename_of(const char *p)
{
    const char *b = p;
    for (; *p; p++)
        if (*p == '/') b = p + 1;
    return b;
}

/* network-byte-order u32 -> dotted quad in caller buffer */
static void fmt_ip(uint32_t addr, char *out, size_t n)
{
    const uint8_t *b = (const uint8_t *)&addr;
    snprintf(out, n, "%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
}

/* netmask (network byte order) -> CIDR prefix length */
static int mask_to_prefix(uint32_t mask)
{
    /* mask bytes are MSB-first in memory; count set bits */
    int bits = 0;
    const uint8_t *b = (const uint8_t *)&mask;
    for (int i = 0; i < 4; i++)
        for (int k = 0; k < 8; k++)
            if (b[i] & (1u << k)) bits++;
    return bits;
}

static int has_interface(const netcfg_info_t *info)
{
    const uint8_t *m = info->mac;
    return m[0] || m[1] || m[2] || m[3] || m[4] || m[5];
}

static void print_ip_style(const netcfg_adapter_t *row, int link_only)
{
    const netcfg_info_t *info=&row->info;
    const char *name=netcfg_name(row->index);
    const uint8_t *m = info->mac;

    /* loopback first, like iproute2 */
    if (row->index<=1) {
        printf("1: lo: <LOOPBACK,UP> mtu 65536\n");
        printf("    link/loopback 00:00:00:00:00:00\n");
        if (!link_only) printf("    inet 127.0.0.1/8 scope host lo\n");
    }

    if (!has_interface(info)) {
        printf("(no eth0 interface)\n");
        return;
    }

    const char *state = info->link == NET_LINK_UP ? "UP" :
                        info->link == NET_LINK_DOWN ? "DOWN" : "UNKNOWN";
    printf("%u: %s: <BROADCAST,MULTICAST> state %s%s\n",
           row->index ? row->index+1u : 2u,name,state,row->wireless ? " (Wi-Fi)" : "");
    printf("    link/ether %02x:%02x:%02x:%02x:%02x:%02x\n",
           m[0], m[1], m[2], m[3], m[4], m[5]);
    if (!link_only && info->ip) {
        char ip[16];
        fmt_ip(info->ip, ip, sizeof ip);
        printf("    inet %s/%d scope global %s\n", ip, mask_to_prefix(info->mask),name);
        if (info->gateway) {
            char gw[16];
            fmt_ip(info->gateway, gw, sizeof gw);
            printf("    gateway %s\n", gw);
        }
    } else if (!link_only) {
        printf("    (no IPv4 address)\n");
    }
}

static void print_ifconfig_style(const netcfg_adapter_t *row)
{
    const netcfg_info_t *info=&row->info;
    const uint8_t *m = info->mac;

    if (has_interface(info)) {
        printf("%s: flags=<BROADCAST,MULTICAST>  link state %s\n",netcfg_name(row->index),netcfg_carrier(info));
        if (info->ip) {
            char ip[16], nm[16];
            fmt_ip(info->ip, ip, sizeof ip);
            fmt_ip(info->mask, nm, sizeof nm);
            printf("        inet %s  netmask %s\n", ip, nm);
            if (info->gateway) {
                char gw[16];
                fmt_ip(info->gateway, gw, sizeof gw);
                printf("        gateway %s\n", gw);
            }
        }
        printf("        ether %02x:%02x:%02x:%02x:%02x:%02x\n",
               m[0], m[1], m[2], m[3], m[4], m[5]);
        printf("\n");
    }

}

/* SSIDs are byte strings, not trusted terminal text. Only an explicit
 * list request shows names. Keep control bytes and quotes unambiguous. */
static void print_ssid(const char *ssid)
{
    if (!*ssid) {
        fputs("<hidden>", stdout);
        return;
    }
    putchar('"');
    for (const unsigned char *p = (const unsigned char *)ssid; *p; ++p) {
        if (*p < 32 || *p > 126 || *p == '"' || *p == '\\')
            printf("\\x%02x", (unsigned)*p);
        else
            putchar(*p);
    }
    putchar('"');
}

static int ip_wifi(int argc, char **argv)
{
    int list = argc == 3 && !strcmp(argv[2], "list");
    if (argc > 2 && !(list || (argc == 3 && !strcmp(argv[2], "status")))) {
        fprintf(stderr, "usage: ip wifi [status|list]\n"
                        "Read-only. Use Network Manager on the desktop to join Wi-Fi.\n");
        return 2;
    }

    netcfg_wifi_t wifi[NETCFG_WIFI_MAX] = {0};
    int count = netcfg_wifi_read(wifi);
    if (count < 0) {
        switch (errno) {
        case ENODEV: fprintf(stderr, "Wi-Fi: no supported adapter detected\n"); break;
        case EINVAL: case ENOSYS: case EOPNOTSUPP:
            fprintf(stderr, "Wi-Fi: not supported by this system\n"); break;
        case EPERM: case EACCES: fprintf(stderr, "Wi-Fi: permission denied\n"); break;
        default: perror("Cannot read Wi-Fi status"); break;
        }
        return 1;
    }

    if (list) {
        puts(count ? "Wi-Fi networks (cached):" : "Wi-Fi: no networks listed");
        for (int i = 0; i < count; ++i) {
            printf("  %-7s  ", wifi[i].sec ? "secured" : "open");
            print_ssid(wifi[i].ssid);
            puts(wifi[i].connected ? " (associated)" : "");
        }
        puts("Use Network Manager on the desktop to refresh the list or join.");
        return 0;
    }

    int associated = 0;
    for (int i = 0; i < count; ++i) associated |= wifi[i].connected;
    printf("Wi-Fi: %s\n", associated ? "associated" :
           count ? "no association reported" : "no networks listed");

    /* eth0 may be wired. Never attribute its address to a Wi-Fi join. */
    netcfg_adapter_t row={0};
    if (netcfg_adapter(0,&row) && errno!=ENODEV) {
        perror("Cannot read interface configuration");
        return 1;
    }
    netcfg_info_t info=row.info;
    printf("%s IPv4: %s\n",netcfg_name(row.index), !has_interface(&info) ? "no interface" :
           !info.ip ? "no address" : !info.gateway ? "address only, no gateway" :
           "address and gateway configured");
    return 0;
}

int main(int argc, char **argv)
{
    const char *prog = basename_of(argv[0]);
    if (strcmp(prog, "ifconfig") && argc > 1) {
        if (!strcmp(argv[1], "wifi")) return ip_wifi(argc, argv);
        if (!strcmp(argv[1], "diagnose")) return ip_diagnose();
        if (!strcmp(argv[1], "route")) {
            if (argc==2) return ip_route();
            if (argc==4 && !strcmp(argv[2],"get")) return ip_route_get(argv[3]);
            fputs("usage: ip route [get IPv4]\n",stderr);
            return 2;
        }
    }

    /* iproute2-style. Accept and loosely interpret a subcommand. */
    int link_only = 0;
    if (argc > 1) {
        const char *cmd = argv[1];
        if (strcmp(cmd, "link") == 0 || strcmp(cmd, "l") == 0)
            link_only = 1;
        /* "a", "addr", "address", "show", etc. -> default address view */
    }
    int classic=!strcmp(prog,"ifconfig");
    for (unsigned i=1;i<=NETCFG_MAX;i++) {
        netcfg_adapter_t row={0};
        if (netcfg_adapter(i,&row)) {
            if (errno!=ENODEV) { perror("Cannot read interface configuration"); return 1; }
            if (i>1) break;
        }
        if (classic) print_ifconfig_style(&row);
        else print_ip_style(&row,link_only);
        if (!row.index) break;
    }
    if (classic) printf("lo: flags=<UP,LOOPBACK,RUNNING>  mtu 65536\n"
                        "        inet 127.0.0.1  netmask 255.0.0.0\n");
    return 0;
}
