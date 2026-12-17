/* Disposable Lumen app only: /apps/scopeprobe/scopeprobe, no grants.
 * Leave a new-session grandchild for init after its launcher exits. */
#define _GNU_SOURCE
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static volatile sig_atomic_t requested;

static void on_term(int sig)
{
    (void)sig;
    requested = 1;
}

int main(int argc, char **argv)
{
    if (argc == 1) {
        pid_t child = fork();
        if (child < 0) return 1;
        if (!child) {
            if (setsid() < 0) _exit(2);
            pid_t grandchild = fork();
            if (grandchild < 0) _exit(3);
            if (grandchild) _exit(0);
            /* As on the real launch path, exec for fresh baseline policy. */
            execl("/apps/scopeprobe/scopeprobe", "scopeprobe", "--adopted", (char *)NULL);
            _exit(4);
        }
        int status;
        pid_t done;
        do done = waitpid(child, &status, 0); while (done < 0 && errno == EINTR);
        return done != child || !WIFEXITED(status) || WEXITSTATUS(status) != 0;
    }
    if (argc != 2 || strcmp(argv[1], "--adopted")) return 5;
    for (int i = 0; i < 200 && getppid() != 1; ++i) usleep(10000);
    if (getppid() != 1 || syscall(523, 0L, 0L) != 1) return 6;
    /* Keep only the launcher's existing diagnostic descriptor. */
    if (signal(SIGTERM, on_term) == SIG_ERR) return 7;
    close(0);
    close(1);
    dprintf(2, "[DETACHED] adopted pid=%d\n", (int)getpid());
    for (int i = 0; i < 300; ++i) {
        if (requested) {
            requested = 0;
            dprintf(2, "[DETACHED] TERM pid=%d\n", (int)getpid());
        }
        usleep(100000);
    }
    dprintf(2, "[DETACHED] survived\n");
    return 8;
}
