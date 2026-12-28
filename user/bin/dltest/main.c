/* dltest — TCP download-throughput + integrity probe.
 *
 * Gated behind the `dltest` kernel cmdline token (inert in every other boot,
 * exactly like smpstress / lumen-probe), so the vigil oneshot service can ship
 * in the rootfs without firing in production or breaking the boot oracle.
 *
 * When armed: wait for DHCP, open TCP to DLTEST_HOST:80, GET /ttest.bin with
 * HTTP/1.0 + Connection: close, drain the whole body, and report on
 * /dev/console (→ serial):
 *   [DLTEST] bytes=B ms=T bps=Bps fnv=0xH
 * bytes/fnv let the harness prove byte-exactness against the origin; bps is the
 * measured receive throughput (this exercises exactly the kernel TCP rx ring +
 * window + ACK path we are tuning). vigil does not wire a oneshot's stdio to the
 * console, so we open /dev/console ourselves.
 */
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <string.h>
#include <strings.h>
#include <stdlib.h>
#include <stdint.h>
#include <fcntl.h>
#include <errno.h>
#include <time.h>
#include "../../lib/boot_cmdline.h"
#include "../../lib/aegis_netcfg.h"
#include "../../lib/tcp_probe.h"

#define DLTEST_HOST 0x0A0A0A28u   /* 10.10.10.40 (CT112 nginx) */
#define DLTEST_PORT 80

static int g_con = 2;

static void con(const char *s) { write(g_con, s, strlen(s)); }

static void con_u64(uint64_t n)
{
    char b[24]; int i = 22; b[23] = 0;
    if (n == 0) { con("0"); return; }
    while (n > 0 && i >= 0) { b[i--] = (char)('0' + (int)(n % 10)); n /= 10; }
    con(&b[i + 1]);
}

static void con_hex64(uint64_t n)
{
    static const char hx[] = "0123456789abcdef";
    char b[17]; int i;
    for (i = 15; i >= 0; i--) { b[i] = hx[n & 0xf]; n >>= 4; }
    b[16] = 0;
    con(b);
}

static uint64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

/* The probe hashes a raw file. Zero means the server omitted Content-Length
 * and closes the connection at the end of the response. */
static int valid_headers(char *line, uint64_t *expected)
{
    if (probe_http_status(line) != 200) return 0;
    char *end = strstr(line, "\r\n");
    for (line = end + 2; *line; line = end + 2) {
        end = strstr(line, "\r\n");
        if (!end) return 0;
        *end = '\0';
        char *value = strchr(line, ':');
        if (!value || value == line || strpbrk(line, "\r\n")) return 0;
        *value++ = '\0';
        if (strpbrk(line, " \t") || !strcasecmp(line, "Transfer-Encoding")) return 0;
        if (strcasecmp(line, "Content-Length")) continue;
        value += strspn(value, " \t");
        if (*expected || *value < '0' || *value > '9') return 0;
        errno = 0;
        char *tail;
        *expected = strtoull(value, &tail, 10);
        if (errno || !*expected || tail[strspn(tail, " \t")]) return 0;
    }
    return 1;
}

int
main(void)
{
    if (!boot_has_token("dltest"))
        return 0;

    int c = open("/dev/console", O_WRONLY);
    if (c >= 0) g_con = c;

    netcfg_info_t info;
    if (netcfg_wait_ip(&info) < 0) {
        con(errno == ETIMEDOUT ? "[DLTEST] no IP after 30s\n"
                               : "[DLTEST] netcfg query failed\n");
        return 1;
    }

    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) { con("[DLTEST] socket failed\n"); return 1; }

    struct sockaddr_in dst;
    memset(&dst, 0, sizeof(dst));
    dst.sin_family      = AF_INET;
    dst.sin_port        = htons(DLTEST_PORT);
    dst.sin_addr.s_addr = htonl(DLTEST_HOST);
    if (connect(fd, (struct sockaddr *)&dst, sizeof(dst)) < 0) {
        con("[DLTEST] connect failed\n"); close(fd); return 1;
    }

    static const char req[] =
        "GET /ttest.bin HTTP/1.0\r\n"
        "Host: herald.byexec.com\r\n"
        "User-Agent: LoricaOS/dltest\r\n"
        "Connection: close\r\n"
        "\r\n";
    if (tcp_send_all(fd, req, sizeof req - 1) < 0) {
        con("[DLTEST] send failed\n"); close(fd); return 1;
    }

    /* Drain the response. Strip headers (up to the first CRLFCRLF), then count
     * and FNV-1a-hash every body byte and time the body transfer. */
    static char buf[16384 + 1];
    uint64_t fnv   = 0xcbf29ce484222325ULL;
    const uint64_t prime = 0x100000001b3ULL;
    uint64_t body = 0, expected = 0;
    int      in_body = 0;
    size_t   used = 0;
    uint64_t t0 = 0;
    ssize_t n;
    while ((n = tcp_recv(fd, buf + used, sizeof buf - 1 - used)) > 0) {
        size_t total = used + (size_t)n, j = 0;
        if (!in_body) {
            /* Retain split headers. Only the last three previous bytes can
             * start a delimiter that ends in this read. */
            buf[total] = '\0';
            char *end = strstr(buf + (used > 3 ? used - 3 : 0), "\r\n\r\n");
            if (!end) {
                if (total == sizeof buf - 1) break;
                used = total;
                continue;
            }
            end[2] = '\0';
            if (memchr(buf, 0, (size_t)(end - buf)) || !valid_headers(buf, &expected)) break;
            j = (size_t)(end - buf) + 4;
            used = 0;
            in_body = 1;
            t0 = now_ms();
        }
        body += total - j;
        if (expected && body > expected) break;
        for (; j < total; j++) fnv = (fnv ^ (uint8_t)buf[j]) * prime;
    }
    uint64_t t1 = now_ms();
    close(fd);
    if (n < 0) { con("[DLTEST] recv failed\n"); return 1; }
    if (!in_body || !body || (expected && body != expected)) {
        con("[DLTEST] invalid or incomplete response\n");
        return 1;
    }

    uint64_t ms  = (t0 && t1 > t0) ? (t1 - t0) : 1;
    uint64_t bps = body * 1000u / ms;

    con("[DLTEST] bytes="); con_u64(body);
    con(" ms=");            con_u64(ms);
    con(" bps=");           con_u64(bps);
    con(" fnv=0x");         con_hex64(fnv);
    con("\n[DLTEST] DONE\n");
    return 0;
}
