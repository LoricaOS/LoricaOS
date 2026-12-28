/* nettest/main.c — minimal outbound TCP HTTP test
 *
 * Waits for DHCP (via sys_netcfg query), then opens a TCP socket to
 * 1.1.1.1:80, sends a bare HTTP/1.0 GET, reads the response, and
 * prints the first ~200 bytes to serial. Used as a vigil oneshot
 * service to verify that outbound TCP works end-to-end.
 */
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <string.h>
#include <stdint.h>
#include <stdio.h>
#include <errno.h>

#include "../../lib/aegis_netcfg.h"
#include "../../lib/tcp_probe.h"

int
main(void)
{
    netcfg_info_t info;
    if (netcfg_wait_ip(&info) < 0) {
        if (errno == ETIMEDOUT)
            dprintf(2, "[NETTEST] no IP after 30s, giving up\n");
        else
            dprintf(2, "[NETTEST] netcfg query failed: %d\n", errno);
        return 1;
    }
    char ip[INET_ADDRSTRLEN];
    dprintf(2, "[NETTEST] got ip=%s\n", inet_ntop(AF_INET, &info.ip, ip, sizeof ip));

    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        dprintf(2, "[NETTEST] socket() failed: %d\n", errno);
        return 1;
    }

    /* Connect to 1.1.1.1:80. */
    struct sockaddr_in dst;
    memset(&dst, 0, sizeof(dst));
    dst.sin_family      = AF_INET;
    dst.sin_port        = htons(80);
    dst.sin_addr.s_addr = htonl(0x01010101); /* 1.1.1.1 */
    dprintf(2, "[NETTEST] connecting to 1.1.1.1:80...\n");
    if (connect(fd, (struct sockaddr *)&dst, sizeof(dst)) < 0) {
        dprintf(2, "[NETTEST] connect failed: %d\n", errno);
        close(fd);
        return 1;
    }
    dprintf(2, "[NETTEST] CONNECTED\n");

    /* Send HTTP/1.0 GET. */
    static const char req[] =
        "GET / HTTP/1.0\r\n"
        "Host: 1.1.1.1\r\n"
        "User-Agent: LoricaOS/nettest\r\n"
        "Connection: close\r\n"
        "\r\n";
    size_t rlen = sizeof req - 1;
    if (tcp_send_all(fd, req, rlen) < 0) {
        dprintf(2, "[NETTEST] send failed: %d\n", errno);
        close(fd);
        return 1;
    }
    dprintf(2, "[NETTEST] sent %zu/%zu bytes\n", rlen, rlen);

    /* A TCP segment may carry only part of the status line. Keep the
     * preview bounded, but don't report a lone prefix as the response. */
    char buf[256];
    size_t n = 0;
    while (n < sizeof buf - 1 && !memchr(buf, '\n', n)) {
        ssize_t got = tcp_recv(fd, buf + n, sizeof buf - 1 - n);
        if (got <= 0) {
            dprintf(2, "[NETTEST] recv returned %zd\n", got);
            close(fd);
            return 1;
        }
        n += (size_t)got;
    }
    buf[n] = '\0';
    if (!probe_http_status(buf)) {
        dprintf(2, "[NETTEST] invalid HTTP response\n");
        close(fd);
        return 1;
    }
    /* Strip \r so serial output isn't doubled. */
    size_t j, k = 0;
    for (j = 0; j < n; j++) {
        if (buf[j] == '\r') continue;
        if (buf[j] == '\n' && k > 0 && buf[k-1] == '\n') continue; /* collapse */
        buf[k++] = buf[j];
    }
    buf[k] = '\0';

    dprintf(2, "[NETTEST] recv %zu bytes:\n%s\n[NETTEST] --- end ---\n", n, buf);
    close(fd);
    return 0;
}
