/* Disposable diskless Lumen only. First request fails locally; the user
 * must dismiss the error and explicitly confirm a second request. */
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <unistd.h>

int __real_kill(pid_t, int);

int __wrap_kill(pid_t pid, int sig)
{
    static int refused;
    if (pid != 1 || (sig != SIGINT && sig != SIGTERM)) _exit(97);
    if (!refused) {
        refused = 1;
        dprintf(2, "[POWER-PROBE] first signal refused\n");
        errno = EPERM;
        return -1;
    }
    dprintf(2, "[POWER-PROBE] retry\n");
    return __real_kill(pid, sig);
}
