/* sshd — minimal TCP superserver front-end for tinysshd.
 *
 * TinySSH's tinysshd does not listen()/accept() itself; it speaks the SSH
 * protocol on stdin/stdout and is meant to be run per-connection by a TCP
 * superserver (tcpserver, tcpsvd, inetd, systemd socket activation). This is
 * that front-end: listen on :22, accept, fork, hand the connected socket to
 * tinysshd as fd 0/1, and let tinysshd do the SSH handshake + session.
 *
 * Modelled on user/bin/httpd. Children are reaped by a real SIGCHLD
 * handler (not SIG_IGN) so the concurrency-cap counter stays accurate.
 */
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <unistd.h>
#include <string.h>
#include <signal.h>
#include <errno.h>

extern char **environ;

static void log_str(const char *s) { write(2, s, strlen(s)); }

#define SSHKEYDIR "/etc/tinyssh/sshkeydir"

/* Bound the number of concurrent connection handlers. Each tinysshd does a
 * 256KB-stack post-quantum KEX, so an unbounded fork-per-connection accept loop
 * is a cheap remote memory-exhaustion / fork-storm amplifier. */
#define MAX_CHILDREN 16
static volatile sig_atomic_t g_children = 0;

/* Reap finished handlers and free their slot. WNOHANG loop drains all that
 * exited since the last signal. */
static void sigchld_handler(int sig)
{
    (void)sig;
    int saved_errno = errno;
    for (;;) {
        pid_t pid = waitpid(-1, NULL, WNOHANG);
        if (pid < 0 && errno == EINTR) continue;
        if (pid <= 0) break;
        if (g_children > 0) g_children--;
    }
    errno = saved_errno;
}

int main(void)
{
    int srv, cli, yes = 1;
    struct sockaddr_in addr;

    /* Tighten umask before generating host keys so tinysshd-makekey writes the
     * ed25519 SECRET host key restrictively (not world-readable). */
    umask(077);

    /* Ensure ed25519 host keys exist (first boot generates them). Done before
     * the SIGCHLD handler is installed so this waitpid() is unambiguous.
     * A nonzero exit can indicate existing keys. Distinguish that from a
     * failure to launch or reap the helper. */
    {
        pid_t kp = fork();
        if (kp == 0) {
            char *kargv[] = { "tinysshd-makekey", SSHKEYDIR, NULL };
            execve("/bin/tinysshd-makekey", kargv, environ);
            _exit(127);
        }
        if (kp < 0) {
            log_str("[SSHD] cannot start host key setup\n");
            return 1;
        }
        int st;
        pid_t waited;
        do waited = waitpid(kp, &st, 0); while (waited < 0 && errno == EINTR);
        if (waited != kp || !WIFEXITED(st) || WEXITSTATUS(st) == 127) {
            log_str("[SSHD] host key setup failed\n");
            return 1;
        }
        if (WEXITSTATUS(st) != 0)
            log_str("[SSHD] host key setup skipped or failed; existing keys required\n");
    }

    /* Reap connection handlers via a real SIGCHLD handler (not SIG_IGN) so we
     * can keep an accurate live-child count for the concurrency cap. SA_RESTART
     * keeps accept() from spuriously returning EINTR. */
    {
        struct sigaction sa;
        memset(&sa, 0, sizeof sa);
        sa.sa_handler = sigchld_handler;
        sa.sa_flags   = SA_RESTART | SA_NOCLDSTOP;
        if (sigaction(SIGCHLD, &sa, NULL) < 0) {
            log_str("[SSHD] SIGCHLD setup failed\n");
            return 1;
        }
    }

    srv = socket(AF_INET, SOCK_STREAM, 0);
    if (srv < 0) { log_str("[SSHD] socket() failed\n"); return 1; }
    if (setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes) < 0)
        log_str("[SSHD] SO_REUSEADDR unavailable\n");

    memset(&addr, 0, sizeof addr);
    addr.sin_family      = AF_INET;
    addr.sin_port        = htons(22);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(srv, (struct sockaddr *)&addr, sizeof addr) < 0) {
        log_str("[SSHD] bind :22 failed\n");
        return 1;
    }
    if (listen(srv, 8) < 0) { log_str("[SSHD] listen() failed\n"); return 1; }
    log_str("[SSHD] listening on :22\n");
    log_str("[SSHD] SSH sessions unavailable on strict Aegis\n");

    for (;;) {
        cli = accept(srv, NULL, NULL);
        if (cli < 0) {
            if (errno == EINTR || errno == ECONNABORTED || errno == ECONNRESET) continue;
            int err = errno;
            log_str("[SSHD] accept failed\n");
            if (err == EBADF || err == EINVAL || err == ENOTSOCK) return 1;
            sleep(1);
            continue;
        }

        /* Concurrency cap: refuse new connections once MAX_CHILDREN handlers
         * are in flight. Dropping past the cap bounds memory/PID use under a
         * connection flood; legitimate clients retry. */
        if (g_children >= MAX_CHILDREN) {
            log_str("[SSHD] at capacity, dropping connection\n");
            close(cli);
            continue;
        }

        /* Count the child BEFORE fork: an after-fork `g_children++` raced the
         * SIGCHLD reaper — a child that exited before the parent's ++ let the
         * handler decrement first (guarded at 0), so the later ++ over-counted.
         * The drift is monotonic and only climbs toward MAX_CHILDREN, eventually
         * wedging accept() for good (a low-rate remote DoS). Incrementing first
         * makes the reap always balance a real increment. */
        g_children++;
        pid_t pid = fork();
        if (pid < 0) {
            g_children--;   /* fork failed: nothing will be reaped for it */
            log_str("[SSHD] handler fork failed\n");
            close(cli);
            continue;
        }
        if (pid == 0) {
            /* Child: connected socket becomes tinysshd's stdin/stdout. */
            char *argv[] = { "tinysshd", "-v", SSHKEYDIR, NULL };
            /* Restore default SIGCHLD: the parent's handler is inherited across
             * execve, and tinysshd's signing/auth subprocesses rely on
             * waitpid() — an auto-reaping disposition would make the fast
             * signing child vanish before waitpid (ECHILD → kexdh failure). */
            if (signal(SIGCHLD, SIG_DFL) == SIG_ERR || close(srv) < 0 ||
                (cli != 0 && dup2(cli, 0) < 0) ||
                (cli != 1 && dup2(cli, 1) < 0) ||
                (cli > 1 && close(cli) < 0)) {
                log_str("[SSHD] handler setup failed\n");
                _exit(127);
            }
            execve("/bin/tinysshd", argv, environ);
            log_str("[SSHD] exec /bin/tinysshd failed\n");
            _exit(127);
        }
        /* parent: already counted this child before fork */
        close(cli);
    }
    return 0;
}
