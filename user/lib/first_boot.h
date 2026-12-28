#ifndef LORICA_FIRST_BOOT_H
#define LORICA_FIRST_BOOT_H

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <unistd.h>

#define CONFIGURED_MARK "/etc/aegis/configured"

/* Aegis ext2 can return EPERM from unlink for an absent leaf. Confirm
 * absence rather than ignoring a real permission error on an existing file. */
static inline int remove_boot_file(const char *path)
{
    if (unlink(path) == 0 || errno == ENOENT) return 0;
    if (errno == EPERM) {
        if (access(path, F_OK) != 0 && errno == ENOENT) return 0;
        errno = EPERM;
    }
    return -1;
}

/* Even an empty marker closes the kernel's first-boot exception. Keep the
 * final name absent until the complete marker has been written and closed. */
static inline int mark_configured(void)
{
    const char tmp[] = CONFIGURED_MARK ".tmp";
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0644);
    if (fd < 0) return -1;
    ssize_t n = write(fd, "1\n", 2);
    int err = n < 0 ? errno : n != 2 ? EIO : 0;
    if (!err && fsync(fd) != 0) err = errno;
    if (close(fd) != 0 && !err) err = errno;
    if (!err && rename(tmp, CONFIGURED_MARK) != 0) err = errno;
    if (err) {
        unlink(tmp);
        errno = err;
        return -1;
    }
    sync();
    return 0;
}

#endif
