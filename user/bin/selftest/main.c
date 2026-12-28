/* /bin/selftest — boot-time OS self-test launcher.
 *
 * Vigil starts this oneshot only on a `selftest` boot. Recheck the token here
 * for direct invocations. When enabled it execs the userland security
 * probe /bin/captest, whose "[CAPTEST] ALL PASS" line the harness greps for:
 * every privileged operation must be DENIED to an ordinary baseline-cap process
 * (no ambient authority in userland, the OS-side counterpart to the kernel's
 * own capability test).
 */
#include <stdio.h>
#include <unistd.h>
#include "../../lib/boot_cmdline.h"

extern char **environ;

int main(void)
{
    if (!boot_has_token("selftest")) return 0;

    dprintf(2, "[SELFTEST] running captest baseline probe\n");
    /* vigil closes stdout (fd 1) for non-login services; captest prints its
     * [CAPTEST] results to stdout. Point fd 1 at the console (fd 2, still open)
     * so the probe's output reaches the serial log the harness greps. */
    dup2(2, 1);
    char *av[] = { "captest", 0 };
    execve("/bin/captest", av, environ);
    dprintf(2, "[SELFTEST] FAIL: could not exec /bin/captest\n");
    return 1;
}
