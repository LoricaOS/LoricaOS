#include <stdio.h>
#include <unistd.h>

int main(void)
{
    /* Use the same Vigil service teardown as shutdown. */
    execl("/bin/shutdown", "shutdown", "-r", (char *)NULL);
    perror("reboot: /bin/shutdown");
    return 1;
}
