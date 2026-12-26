/* Host fixture: intercept netcfg before including it, and feed the resolver
 * fixture on stdin. Never use host interface or resolver configuration. */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static long fixture_read(long, int, long, int, int);
#define syscall fixture_read
#include "../../lib/netcfg.h"
#undef syscall

static netcfg_info_t iface = { .mac = {0x52, 0x54, 0, 0x12, 0x34, 0x56} };
static int read_error, reads, opens, route, missing;

static long fixture_read(long number, int op, long out, int x, int y)
{
    if (op==6) { errno=EINVAL; return -1; }
    assert(number == SYS_NETCFG && op == 1 && !x && !y);
    reads++;
    if (read_error) {
        errno = read_error;
        return -1;
    }
    *(netcfg_info_t *)out = iface;
    return 0;
}

static FILE *fixture_open(const char *path, const char *mode)
{
    assert(!route && !read_error && !opens);
    assert(!strcmp(path, "/etc/resolv.conf") && !strcmp(mode, "r"));
    opens++;
    if (missing) {
        errno = ENOENT;
        return NULL;
    }
    return stdin;
}

#define fopen fixture_open
#include "../../bin/ip/diagnose.h"
#undef fopen

int main(int argc, char **argv)
{
    assert(argc == 5);
    route = !strcmp(argv[1], "route");
    const char *state = argv[2];
    iface.ip = inet_addr("10.0.2.15");
    iface.mask = inet_addr(argv[3]);
    iface.gateway = inet_addr(argv[4]);
    if (!strcmp(state, "none")) read_error = ENODEV;
    if (!strcmp(state, "denied")) read_error = EPERM;
    if (!strcmp(state, "unsupported")) read_error = ENOSYS;
    if (!strcmp(state, "zero")) memset(iface.mac, 0, sizeof iface.mac);
    if (!strcmp(state, "unassigned")) iface.ip = 0;
    if (!strcmp(state, "down")) iface.link = NET_LINK_DOWN;
    if (!strcmp(state, "up")) iface.link = NET_LINK_UP;
    missing = !strcmp(state, "missing");
    int rc = route ? ip_route() : ip_diagnose();
    assert(reads == 1);
    return rc;
}
