#include <signal.h>
#include <stdio.h>
#include <string.h>

int main(int argc, char **argv)
{
    int reboot = argc == 2 && !strcmp(argv[1], "-r");
    if (argc > 1 && !reboot) {
        fputs("usage: shutdown [-r]\n", stderr);
        return 2;
    }
    if (kill(1, reboot ? SIGINT : SIGTERM) < 0) {
        perror(reboot ? "reboot" : "shutdown");
        return 1;
    }
    return 0;
}
