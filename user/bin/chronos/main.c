/* chronos — Simple SNTP time synchronization daemon for LoricaOS.
 *
 * Sends NTP requests to time.google.com (216.239.35.0:123),
 * extracts the transmit timestamp, and sets the kernel wall clock
 * via clock_settime(CLOCK_REALTIME). Re-syncs every hour.
 *
 * Retries on failure with 60-second backoff, so it naturally succeeds
 * once the network (DHCP) is up. */

#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <time.h>
#include <sys/time.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include "../../lib/netcfg.h"

#define NTP_PORT       123
#define NTP_EPOCH_DIFF 2208988800UL
/* time.google.com primary */
#define NTP_SERVER     "216.239.35.0"

/* "Set Automatically" toggle: /etc/aegis/ntp = "off" disables time sync.
 * Missing file = enabled. Do not mistake an I/O error for consent. */
static int ntp_enabled(void)
{
    int fd = open("/etc/aegis/ntp", O_RDONLY);
    if (fd < 0) return errno == ENOENT;
    char buf[8] = {0};
    int n = (int)read(fd, buf, sizeof(buf) - 1);
    close(fd);
    return (n == 2 && !memcmp(buf,"on",2)) || (n == 3 && !memcmp(buf,"on\n",3));
}

static int reply_time(const unsigned char pkt[48], const unsigned char nonce[8],
                      const struct sockaddr_in *from, const struct sockaddr_in *server,
                      time_t *result)
{
    unsigned version = (pkt[0] >> 3) & 7;
    if (from->sin_family != AF_INET || from->sin_addr.s_addr != server->sin_addr.s_addr ||
        from->sin_port != server->sin_port || (version != 3 && version != 4) ||
        pkt[1] == 0 || pkt[1] > 15 || (pkt[0] & 7) != 4 || (pkt[0] >> 6) == 3 ||
        memcmp(pkt+24, nonce, 8)) return -1;

    /* Interpret the 32-bit NTP seconds in the 2020..2099 window, including
     * the February 2036 era rollover. Never accept an unset timestamp. */
    uint32_t seconds;
    memcpy(&seconds,pkt+40,sizeof seconds);
    uint32_t unix_sec = ntohl(seconds) - (uint32_t)NTP_EPOCH_DIFF;
    if (!seconds || unix_sec < 1577836800u || unix_sec >= 4102444800u) return -1;
    *result = (time_t)unix_sec;
    return 0;
}

int main(void)
{
    struct sockaddr_in srv = { .sin_family = AF_INET, .sin_port = htons(NTP_PORT) };
    inet_aton(NTP_SERVER, &srv.sin_addr);

    for (;;) {
        if (!ntp_enabled()) {
            sleep(60);            /* automatic time sync disabled */
            continue;
        }

        /* A local-only lease can still install resolv.conf. This destination
         * is numeric; require a route, not a resolver. Recheck on each retry. */
        int route = netcfg_route(srv.sin_addr.s_addr);
        if (route < 0 && (errno == EINVAL || errno == ENOSYS)) {
            netcfg_info_t net;
            if (!netcfg_read(&net) && netcfg_has_route(&net, srv.sin_addr.s_addr))
                route = 1;
        }
        if (route < 0) {
            sleep(5);
            continue;
        }

        int fd = socket(AF_INET, SOCK_DGRAM, 0);
        if (fd < 0) {
            fprintf(stderr, "chronos: socket failed\n");
            sleep(60);
            continue;
        }
        struct timeval timeout = { 10, 0 };
        if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO,
                       &timeout, sizeof(timeout)) < 0) {
            fprintf(stderr, "chronos: receive timeout setup failed\n");
            close(fd);
            sleep(60);
            continue;
        }

        /* NTP request: LI=0, VN=4, Mode=3 (client). Stamp a random 8-byte nonce
         * into the transmit-timestamp field (bytes 40-47); a genuine server
         * copies it verbatim into the response's ORIGINATE field (bytes 24-31).
         * Verifying that echo below is what makes an off-path spoofer have to
         * guess 64 bits — without it, chronos accepted ANY datagram and let an
         * attacker set the wall clock arbitrarily (which drives TLS validity
         * windows, cert/freshness checks, and log integrity). */
        unsigned char pkt[48];
        unsigned char nonce[8];
        memset(pkt, 0, sizeof(pkt));
        pkt[0] = 0x23;  /* VN=4, Mode=3 */
        {
            int rfd = open("/dev/urandom", O_RDONLY);
            if (rfd < 0 || read(rfd, nonce, sizeof(nonce)) != (ssize_t)sizeof(nonce)) {
                if (rfd >= 0) close(rfd);
                close(fd);
                fprintf(stderr,"chronos: entropy unavailable\n");
                sleep(60);
                continue;
            }
            close(rfd);
        }
        memcpy(&pkt[40], nonce, sizeof(nonce));

        if (sendto(fd, pkt, 48, 0,
                   (struct sockaddr *)&srv, sizeof(srv)) != 48) {
            fprintf(stderr, "chronos: sendto failed\n");
            close(fd);
            sleep(60);
            continue;
        }

        /* Read response, capturing the sender so we can reject datagrams that
         * did not come from the server we queried. */
        memset(pkt, 0, sizeof(pkt));
        struct sockaddr_in from;
        socklen_t fromlen = sizeof(from);
        int n = (int)recvfrom(fd, pkt, 48, 0,
                              (struct sockaddr *)&from, &fromlen);
        close(fd);

        if (n < 48) {
            fprintf(stderr, "chronos: short NTP response (%d bytes)\n", n);
            sleep(60);
            continue;
        }

        struct timespec ts = {0};
        if (fromlen < sizeof(from) || reply_time(pkt,nonce,&from,&srv,&ts.tv_sec)) {
            fprintf(stderr, "chronos: NTP response failed validation\n");
            sleep(60);
            continue;
        }
        if (!ntp_enabled()) continue;
        if (clock_settime(CLOCK_REALTIME, &ts)) {
            perror("chronos: cannot set clock");
            sleep(60);
            continue;
        }

        /* Format time for display */
        {
            time_t t = ts.tv_sec;
            struct tm *tm = gmtime(&t);
            if (tm) {
                fprintf(stderr,
                        "[CHRONOS] time synced: %04d-%02d-%02d %02d:%02d:%02d UTC\n",
                        tm->tm_year + 1900, tm->tm_mon + 1, tm->tm_mday,
                        tm->tm_hour, tm->tm_min, tm->tm_sec);
            } else {
                fprintf(stderr, "[CHRONOS] time synced: epoch=%lu\n",
                        (unsigned long)t);
            }
        }

        /* Re-sync in 1 hour */
        sleep(3600);
    }

    return 0;
}
