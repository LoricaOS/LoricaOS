/* Host only. profile.py runs this in an empty temporary directory. */
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <unistd.h>

static int fail_sync, fail_rename, syncs;

static int test_sync(int fd)
{
    if (++syncs != fail_sync) return fsync(fd);
    errno = EIO;
    return -1;
}

static int test_rename(const char *from, const char *to)
{
    if (!fail_rename) return rename(from, to);
    errno = EACCES;
    return -1;
}

#define NETWORK_PROFILE_DIR "."
#define fsync test_sync
#define rename test_rename
#include "../../lib/network_profile.c"
#undef rename
#define network_profile_load(m,p) network_profile_load_for(m,0,p)
#define network_profile_save(m,p) network_profile_save_for(m,0,p)
#undef fsync

#define REJECT(call) do { errno = 0; assert((call) == -1 && errno == EINVAL); } while (0)

static const uint8_t mac[6] = {0x52, 0x54, 0x00, 0xab, 0xcd, 0xef};
static const uint8_t other[6] = {0, 0, 0, 0, 0, 1};
static const char path[] = "network-525400abcdef.conf";
static const uint8_t canonical[] = {
    'L', 'N', 'P', '1', 1, 10, 0, 2, 15, 255, 255, 254, 0, 10, 0, 3, 1, 1, 1, 1, 1
};
static const network_profile_t off = { .mode = PROFILE_OFF };
static const network_profile_t dhcp = { .mode = PROFILE_DHCP };

static void equal(network_profile_t a, network_profile_t b)
{
    assert(a.mode == b.mode && a.ip == b.ip && a.mask == b.mask &&
           a.gateway == b.gateway && a.dns == b.dns && a.metric == b.metric);
}

static void parsing(void)
{
    network_profile_t p = off;
    assert(!network_profile_parse(PROFILE_DHCP, NULL, "", NULL, "0", &p));
    equal(p, dhcp);
    assert(!network_profile_parse(PROFILE_DHCP, "", NULL, "", "0.0.0.0", &p));
    equal(p, dhcp);
    assert(!network_profile_parse(PROFILE_DHCP, NULL, NULL, NULL, "1.1.1.1", &p));
    assert(p.mode == PROFILE_DHCP && p.dns == inet_addr("1.1.1.1"));
    assert(!network_profile_parse(PROFILE_OFF, "", "", "", "", &p));
    equal(p, off);
    REJECT(network_profile_validate(NULL));
    REJECT(network_profile_parse(99, NULL, NULL, NULL, NULL, &p));
    REJECT(network_profile_parse(PROFILE_OFF, NULL, NULL, NULL, NULL, NULL));
    REJECT(network_profile_parse(PROFILE_OFF, NULL, NULL, NULL, "1.1.1.1", &p));
    REJECT(network_profile_parse(PROFILE_DHCP, "10.0.2.15", "", "", "", &p));
    REJECT(network_profile_parse(PROFILE_DHCP, "", "24", "", "", &p));
    REJECT(network_profile_parse(PROFILE_OFF, "", "", "10.0.2.1", "", &p));

    const char *bad_ip[] = {NULL, "", "10", "10.0.2.015", "10.0.2.15 ", " 10.0.2.15",
        "10.0.2.15/24", "10.0.2.256", "10.0.-2.15", "10.0.2.1\n", "0.0.0.0",
        "0.1.2.3", "127.0.0.1", "224.1.1.1", "240.0.0.1", "255.255.255.255",
        "10.0.2.0", "10.0.2.255"};
    for (size_t i = 0; i < sizeof bad_ip / sizeof *bad_ip; i++)
        REJECT(network_profile_parse(PROFILE_STATIC, bad_ip[i], "24", "", "", &p));
    const char *bad_bits[] = {NULL, "", "0", "33", "024", "01", "9 ", "+7", " 1",
                              "/24", "255.255.255.0", "4294967297"};
    for (size_t i = 0; i < sizeof bad_bits / sizeof *bad_bits; i++)
        REJECT(network_profile_parse(PROFILE_STATIC, "10.0.2.15", bad_bits[i], "", "", &p));
    const char *bad_gw[] = {"10.0.2.0", "10.0.2.255", "10.0.3.1", "10.0.2.15", "1.2"};
    for (size_t i = 0; i < sizeof bad_gw / sizeof *bad_gw; i++)
        REJECT(network_profile_parse(PROFILE_STATIC, "10.0.2.15", "24", bad_gw[i], "", &p));
    REJECT(network_profile_parse(PROFILE_DHCP, "", "", "", "224.1.2.3", &p));
    REJECT(network_profile_parse(PROFILE_DHCP, "", "", "", "1.1.1", &p));
    REJECT(network_profile_parse(PROFILE_STATIC, "10.0.2.15", "24", "", "10.0.2.255", &p));
    equal(p, off); /* No partial results on any failure. */

    for (unsigned bits = 1; bits <= 32; bits++) {
        char text[4];
        snprintf(text, sizeof text, "%u", bits);
        assert(!network_profile_parse(PROFILE_STATIC, "10.0.2.1", text, NULL, "", &p));
        assert(p.ip == inet_addr("10.0.2.1") && !p.gateway && !p.dns);
        assert(ntohl(p.mask) == UINT32_MAX << (32 - bits));
    }
    REJECT(network_profile_parse(PROFILE_STATIC, "10.0.2.1", "32", "10.0.2.2", "", &p));
    assert(!network_profile_parse(PROFILE_STATIC, "10.0.2.0", "31", "10.0.2.1", "", &p));
    p.mask = inet_addr("255.0.255.0");
    REJECT(network_profile_validate(&p));
}

static void store(void)
{
    network_profile_t saved, p = off;
    assert(!network_profile_load(mac, &p));
    equal(p, dhcp);
    assert(access(path, F_OK) == -1 && errno == ENOENT);
    const uint8_t bad[][6] = {{0}, {1, 0, 0, 0, 0, 1}, {255, 255, 255, 255, 255, 255}};
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
        REJECT(network_profile_load(bad[i], &p));
        REJECT(network_profile_save(bad[i], &off));
    }
    REJECT(network_profile_load(NULL, &p));
    REJECT(network_profile_save(NULL, &off));
    REJECT(network_profile_load(mac, NULL));
    REJECT(network_profile_save(mac, NULL));

    assert(!network_profile_parse(PROFILE_STATIC, "10.0.2.15", "23", "10.0.3.1", "1.1.1.1", &saved));
    umask(0077);
    assert(!network_profile_save(mac, &saved));
    struct stat st;
    assert(!stat(path, &st) && (st.st_mode & 0777) == 0644 && st.st_size == sizeof canonical);
    assert(!network_profile_load(other, &p));
    equal(p, dhcp);
    assert(!network_profile_save(other, &off));
    assert(!network_profile_load(mac, &p));
    equal(p, saved);

    p.gateway = p.ip;
    REJECT(network_profile_save(mac, &p));
    fail_sync = syncs+1;
    assert(network_profile_save(mac, &off) == -1 && errno == EIO);
    fail_sync = 0;
    fail_rename = 1;
    assert(network_profile_save(mac, &dhcp) == -1 && errno == EACCES);
    fail_rename = 0;
    assert(!network_profile_load(mac, &p));
    equal(p, saved);

    /* The rename succeeded but its directory flush did not. Do not claim
     * durability, or guess that the old entry is still visible. */
    fail_sync = syncs+2;
    assert(network_profile_save(mac, &off) == -1 && errno == EIO);
    assert(!network_profile_load(mac, &p));
    equal(p, off);
    fail_sync = 0;
    assert(!network_profile_save(mac, &saved));

    /* An open reader keeps the old record across a successful replacement. */
    int fd = open(path, O_RDONLY);
    assert(fd >= 0);
    p = dhcp;
    p.dns = inet_addr("192.0.2.53");
    assert(!network_profile_save(mac, &p));
    uint8_t bytes[sizeof canonical];
    assert(read(fd, bytes, sizeof bytes) == sizeof bytes && !close(fd));
    assert(!memcmp(bytes, canonical, sizeof bytes));
    assert(!network_profile_load(mac, &saved));
    equal(saved, p);
    assert(!network_profile_load(other, &p));
    equal(p, off);
    saved.metric=65535;
    assert(!network_profile_save_for(mac,1,&saved));
    assert(!network_profile_load_for(other,1,&p));
    equal(p,saved);
    assert(!network_profile_load(other,&p));
    equal(p,off);
    assert(!unlink("network-wifi.conf"));
    assert(!network_profile_save(mac,&saved));
    assert(!network_profile_load(mac,&p));
    equal(p,saved);
}

static void malformed(const uint8_t *data, size_t len)
{
    int fd = open(path, O_WRONLY | O_TRUNC | O_CREAT, 0644);
    assert(fd >= 0 && write(fd, data, len) == (ssize_t)len && !close(fd));
    network_profile_t p = off;
    REJECT(network_profile_load(mac, &p));
    equal(p, off);
}

static void records(void)
{
    for (size_t n = 0; n < sizeof canonical; n++) malformed(canonical, n);
    uint8_t data[sizeof canonical + 1] = {0};
    memcpy(data, canonical, sizeof canonical);
    malformed(data, sizeof data);
    const uint8_t changes[][2] = {{0, 'X'}, {3, '2'}, {4, 99}, {4, PROFILE_OFF},
                                  {4, PROFILE_DHCP}, {5, 127}, {9, 1}, {13, 11}, {17, 224}};
    for (size_t i = 0; i < sizeof changes / sizeof *changes; i++) {
        memcpy(data, canonical, sizeof canonical);
        data[changes[i][0]] = changes[i][1];
        malformed(data, sizeof canonical);
    }
    network_profile_t p = off;
    assert(!unlink(path) && !symlink("missing", path));
    assert(network_profile_load(mac, &p) == -1 && errno == ELOOP);
    assert(!unlink(path) && !mkdir(path, 0700));
    REJECT(network_profile_load(mac, &p));
    assert(!rmdir(path) && !network_profile_save(mac, &dhcp));
}

int main(void)
{
    parsing();
    store();
    records();
    return 0;
}
