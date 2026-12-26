/* Passive IPv4 reports. A snapshot describes configuration, not whether
 * the adapter, a gateway or a DNS server responds. */
#ifndef LORICA_IP_DIAGNOSE_H
#define LORICA_IP_DIAGNOSE_H

#include <arpa/inet.h>

/* A missing or non-contiguous mask cannot establish an on-link prefix. */
static int ip_prefix(uint32_t mask)
{
    uint32_t bits = ntohl(mask);
    int prefix = 0;
    while (bits & 0x80000000u) {
        prefix++;
        bits <<= 1;
    }
    return bits ? 0 : prefix;
}

/* Report only numeric addresses, never raw resolver lines or comments.
 * Limit the list to three IPv4 entries, as in the system resolver. */
static void ip_diagnose_dns(const netcfg_adapter_t *adapter)
{
    const netcfg_info_t *info=&adapter->info;
    FILE *file = fopen("/etc/resolv.conf", "r");
    if (!file) {
        puts("DNS: /etc/resolv.conf unavailable. Check resolver settings.");
        return;
    }

    int count = 0, unrouted = 0;
    char line[256];
    while (count < 3 && fgets(line, sizeof line, file)) {
        if (!strchr(line, '\n') && !feof(file)) {
            /* Never interpret the tail of a long comment as a directive. */
            int c;
            while ((c = fgetc(file)) != EOF && c != '\n') {}
            continue;
        }
        char *p = line + strspn(line, " \t");
        if (strncmp(p, "nameserver", 10) || (p[10] != ' ' && p[10] != '\t'))
            continue;
        p += 10;
        p += strspn(p, " \t");
        p[strcspn(p, " \t\r\n#;")] = '\0';
        uint32_t ns;
        if (inet_pton(AF_INET, p, &ns) != 1) continue;
        unsigned first = ntohl(ns) >> 24;
        if (!first || first >= 224) continue;

        const char *route;
        int selected=adapter->index ? netcfg_route(ns) : 0;
        if (first == 127 || ns == info->ip)
            route = "local host";
        else if (selected>0 && selected!=adapter->index) {
            char address[INET_ADDRSTRLEN];
            printf("DNS: %s (via %s)\n",inet_ntop(AF_INET,&ns,address,sizeof address),
                   netcfg_name(selected));
            count++;
            continue;
        } else if (selected<0 || (!adapter->index && !netcfg_has_route(info, ns))) {
            route = "no configured route";
            unrouted++;
        } else if ((ns & info->mask) == (info->ip & info->mask))
            route = "on-link";
        else
            route = "via default gateway";
        char address[INET_ADDRSTRLEN];
        printf("DNS: %s (%s)\n", inet_ntop(AF_INET, &ns, address, sizeof address), route);
        count++;
    }
    int error = ferror(file);
    fclose(file);
    if (error)
        puts("DNS: could not finish reading /etc/resolv.conf. Check resolver settings.");
    else if (!count)
        puts("DNS: no valid IPv4 nameservers in /etc/resolv.conf. Check DNS settings.");
    else if (unrouted)
        printf("DNS inconsistent: %d of %d without a route. Verify /etc/resolv.conf.\n",
               unrouted, count);
}

static int ip_report(int diagnose, unsigned index)
{
    if (diagnose)
        puts("IPv4 configuration only. Connectivity and DNS resolution not tested.");

    netcfg_adapter_t row = {0};
    int rc = netcfg_adapter(index,&row);
    if (rc<0 && errno==ENODEV && index>1) return -1;
    netcfg_info_t info = row.info;
    const char *name=netcfg_name(row.index);
    if (rc < 0 && errno != ENODEV) {
        puts("Interface configuration unavailable.");
        if (diagnose)
            puts("Next: Reopen Network Manager or ask an administrator to check access.");
        return 1;
    }
    if (rc < 0 || !memcmp(info.mac, (uint8_t[6]){0}, sizeof info.mac)) {
        puts("No adapter reported for eth0.");
        if (diagnose)
            puts("Next: Verify the physical or virtual adapter, then reopen Network Manager.");
        return 0;
    }
    if (diagnose) printf("Link: %s\n", netcfg_carrier(&info));
    if (info.link == NET_LINK_DOWN) {
        /* A stale address can survive until the service next runs. Never
         * infer a usable route from that transitional snapshot. */
        if (diagnose)
            puts("Next: Check the cable, virtual link or Wi-Fi association.");
        else
            printf("%s: link down, no active route.\n",name);
        return 0;
    }
    if (!info.ip) {
        printf("%s: no IPv4 address configured.\n",name);
        if (diagnose)
            puts("Next: Check the adapter and address settings, then reopen Network Manager.");
        return 0;
    }

    char address[INET_ADDRSTRLEN], mask[INET_ADDRSTRLEN], gateway[INET_ADDRSTRLEN];
    inet_ntop(AF_INET, &info.ip, address, sizeof address);
    inet_ntop(AF_INET, &info.mask, mask, sizeof mask);
    inet_ntop(AF_INET, &info.gateway, gateway, sizeof gateway);
    if (diagnose) {
        printf("%s: IPv4 %s  netmask %s\n", name, address, mask);
        printf("Gateway: %s\n", info.gateway ? gateway : "none (local-only)");
    }
    int prefix = ip_prefix(info.mask);
    if (!prefix) {
        puts("Missing or invalid netmask. Check IPv4 settings before inferring routes.");
        return 0;
    }
    uint32_t network = info.ip & info.mask;
    char subnet[INET_ADDRSTRLEN];
    inet_ntop(AF_INET, &network, subnet, sizeof subnet);
    if (!diagnose) {
        if (info.gateway) {
            printf("default via %s dev %s",gateway,name);
            if (row.index) printf(" metric %u%s",row.metric,row.preferred ? " preferred" : "");
            putchar('\n');
        }
        printf("%s/%d dev %s scope link src %s\n", subnet, prefix, name, address);
        return 0;
    }

    printf("On-link subnet: %s/%d\n", subnet, prefix);
    ip_diagnose_dns(&row);
    if (!info.gateway)
        puts("Next: If you need off-subnet access, verify the default gateway settings.");
    else if (info.gateway == info.ip || (info.gateway & info.mask) != network)
        puts("Next: Gateway is not a distinct on-link address. Verify gateway and netmask.");
    else
        puts("Next: If problems persist, verify the adapter and reopen Network Manager.");
    return 0;
}

static int ip_diagnose(void) { return ip_report(1,0); }
static int ip_route(void)
{
    for (unsigned i=1; i<=NETCFG_MAX; ++i) {
        int rc=ip_report(0,i);
        if (rc) return rc<0 ? 0 : rc;
    }
    return 0;
}

static inline int ip_route_get(const char *destination)
{
    uint32_t dst;
    if (inet_pton(AF_INET,destination,&dst)!=1 || !dst) {
        fputs("ip: expected a nonzero numeric IPv4 address\n",stderr);
        return 2;
    }
    if (ntohl(dst)>>24==127) {
        printf("%s dev lo\n",destination);
        return 0;
    }
    int index=netcfg_route(dst);
    netcfg_adapter_t row;
    if (index<0 || netcfg_adapter(index,&row)) {
        perror("ip: route lookup");
        return 1;
    }
    char address[16],gw[16];
    const netcfg_info_t *n=&row.info;
    printf("%s",destination);
    if ((dst & n->mask)!=(n->ip & n->mask) && n->gateway)
        printf(" via %s",inet_ntop(AF_INET,&n->gateway,gw,sizeof gw));
    printf(" dev %s src %s metric %u\n",netcfg_name(index),
           inet_ntop(AF_INET,&n->ip,address,sizeof address),row.metric);
    return 0;
}

#endif
