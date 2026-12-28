/* hostname — print or set the running system's hostname.
 * Setting requires CAP_KIND_POWER (granted via /etc/aegis/caps.d/hostname). */
#define _GNU_SOURCE
#include <unistd.h>
#include <sys/utsname.h>
#include <stdio.h>
#include <string.h>

#define AEGIS_HOSTNAME_MAX 64

int
main(int argc, char **argv)
{
    if (argc > 2) {
        fputs("usage: hostname [name]\n", stderr);
        return 1;
    }
    if (argc == 2) {
        size_t len = strlen(argv[1]);
        if (len > AEGIS_HOSTNAME_MAX) {
            fprintf(stderr, "hostname: name exceeds %d bytes\n", AEGIS_HOSTNAME_MAX);
            return 1;
        }
        if (sethostname(argv[1], len) != 0) {
            perror("hostname: sethostname");
            return 1;
        }
    }

    struct utsname u;
    if (uname(&u) != 0) {
        perror("hostname: uname");
        return 1;
    }
    if (!memchr(u.nodename, '\0', sizeof u.nodename)) {
        fputs("hostname: invalid name returned by uname\n", stderr);
        return 1;
    }
    if (argc == 2) {
        if (strcmp(argv[1], u.nodename) != 0) {
            fputs("hostname: kernel did not apply requested name\n", stderr);
            return 1;
        }
    } else if (puts(u.nodename) == EOF || fflush(stdout) != 0) {
        perror("hostname: stdout");
        return 1;
    }
    return 0;
}
