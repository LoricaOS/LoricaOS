/* One nonsecret profile per adapter in the install-protected directory. */
#include "network_profile.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef NETWORK_PROFILE_DIR
#define NETWORK_PROFILE_DIR "/etc/aegis"
#endif

static int invalid(void)
{
    errno = EINVAL;
    return -1;
}

static int unicast(uint32_t ip)
{
    unsigned first = ntohl(ip) >> 24;
    return first != 0 && first != 127 && first < 224;
}

/* /31 has two usable endpoints; /32 is a single host. */
static int subnet_host(uint32_t ip, uint32_t mask)
{
    return ntohl(mask) >= 0xfffffffeu || ((ip & ~mask) && (ip & ~mask) != ~mask);
}

int network_profile_validate(const network_profile_t *p)
{
    if (!p || (p->dns && !unicast(p->dns))) return invalid();
    if (p->mode != PROFILE_STATIC) {
        if (p->mode != PROFILE_DHCP && p->mode != PROFILE_OFF) return invalid();
        if (p->ip || p->mask || p->gateway || (p->mode == PROFILE_OFF && p->dns))
            return invalid();
        return 0;
    }

    uint32_t hosts = ~ntohl(p->mask);
    if (!p->mask || (hosts & (hosts + 1))) return invalid();
    if (!unicast(p->ip) || !subnet_host(p->ip, p->mask)) return invalid();
    uint32_t network = p->ip & p->mask;
    if (p->gateway && (!unicast(p->gateway) || p->gateway == p->ip ||
                       (p->gateway & p->mask) != network ||
                       !subnet_host(p->gateway, p->mask))) return invalid();
    if (p->dns && (p->dns & p->mask) == network && !subnet_host(p->dns, p->mask))
        return invalid();
    return 0;
}

static int address(const char *s, uint32_t *ip)
{
    /* Some hosts' inet_pton accepts leading zeros. Require the same spelling
     * on the host and guest. */
    char text[INET_ADDRSTRLEN];
    return s && inet_pton(AF_INET, s, ip) == 1 &&
           inet_ntop(AF_INET, ip, text, sizeof text) && !strcmp(text, s);
}

int network_profile_parse(int mode, const char *ip, const char *prefix,
                          const char *gateway, const char *dns, network_profile_t *p)
{
    network_profile_t result = { .mode = mode };
    if (!p) return invalid();
    if (mode == PROFILE_STATIC) {
        if (!address(ip, &result.ip) || !prefix || *prefix < '1' || *prefix > '9')
            return invalid();
        unsigned bits = *prefix++ - '0';
        if (*prefix >= '0' && *prefix <= '9') bits = bits * 10 + (*prefix++ - '0');
        if (*prefix || bits > 32) return invalid();
        result.mask = htonl(UINT32_MAX << (32 - bits));
        if (gateway && *gateway && !address(gateway, &result.gateway)) return invalid();
    } else if ((ip && *ip) || (prefix && *prefix) || (gateway && *gateway)) {
        return invalid();
    }
    if (dns && *dns && strcmp(dns, "0") && !address(dns, &result.dns)) return invalid();
    if (network_profile_validate(&result)) return -1;
    *p = result;
    return 0;
}

/* LNP1 is still written for the default metric. LNP2 appends a nonzero
 * big-endian metric. Never serialize struct padding or native integers. */
struct record {
    uint8_t tag[4], mode, ip[4], mask[4], gateway[4], dns[4], metric[2];
};
enum { LNP1_SIZE = 21 };
_Static_assert(sizeof(struct record) == LNP1_SIZE+2, "IPv4 profile format");

enum { PATH_SIZE = sizeof(NETWORK_PROFILE_DIR "/network-000000000000.conf") };

static int profile_path(const uint8_t mac[6], int wireless, char path[PATH_SIZE])
{
    if (!mac || (mac[0] & 1) || !memcmp(mac, (uint8_t[6]){0}, 6)) return invalid();
    if (wireless) {
        strcpy(path, NETWORK_PROFILE_DIR "/network-wifi.conf");
        return 0;
    }
    snprintf(path, PATH_SIZE, NETWORK_PROFILE_DIR "/network-%02x%02x%02x%02x%02x%02x.conf",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    return 0;
}

static int read_record(int fd, struct record *r)
{
    struct stat st;
    if (fstat(fd, &st)) return -1;
    if (!S_ISREG(st.st_mode) || (st.st_size != LNP1_SIZE && st.st_size != sizeof *r))
        return invalid();
    ssize_t n;
    do n = read(fd, r, sizeof *r); while (n < 0 && errno == EINTR);
    if (n < 0) return -1;
    if (n != st.st_size) return invalid();
    if (n == LNP1_SIZE) {
        if (memcmp(r->tag, "LNP1", 4)) return invalid();
    } else if (memcmp(r->tag, "LNP2", 4) || !(r->metric[0] | r->metric[1])) return invalid();
    return 0;
}

int network_profile_load_for(const uint8_t mac[6], int wireless, network_profile_t *p)
{
    char path[PATH_SIZE];
    if (!p || profile_path(mac, wireless, path)) return invalid();
    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) {
        if (errno != ENOENT) return -1;
        *p = (network_profile_t){ .mode = PROFILE_DHCP };
        return 0;
    }
    struct record r = {0};
    int error = read_record(fd, &r) ? errno : 0;
    if (close(fd) && !error) return -1;
    if (error) { errno = error; return -1; }

    network_profile_t result = { .mode = r.mode };
    result.metric = ((uint16_t)r.metric[0] << 8) | r.metric[1];
    memcpy(&result.ip, r.ip, 4);
    memcpy(&result.mask, r.mask, 4);
    memcpy(&result.gateway, r.gateway, 4);
    memcpy(&result.dns, r.dns, 4);
    if (network_profile_validate(&result)) return -1;
    *p = result;
    return 0;
}

int network_profile_save_for(const uint8_t mac[6], int wireless, const network_profile_t *p)
{
    char path[PATH_SIZE], tmp[PATH_SIZE + 7];
    if (profile_path(mac, wireless, path) || network_profile_validate(p)) return -1;
    struct record r = { .tag = {'L','N','P','1'}, .mode = p->mode };
    size_t size = LNP1_SIZE;
    if (p->metric) {
        size = sizeof r;
        r.tag[3]='2';
        r.metric[0]=p->metric >> 8;
        r.metric[1]=p->metric;
    }
    memcpy(r.ip, &p->ip, 4);
    memcpy(r.mask, &p->mask, 4);
    memcpy(r.gateway, &p->gateway, 4);
    memcpy(r.dns, &p->dns, 4);

    /* Give each writer its own file in the protected directory. Make it
     * readable by the daemon and UI regardless of the helper's umask. */
    snprintf(tmp, sizeof tmp, "%s.XXXXXX", path);
    int fd = mkstemp(tmp);
    if (fd < 0) return -1;
    ssize_t n;
    do n = write(fd, &r, size); while (n < 0 && errno == EINTR);
    int error = n < 0 ? errno : n != (ssize_t)size ? EIO : 0;
    if (!error && (chmod(tmp, 0644) || fsync(fd))) error = errno;
    if (close(fd) && !error) error = errno;
    if (!error && !rename(tmp, path)) {
        /* The file sync above predates the rename. On an ext2 root the
         * new directory entry can still be in the write-back cache. */
        int dir = open(NETWORK_PROFILE_DIR, O_RDONLY | O_DIRECTORY);
        if (dir < 0) return -1;
        int sync_error = fsync(dir) ? errno : 0;
        if (close(dir) && !sync_error) return -1;
        if (sync_error) { errno = sync_error; return -1; }
        return 0;
    }
    if (!error) error = errno;
    unlink(tmp);
    errno = error;
    return -1;
}
