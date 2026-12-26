/* Diskless startup fixture. Link into ONE real panel with
 * -Wl,--wrap=lumen_connect. Fail its first connection attempt without
 * asking Vigil to stop it; the replacement must run normally. */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <unistd.h>

int __real_lumen_connect(void);

int __wrap_lumen_connect(void)
{
    int once = open("/run/panel-startup-probe", O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (once >= 0) {
        close(once);
        dprintf(2, "[PANEL-PROBE] exiting before connect pid=%d\n", (int)getpid());
        _exit(97);
    }
    if (errno != EEXIST) _exit(98);
    return __real_lumen_connect();
}
