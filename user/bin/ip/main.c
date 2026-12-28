/* ip / ifconfig — show network interface configuration.
 *
 * A single binary packaged as both /bin/ip and /bin/ifconfig. The output
 * format is chosen from argv[0]: "ifconfig" prints the classic net-tools
 * layout, anything else prints the iproute2-style `ip addr` layout.
 *
 * Supported invocations:
 *   ip [show]          ip a / ip addr / ip address [show] -> show addresses
 *   ip link [show]     ip l [show]                   -> show link (MAC) only
 *   ifconfig           ifconfig -a                    -> net-tools layout
 */
#include <stdio.h>
#include "../../lib/aegis_netcfg.h"

static int link_up(const netcfg_info_t *info)
{
    return info->link == NETCFG_LINK_UP ||
           (info->link == NETCFG_LINK_UNKNOWN && info->ip);
}

static void print_ip_style(unsigned n, const netcfg_info_t *info, int link_only)
{
    const uint8_t *m = info->mac;

    printf("%u: eth%u: <BROADCAST,MULTICAST%s> mtu 1500\n",
           n + 2, n, link_up(info) ? ",UP" : "");
    printf("    link/ether %02x:%02x:%02x:%02x:%02x:%02x\n",
           m[0], m[1], m[2], m[3], m[4], m[5]);
    if (!link_only && info->ip) {
        char ip[INET_ADDRSTRLEN];
        inet_ntop(AF_INET, &info->ip, ip, sizeof ip);
        printf("    inet %s/%d scope global eth%u\n", ip, netcfg_prefix(info->mask), n);
        if (info->gateway) {
            char gw[INET_ADDRSTRLEN];
            inet_ntop(AF_INET, &info->gateway, gw, sizeof gw);
            printf("    gateway %s\n", gw);
        }
    } else if (!link_only) {
        printf("    (no IPv4 address — DHCP not configured)\n");
    }
}

static void print_ifconfig_style(unsigned n, const netcfg_info_t *info)
{
    const uint8_t *m = info->mac;

    printf("eth%u: flags=%s  mtu 1500\n", n,
           link_up(info) ? "<UP,BROADCAST,RUNNING,MULTICAST>"
                         : "<BROADCAST,MULTICAST>");
    if (info->ip) {
        char ip[INET_ADDRSTRLEN], nm[INET_ADDRSTRLEN];
        inet_ntop(AF_INET, &info->ip, ip, sizeof ip);
        inet_ntop(AF_INET, &info->mask, nm, sizeof nm);
        printf("        inet %s  netmask %s\n", ip, nm);
        if (info->gateway) {
            char gw[INET_ADDRSTRLEN];
            inet_ntop(AF_INET, &info->gateway, gw, sizeof gw);
            printf("        gateway %s\n", gw);
        }
    }
    printf("        ether %02x:%02x:%02x:%02x:%02x:%02x\n\n",
           m[0], m[1], m[2], m[3], m[4], m[5]);
}

int main(int argc, char **argv)
{
    const char *path = argc ? argv[0] : "ip";
    const char *prog = strrchr(path, '/');
    prog = prog ? prog + 1 : path;
    int ifconfig = !strcmp(prog, "ifconfig");
    int link_only = 0;
    if (ifconfig) {
        if (argc > 2 || (argc == 2 && strcmp(argv[1], "-a"))) {
            fprintf(stderr, "usage: ifconfig [-a]\n");
            return 2;
        }
    } else {
        if (argc > 1 && !strcmp(argv[argc - 1], "show")) argc--;
        const char *cmd = argc > 1 ? argv[1] : "addr";
        link_only = !strcmp(cmd, "link") || !strcmp(cmd, "l");
        if (argc > 2 || (!link_only && strcmp(cmd, "a") &&
                         strcmp(cmd, "addr") && strcmp(cmd, "address"))) {
            fprintf(stderr, "usage: ip [a|addr|address|l|link] [show]\n");
            return 2;
        }
    }

    netcfg_info_t interfaces[NETCFG_MAX];
    unsigned count = 0;
    while (count < NETCFG_MAX) {
        netcfg_adapter_t row;
        if (netcfg_get(count + 1, &row) < 0) {
            if (errno == ENODEV) break;
            fprintf(stderr, "%s: netcfg: %s\n", prog, strerror(errno));
            return 1;
        }
        if (!row.index && !netcfg_has_mac(&row.info)) break;
        interfaces[count++] = row.info;
        if (!row.index) break;
    }

    if (ifconfig) {
        for (unsigned i = 0; i < count; i++) print_ifconfig_style(i, &interfaces[i]);
        printf("lo: flags=<UP,LOOPBACK,RUNNING>  mtu 65536\n");
        printf("        inet 127.0.0.1  netmask 255.0.0.0\n");
    } else {
        printf("1: lo: <LOOPBACK,UP> mtu 65536\n");
        printf("    link/loopback 00:00:00:00:00:00\n");
        if (!link_only) printf("    inet 127.0.0.1/8 scope host lo\n");
        if (!count) printf("(no ethernet interface: driver did not register a netdev)\n");
        for (unsigned i = 0; i < count; i++) print_ip_style(i, &interfaces[i], link_only);
    }
    if (fflush(stdout) < 0 || ferror(stdout)) {
        fprintf(stderr, "%s: failed to write interface information\n", prog);
        return 1;
    }
    return 0;
}
