#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include "../../lib/vigil_control.h"

static int usage(void)
{
    fputs("usage: vigictl <command> [service]\n"
          "  status              - list services on the Vigil console\n"
          "  start <svc>         - start a service\n"
          "  stop <svc>          - stop a service\n"
          "  restart <svc>       - restart a service\n"
          "  shutdown            - graceful shutdown\n"
          "Commands are asynchronous. Success means the request was sent.\n", stderr);
    return 1;
}

/* Vigil is PID 1. The pid file indicates readiness, never an arbitrary
 * process to signal. Reject a malformed or stale PID before writing. */
static int vigil_running(void)
{
    char buf[3];
    int fd = open(VIGIL_PID_PATH, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) return 0;
    size_t n = 0;
    while (n < sizeof(buf)) {
        ssize_t got = read(fd, buf + n, sizeof(buf) - n);
        if (got < 0 && errno == EINTR) continue;
        if (got < 0) { close(fd); return 0; }
        if (!got) break;
        n += (size_t)got;
    }
    close(fd);
    return (n == 1 || (n == 2 && buf[1] == '\n')) && buf[0] == '1';
}

static void discard_cmd(void)
{
    if (unlink(VIGIL_CMD_PATH) < 0 && errno != ENOENT)
        perror("vigictl: cannot remove failed command");
}

static int write_cmd(const char *cmd, const char *name)
{
    /* There is one command slot. Never replace a request awaiting dispatch. */
    int fd = open(VIGIL_CMD_PATH, O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0) return -1;
    int n = dprintf(fd, "%s%s%s\n", cmd, name ? " " : "", name ? name : "");
    int err = n < 0 ? errno : 0;
    if (close(fd) < 0 && !err) err = errno;
    if (!err) return 0;
    discard_cmd();
    errno = err;
    return -1;
}

int main(int argc, char **argv)
{
    if (argc < 2) return usage();
    const char *cmd = argv[1];
    int shutdown = !strcmp(cmd, "shutdown");
    if (shutdown || !strcmp(cmd, "status")) {
        if (argc != 2) return usage();
    } else if (argc != 3 || (strcmp(cmd, "start") && strcmp(cmd, "stop") &&
                             strcmp(cmd, "restart")) || !vigil_service_name_valid(argv[2])) {
        return usage();
    }

    if (!vigil_running()) {
        fputs("vigictl: Vigil is not ready as PID 1\n", stderr);
        return 1;
    }
    if (!shutdown && write_cmd(cmd, argv[2]) < 0) {
        if (errno == EEXIST)
            fputs("vigictl: another command is pending\n", stderr);
        else
            perror("vigictl: cannot write command");
        return 1;
    }
    if (kill(1, shutdown ? SIGTERM : SIGUSR1) < 0) {
        perror("vigictl: cannot signal Vigil");
        if (!shutdown) discard_cmd();
        return 1;
    }
    if (!strcmp(cmd, "status"))
        fputs("vigictl: status requested on the Vigil console\n", stderr);
    else
        fprintf(stderr, "vigictl: %s request sent\n", cmd);
    return 0;
}
