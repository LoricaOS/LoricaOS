/* httpd_bin.c — minimal HTTP server for socket API testing */
#include <sys/socket.h>
#include <netinet/in.h>
#include <unistd.h>
#include <string.h>
#include <errno.h>
#include <signal.h>

static const char RESPONSE[] =
    "HTTP/1.0 200 OK\r\n"
    "Content-Type: text/plain\r\n"
    "Content-Length: 20\r\n"
    "\r\n"
    "Hello from LoricaOS\n";

static void log_str(const char *s)
{
    write(1, s, strlen(s));
}

static void serve(int cli)
{
    char buf[256];
    ssize_t n;
    do {
        n = read(cli, buf, sizeof buf);
    } while (n < 0 && errno == EINTR);
    if (n <= 0) {
        log_str(n < 0 ? "httpd: read failed\n" : "httpd: empty request\n");
        return;
    }
    log_str("httpd: read done\n");

    size_t sent = 0;
    while (sent < sizeof(RESPONSE) - 1) {
        n = write(cli, RESPONSE + sent, sizeof(RESPONSE) - 1 - sent);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) {
            log_str("httpd: write failed\n");
            return;
        }
        sent += (size_t)n;
    }
    log_str("httpd: write done\n");
}

int main(void)
{
    log_str("httpd: starting\n");

    /* A disconnected client should fail its write, not stop the server. */
    if (signal(SIGPIPE, SIG_IGN) == SIG_ERR)
        { log_str("httpd: SIGPIPE setup failed\n"); return 1; }

    int srv = socket(AF_INET, SOCK_STREAM, 0);
    if (srv < 0) { log_str("httpd: socket() failed\n"); return 1; }
    log_str("httpd: socket ok\n");

    int yes = 1;
    if (setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes)) < 0)
        log_str("httpd: SO_REUSEADDR unavailable\n");

    struct sockaddr_in addr = {0};
    addr.sin_family      = AF_INET;
    addr.sin_port        = __builtin_bswap16(80);
    addr.sin_addr.s_addr = 0;  /* INADDR_ANY */

    if (bind(srv, (struct sockaddr *)&addr, sizeof(addr)) < 0)
        { log_str("httpd: bind() failed\n"); return 1; }
    log_str("httpd: bind ok\n");

    if (listen(srv, 4) < 0)
        { log_str("httpd: listen() failed\n"); return 1; }
    log_str("httpd: listening on :80\n");

    for (;;) {
        log_str("httpd: waiting for connection\n");
        int cli = accept(srv, NULL, NULL);
        if (cli < 0) {
            if (errno == EINTR || errno == ECONNABORTED || errno == ECONNRESET) continue;
            int err = errno;
            log_str("httpd: accept failed\n");
            if (err == EBADF || err == EINVAL || err == ENOTSOCK) return 1;
            sleep(1);
            continue;
        }
        log_str("httpd: accepted connection\n");

        serve(cli);
        log_str(close(cli) < 0 ? "httpd: close failed\n" : "httpd: closed\n");
    }
}
