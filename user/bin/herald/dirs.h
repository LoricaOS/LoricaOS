#ifndef HERALD_DIRS_H
#define HERALD_DIRS_H

#include <errno.h>
#include <string.h>
#include <sys/stat.h>

#define HERALD_PATH_MAX 768

/* Callers validate archive and transaction paths before creating directories.
 * Check the full length before creating any prefix. An existing component must
 * be a directory in its own right, never a symlink to one. */
static inline int mkdir_path(const char *path, int parents_only)
{
    char tmp[HERALD_PATH_MAX];
    if (!path || !*path) { errno = EINVAL; return -1; }
    if (strlen(path) >= sizeof(tmp)) { errno = ENAMETOOLONG; return -1; }
    strcpy(tmp, path);

    for (char *p = tmp; ; p++) {
        if (*p != '/' && *p != '\0') continue;
        if (!*p && parents_only) break;
        if (p != tmp && p[-1] != '/') {
            char end = *p;
            *p = '\0';
            if (mkdir(tmp, 0755) != 0) {
                struct stat st;
                if (errno != EEXIST || lstat(tmp, &st) != 0) return -1;
                if (!S_ISDIR(st.st_mode)) { errno = ENOTDIR; return -1; }
            }
            *p = end;
        }
        if (!*p) break;
    }
    return 0;
}

static inline int mkdir_p(const char *path)
{
    return mkdir_path(path, 0);
}

static inline int mkdir_parents(const char *path)
{
    return mkdir_path(path, 1);
}

#endif
