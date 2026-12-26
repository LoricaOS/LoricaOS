#include <unistd.h>
#include <stdio.h>

int main(void)
{
    /* Reuse the existing PID 1 signal helper, not another PROC_READ
     * grant or a reset that bypasses session and service shutdown. */
    execl("/bin/shutdown", "shutdown", "--reboot", (char *)NULL);
    perror("reboot: /bin/shutdown");
    return 1;
}
