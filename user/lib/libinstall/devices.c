/* Disk discovery is shared with lorica-update. Keep it independent of
 * Setup's media decoder, account personalization and disk writer. */
#include "install_internal.h"
#include "syscalls.h"
#include <stdio.h>
#include <string.h>

int install_list_blkdevs(install_blkdev_t *out, int max)
{
    if (!out || max <= 0) return -1;
    long n = li_blkdev_list(out, (size_t)max * sizeof(*out));
    if (n < 0 || n > max) return -1;
    for (int i = 0; i < n; ++i)
        if (!memchr(out[i].name, 0, sizeof(out[i].name))) return -1;
    return (int)n;
}

int install_has_root(const install_blkdev_t *list, int count, const char *name)
{
    char child[16];
    if (snprintf(child, sizeof(child), "%sp1", name) >= (int)sizeof(child)) return 0;
    for (int i = 0; i < count; ++i)
        if (!strcmp(list[i].name, child)) return 1;
    return 0;
}

int install_disk_has_aegis(const char *name)
{
    install_blkdev_t list[INSTALL_MAX_DEVICES];
    int n = install_list_blkdevs(list, INSTALL_MAX_DEVICES);
    return install_has_root(list, n, name);
}
