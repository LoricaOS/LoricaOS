/* Live QA only. Validate both HTTPS responses before starting a renderer. */
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include "../view/frame.h"

enum { MAX_BODY = 3000 };
static const char *const urls[] = { "https://example.com/", "https://example.com/s.js" };

#ifndef QA_BIN
#define QA_BIN "/bin"
#endif

/* Capture stdout in a private ramfs file. Curl appends exactly three HTTP
 * status digits after the body. Its exit code also has to indicate success. */
static int fetch(int relay, const char *url, unsigned char *out)
{
    char name[] = LANTERN_RUNTIME "/lantern-fetch-XXXXXX";
    int fd = mkstemp(name);
    if (fd < 0) return -1;
    int result = -1;
    if (unlink(name)) goto done;
    pid_t pid = fork();
    if (pid < 0) goto done;
    if (!pid) {
        if (relay >= 0) close(relay);
        if (dup2(fd, STDOUT_FILENO) < 0) _exit(126);
        if (fd != STDOUT_FILENO) close(fd);
        char *const env[] = { NULL };
        execle(QA_BIN "/curl", "curl", "-q", "-4", "-fsS",
               "--cacert", "/etc/ssl/certs/ca-certificates.crt",
               "--max-time", "25", "--max-filesize", "3000",
               "--write-out", "%{http_code}", url, (char *)NULL, env);
        _exit(127);
    }
    int status;
    while (waitpid(pid, &status, 0) < 0)
        if (errno != EINTR) goto done;
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        /* The graphical service starts before DHCP on some live boots.
         * Retry only DNS/connect failures, never HTTP or content errors. */
        if (WIFEXITED(status) && (WEXITSTATUS(status) == 6 || WEXITSTATUS(status) == 7)) {
            errno = ENETUNREACH;
            goto done;
        }
        fprintf(stderr, "[LANTERN-QA] curl failed for %s (wait status %d)\n", url, status);
        errno = EIO;
        goto done;
    }
    if (lseek(fd, 0, SEEK_SET) < 0) goto done;
    size_t size = 0;
    while (size < MAX_BODY + 4) {
        ssize_t n = read(fd, out + size, MAX_BODY + 4 - size);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) goto done;
        if (!n) break;
        size += (size_t)n;
    }
    if (size < 4 || size > MAX_BODY + 3 || memcmp(out + size - 3, "200", 3)) {
        fprintf(stderr, "[LANTERN-QA] invalid length or HTTP status for %s\n", url);
        errno = EPROTO;
        goto done;
    }
    result = (int)size - 3;
    fprintf(stderr, "[LANTERN-QA] HTTPS 200 %s (%d bytes)\n", url, result);
done:
    close(fd);
    return result;
}

#ifdef NATIVE_LIVE
#define SITE LANTERN_RUNTIME "/lantern-site"

static int save(const char *path, const unsigned char *data, size_t size)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0) return -1;
    while (size) {
        ssize_t n = write(fd, data, size);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        size -= (size_t)n;
        data += n;
    }
    if (!close(fd) && !size) return 0;
    unlink(path);
    errno = EIO;
    return -1;
}

/* The caller starts WebKit only after both files have closed successfully.
 * A previous guest session's directory is never reused or overwritten. */
int fetch_live_site(void)
{
    unsigned char bodies[2][MAX_BODY + 4];
    int lengths[2];
    for (unsigned i = 0; i < 2; ++i) {
        for (int attempt = 0; ; ++attempt) {
            lengths[i] = fetch(-1, urls[i], bodies[i]);
            if (lengths[i] >= 0) break;
            if (errno != ENETUNREACH || attempt == 4) return -1;
            sleep(1);
        }
    }
    if (mkdir(SITE, 0700)) return -1;
    if (save(SITE "/index.html", bodies[0], lengths[0]) == 0) {
        if (save(SITE "/s.js", bodies[1], lengths[1]) == 0) return 0;
        unlink(SITE "/index.html");
    }
    rmdir(SITE);
    return -1;
}
#else
int send_live(int fd)
{
    /* Four spare bytes hold the current status suffix and overflow probe.
     * Each following body replaces the previous status suffix. */
    unsigned char wire[8 + MAX_BODY * 2 + 4];
    size_t total = 8;
    for (unsigned i = 0; i < 2; ++i) {
        int n = fetch(fd, urls[i], wire + total);
        if (n < 0) return -1;
        for (unsigned j = 0; j < 4; ++j)
            wire[4 * i + j] = (unsigned char)((uint32_t)n >> (8 * j));
        total += (size_t)n;
    }
    for (size_t pos = 0; pos < total;) {
        ssize_t n = send(fd, wire + pos, total - pos, MSG_NOSIGNAL);
        if (n < 0 && errno == EINTR) continue;
        if (!n) errno = EPIPE;
        if (n <= 0) return -1;
        pos += (size_t)n;
    }
    return 0;
}
#endif
