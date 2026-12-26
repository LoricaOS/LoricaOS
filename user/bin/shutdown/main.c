#include <signal.h>
#include <stdio.h>
#include <string.h>

int main(int argc, char **argv)
{
    int restart = argc == 2 && !strcmp(argv[1], "--reboot");
    if (argc != 1 && !restart) {
        fprintf(stderr, "usage: shutdown [--reboot]\n");
        return 2;
    }
    if (kill(1, restart ? SIGINT : SIGTERM) < 0) {
        perror("shutdown");
        return 1;
    }
    return 0;
}
