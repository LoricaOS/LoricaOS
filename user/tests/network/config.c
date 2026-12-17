/* Host-only route and console tests. Never issue a LoricaOS syscall on
 * the build machine. */
#define _GNU_SOURCE
#include <assert.h>
#include <arpa/inet.h>
#include <stdarg.h>
#include <unistd.h>

static long fixture_read(long number, ...);
#define syscall fixture_read
#define main ip_main
#include "../../bin/ip/main.c"
#undef main
#undef syscall

static netcfg_info_t iface;
static int read_error;
static const char *scenario;
static int wifi_reads, iface_reads;

static int wifi_cache(netcfg_wifi_t *out)
{
    if (!strcmp(scenario,"none"))       { errno = ENODEV; return -1; }
    if (!strcmp(scenario,"unsupported")) { errno = EINVAL; return -1; }
    if (!strcmp(scenario,"denied"))     { errno = EPERM; return -1; }
    if (!strcmp(scenario,"overflow")) return NETCFG_WIFI_MAX + 1;
    if (!strcmp(scenario,"empty")) return 0;
    strcpy(out[0].ssid,"Studio 01");
    out[0].sec = 1;
    if (!strcmp(scenario,"bad_flag")) out[0].connected = 2;
    if (!strcmp(scenario,"unjoined")) return 1;
    strcpy(out[1].ssid,"Guest\n\033\"\\\377");
    /* Empty (hidden) rows followed by a deliberately unterminated SSID. */
    memset(out[NETCFG_WIFI_MAX-1].ssid,'x',33);
    out[NETCFG_WIFI_MAX-1].connected = 1;
    return NETCFG_WIFI_MAX;
}

static long fixture_read(long number, ...)
{
    va_list args;
    va_start(args,number);
    assert(number == SYS_NETCFG);
    int op = va_arg(args,int);
    long address = va_arg(args,long);
    if (!strcmp(scenario,"dual")) {
        assert(op==6 || op==8);
        iface_reads++;
        if (op==8) {
            va_end(args);
            assert((uint32_t)address==inet_addr("198.51.100.80"));
            return 2;
        }
        int index=va_arg(args,int);
        assert(va_arg(args,int)==sizeof(netcfg_adapter_t));
        va_end(args);
        if (index>2) { errno=ENODEV; return -1; }
        if (!index) index=2;
        netcfg_adapter_t row={.index=index,.metric=index==1 ? 100 : 25,
                              .preferred=index==2,.info=iface};
        row.info.mac[5]=index;
        if (index==2) {
            row.info.ip=inet_addr("10.8.2.15");
            row.info.gateway=inet_addr("10.8.2.1");
        }
        *(netcfg_adapter_t *)address=row;
        return 0;
    }
    if (op==6) { va_end(args); errno=EINVAL; return -1; } /* old kernel */
    if (op == 2) {
        assert(va_arg(args,int) == 24 && !wifi_reads && !iface_reads);
        wifi_reads++;
        va_end(args);
        return wifi_cache((netcfg_wifi_t *)address);
    }
    assert(op == 1 && !iface_reads);
    iface_reads++;
    netcfg_info_t *out = (netcfg_info_t *)address;
    va_end(args);
    if (read_error) {
        errno = read_error;
        return -1;
    }
    *out = iface;
    return 0;
}

int main(int argc, char **argv)
{
    assert(argc >= 3);
    scenario = argv[1];
    uint32_t local = inet_addr("10.0.2.100"), remote = inet_addr("192.0.2.1");
    assert(!netcfg_has_route(&iface,local));
    iface.ip = inet_addr("10.0.2.15");
    iface.mask = inet_addr("255.255.255.0");
    assert(netcfg_has_route(&iface,local) && !netcfg_has_route(&iface,remote));
    iface.gateway = inet_addr("10.0.2.2");
    assert(netcfg_has_route(&iface,remote));
    iface.link = NET_LINK_DOWN;
    assert(!netcfg_has_route(&iface,local) && !netcfg_has_route(&iface,remote));
    iface.link = NET_LINK_UP;
    assert(netcfg_has_route(&iface,remote));
    iface.link = NET_LINK_UNKNOWN;
    if (!strcmp(scenario,"up")) iface.link = NET_LINK_UP;
    if (!strcmp(scenario,"down")) iface.link = NET_LINK_DOWN;
    iface.mac[0] = 0x52;
    if (!strcmp(scenario,"none") || !strcmp(scenario,"no_iface")) read_error = ENODEV;
    if (!strcmp(scenario,"denied") || !strcmp(scenario,"iface_denied")) read_error = EPERM;
    if (!strcmp(scenario,"waiting")) iface.ip = iface.gateway = 0;
    if (!strcmp(scenario,"local")) iface.gateway = 0;
    int rc = ip_main(argc-2,argv+2);
    if (!strcmp(scenario,"dual")) {
        assert(!wifi_reads && iface_reads==(argc==6 ? 2 : 3));
        return rc;
    }
    if (argc == 3 || !strcmp(argv[2],"ifconfig") || strcmp(argv[3],"wifi"))
        assert(!wifi_reads && iface_reads == 1);
    else if (rc == 2) assert(!wifi_reads && !iface_reads);
    else if (argc == 5 && !strcmp(argv[4],"list")) assert(wifi_reads == 1 && !iface_reads);
    else assert(wifi_reads == 1 && (rc == 1 || iface_reads == 1));
    return rc;
}
