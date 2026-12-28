/* chronos — Simple SNTP time synchronization daemon for LoricaOS.
 *
 * Sends NTP requests to time.google.com (216.239.35.0:123),
 * extracts the transmit timestamp, and sets the kernel wall clock
 * via clock_settime(CLOCK_REALTIME). Re-syncs every hour.
 *
 * Retries on failure with 60-second backoff, so it naturally succeeds
 * once the network (DHCP) is up. */

#include <stdio.h>
#include <errno.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <time.h>
#include <sys/time.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>

#define NTP_PORT       123
#define NTP_EPOCH_DIFF 2208988800UL
#define SYNC_INTERVAL  3600
#define RETRY_INTERVAL 60
/* time.google.com primary */
#define NTP_SERVER     "216.239.35.0"

/* Read up to len bytes, including short reads, and close the descriptor.
 * A partial result followed by an I/O error is not usable. */
static ssize_t read_and_close(int fd, unsigned char *buf, size_t len)
{
    size_t used = 0;
    while (used < len) {
        ssize_t n = read(fd, buf + used, len - used);
        if (n == 0) break;
        if (n < 0) {
            if (errno == EINTR) continue;
            int err = errno;
            close(fd);
            errno = err;
            return -1;
        }
        used += (size_t)n;
    }
    return close(fd) < 0 ? -1 : (ssize_t)used;
}

/* Settings writes "on\n" or "off\n" via sys_set_ntp. Only an absent
 * setting enables the default. Retry unreadable or malformed settings. */
static int ntp_enabled(void)
{
    int fd = open("/etc/aegis/ntp", O_RDONLY);
    if (fd < 0) {
        if (errno == ENOENT) return 1;
        perror("chronos: open /etc/aegis/ntp");
        return 0;
    }
    unsigned char buf[5];  /* one byte beyond the longest valid setting */
    ssize_t n = read_and_close(fd, buf, sizeof buf);
    if (n < 0) {
        perror("chronos: read /etc/aegis/ntp");
        return 0;
    }
    if (n && buf[n - 1] == '\n') n--;
    if (n == 2 && !memcmp(buf, "on", 2)) return 1;
    if (n == 3 && !memcmp(buf, "off", 3)) return 0;
    fprintf(stderr, "chronos: invalid /etc/aegis/ntp setting\n");
    return 0;
}

/* Relative sleeps follow elapsed time across wall-clock changes. Resume
 * the unslept fraction if a signal interrupts startup, retry or resync. */
static void wait_for(time_t seconds, long nanoseconds)
{
    struct timespec delay = { seconds, nanoseconds };
    while (nanosleep(&delay, &delay) < 0 && errno == EINTR) {}
}

/* Anchor each successful poll to the previous monotonic deadline. Neither
 * the time spent on the exchange nor late wakeups should accumulate. */
static void wait_for_poll(struct timespec *next, time_t delay)
{
    struct timespec now;
    if (delay == SYNC_INTERVAL && next->tv_nsec >= 0 &&
        clock_gettime(CLOCK_MONOTONIC, &now) == 0) {
        next->tv_sec += delay;
        time_t sec = next->tv_sec - now.tv_sec;
        long nsec = next->tv_nsec - now.tv_nsec;
        if (nsec < 0) { sec--; nsec += 1000000000; }
        /* A very late wake must not cause two polls in quick succession. */
        if (sec >= RETRY_INTERVAL) {
            wait_for(sec, nsec);
            return;
        }
    }

    /* First poll is immediate. Keep the full retry backoff and restart
     * the schedule after a missed deadline or an unavailable clock. */
    if (delay) wait_for(delay, 0);
    if (clock_gettime(CLOCK_MONOTONIC, next) < 0) next->tv_nsec = -1;
}

int main(void)
{
    /* Wait for the network before the first sync. DHCP writes /etc/resolv.conf
     * immediately after it configures the interface + gateway (SYS_NETCFG), so
     * the file's presence means a usable route exists. Firing an NTP request
     * before then makes the kernel spend ~5s on a doomed ARP resolve and log a
     * spurious "chronos: sendto failed" during boot. Bounded to ~30s so a box
     * that never gets a lease still falls through to the normal 60s retry loop. */
    for (int i = 0; i < 300 && access("/etc/resolv.conf", F_OK) != 0; i++) {
        wait_for(0, 100 * 1000 * 1000);  /* 100 ms */
    }

    struct timespec next = { .tv_nsec = -1 };
    time_t delay = 0;
    for (;;) {
        wait_for_poll(&next, delay);
        delay = RETRY_INTERVAL;
        if (!ntp_enabled()) continue;

        int fd = socket(AF_INET, SOCK_DGRAM, 0);
        if (fd < 0) {
            fprintf(stderr, "chronos: socket failed\n");
            continue;
        }
        struct timeval timeout = { 10, 0 };
        if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO,
                       &timeout, sizeof(timeout)) < 0) {
            fprintf(stderr, "chronos: receive timeout setup failed\n");
            close(fd);
            continue;
        }

        struct sockaddr_in srv;
        memset(&srv, 0, sizeof(srv));
        srv.sin_family = AF_INET;
        srv.sin_port = htons(NTP_PORT);
        inet_aton(NTP_SERVER, &srv.sin_addr);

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
        int rfd = open("/dev/urandom", O_RDONLY);
        if (rfd < 0 || read_and_close(rfd, nonce, sizeof nonce) != sizeof nonce) {
            fprintf(stderr, "chronos: cannot read NTP nonce from /dev/urandom\n");
            close(fd);
            continue;
        }
        memcpy(&pkt[40], nonce, sizeof(nonce));

        if (sendto(fd, pkt, 48, 0,
                   (struct sockaddr *)&srv, sizeof(srv)) != 48) {
            fprintf(stderr, "chronos: sendto failed\n");
            close(fd);
            continue;
        }

        /* Read response, capturing the sender so we can reject datagrams that
         * did not come from the server we queried. */
        memset(pkt, 0, sizeof(pkt));
        struct sockaddr_in from = {0};
        socklen_t fromlen = sizeof(from);
        int n = (int)recvfrom(fd, pkt, 48, 0,
                              (struct sockaddr *)&from, &fromlen);
        if (n < 0) perror("chronos: recvfrom");
        close(fd);

        if (n < 48) {
            if (n >= 0) fprintf(stderr, "chronos: short NTP response (%d bytes)\n", n);
            continue;
        }

        /* Source must be the NTP server:123 we queried. */
        if (fromlen != sizeof from || from.sin_family != AF_INET ||
            from.sin_addr.s_addr != srv.sin_addr.s_addr ||
            from.sin_port != srv.sin_port) {
            fprintf(stderr, "chronos: NTP response from unexpected source\n");
            continue;
        }

        /* Only synchronized v3/v4 server replies can supply the time.
         * Stratum 0 is a denial (Kiss-o'-Death), 16+ is unsynchronized. */
        unsigned version = (pkt[0] >> 3) & 7;
        if ((pkt[0] & 0x07) != 4 || (pkt[0] >> 6) == 3 ||
            (version != 3 && version != 4) || !pkt[1] || pkt[1] >= 16 ||
            memcmp(&pkt[24], nonce, sizeof(nonce)) != 0) {
            fprintf(stderr, "chronos: NTP response failed validation\n");
            continue;
        }

        /* Transmit time is seconds since 1900 plus a binary fraction. */
        uint32_t ntp_sec, ntp_frac;
        memcpy(&ntp_sec, &pkt[40], 4);
        memcpy(&ntp_frac, &pkt[44], 4);
        ntp_sec = ntohl(ntp_sec);

        /* This client only handles NTP era 0 (through February 2036). */
        if (ntp_sec < NTP_EPOCH_DIFF) {
            fprintf(stderr, "chronos: invalid NTP timestamp\n");
            continue;
        }

        uint64_t unix_sec = (uint64_t)ntp_sec - NTP_EPOCH_DIFF;

        /* Settings may have turned sync off while we waited for the reply. */
        if (!ntp_enabled()) continue;
        struct timespec ts;
        ts.tv_sec = (time_t)unix_sec;
        ts.tv_nsec = (long)(((uint64_t)ntohl(ntp_frac) * 1000000000) >> 32);
        if (clock_settime(CLOCK_REALTIME, &ts) < 0) {
            perror("chronos: clock_settime");
            continue;
        }

        /* Format time for display */
        {
            time_t t = (time_t)unix_sec;
            struct tm *tm = gmtime(&t);
            if (tm) {
                fprintf(stderr,
                        "[CHRONOS] time synced: %04d-%02d-%02d %02d:%02d:%02d UTC\n",
                        tm->tm_year + 1900, tm->tm_mon + 1, tm->tm_mday,
                        tm->tm_hour, tm->tm_min, tm->tm_sec);
            } else {
                fprintf(stderr, "[CHRONOS] time synced: epoch=%lu\n",
                        (unsigned long)unix_sec);
            }
        }

        /* Re-sync in 1 hour */
        delay = SYNC_INTERVAL;
    }

    return 0;
}
