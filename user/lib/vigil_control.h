#ifndef LORICA_VIGIL_CONTROL_H
#define LORICA_VIGIL_CONTROL_H

#ifndef VIGIL_CMD_PATH
#define VIGIL_CMD_PATH "/run/vigil.cmd"
#endif
#ifndef VIGIL_PID_PATH
#define VIGIL_PID_PATH "/run/vigil.pid"
#endif
#define VIGIL_SERVICE_NAME_SIZE 64

/* A service is one directory entry and must survive a line-based command. */
static inline int vigil_service_name_valid(const char *s)
{
    if (!*s || *s == '.' || *s == ' ') return 0;
    unsigned n = 0;
    while (s[n]) {
        unsigned char c = (unsigned char)s[n++];
        if (n >= VIGIL_SERVICE_NAME_SIZE || c < ' ' || c == 127 || c == '/')
            return 0;
    }
    return s[n - 1] != ' ';
}

#endif
