/* Vigil → login → interactive shell. This one-use pipe reports startup,
 * not identity or authority. It is never part of a command's environment. */
#ifndef LORICA_CONSOLE_SESSION_H
#define LORICA_CONSOLE_SESSION_H

#include <errno.h>
#include <string.h>
#include <unistd.h>

#define CONSOLE_SESSION_ARG "--console-session"
#define CONSOLE_SESSION_FD 3
#define CONSOLE_SESSION_READY 'R'

/* Only login passes this argument to a login shell, never a PTY, script
 * or shell command. Drop the writer before the first user input or fork. */
static inline int console_session_ready(int argc, char **argv)
{
    if (argc != 2 || argv[0][0] != '-' || strcmp(argv[1], CONSOLE_SESSION_ARG))
        return 0;
    char byte = CONSOLE_SESSION_READY;
    ssize_t n;
    do n = write(CONSOLE_SESSION_FD, &byte, 1); while (n < 0 && errno == EINTR);
    return close(CONSOLE_SESSION_FD) == 0 && n == 1 ? 0 : -1;
}
#endif
