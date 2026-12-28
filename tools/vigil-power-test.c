/* Exercise both command paths without sending any signals to the host. */
#include <assert.h>
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int requested, fail;

static int request(pid_t pid, int sig)
{
    assert(pid == 1 && !requested);
    if (fail) { errno = EIO; return -1; }
    requested = sig;
    return 0;
}

#define kill request
#define main shutdown_main
#include "../user/bin/shutdown/main.c"
#undef main
#undef kill

static int run_shutdown(const char *path, char *cmd, char *flag, char *end)
{
    assert(!strcmp(path, "/bin/shutdown") && !strcmp(cmd, "shutdown") && !end);
    char *args[] = { cmd, flag, NULL };
    assert(shutdown_main(2, args) == 0 && requested == SIGINT);
    puts("vigil power commands: PASS");
    exit(0);
}

#define execl run_shutdown
#define main reboot_main
#include "../user/bin/reboot/main.c"
#undef main
#undef execl

int main(void)
{
    char *args[] = { "shutdown", "-r", NULL };
    assert(shutdown_main(1, args) == 0 && requested == SIGTERM);
    requested = 0;
    assert(shutdown_main(2, args) == 0 && requested == SIGINT);
    requested = 0;
    args[1] = "-x";
    assert(shutdown_main(2, args) != 0 && !requested);
    fail = 1;
    assert(shutdown_main(1, args) != 0 && !requested);
    fail = 0;
    return reboot_main();
}
