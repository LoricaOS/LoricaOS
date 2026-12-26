/* Disposable Lumen build ONLY. --wrap=write alone preserves the original
 * lock control. For the full matrix also use -DLOSS_MATRIX -Wl,--wrap=read.
 * No process lookup, external signal or test control in the installed OS. */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <unistd.h>

ssize_t __real_write(int fd, const void *data, size_t n);

#ifdef LOSS_MATRIX
ssize_t __real_read(int fd, void *data, size_t n);

ssize_t __wrap_read(int fd, void *data, size_t n)
{
    ssize_t got = __real_read(fd, data, n);
    /* Ctrl+G in the active compositor's normal keyboard dispatch. */
    if (fd == 0 && got == 1 && *(char *)data == 7) {
        dprintf(2, "[LOSS-PROBE] exiting during use\n");
        _exit(97);
    }
    return got;
}
#endif

ssize_t __wrap_write(int fd, const void *data, size_t n)
{
    if (fd <= 2 || n != 1) return __real_write(fd, data, n);
    char byte = *(const char *)data;
#ifdef LOSS_MATRIX
    /* First compositor only, after listen but before Bastion gets R.
     * Each VM has a fresh, volatile live home. */
    if (byte == 'R') {
        int once = open(".loss-startup", O_CREAT | O_EXCL | O_WRONLY, 0600);
        if (once >= 0) {
            close(once);
            dprintf(2, "[LOSS-PROBE] exiting before ready\n");
            _exit(97);
        }
        if (errno != EEXIST) _exit(98);
    }
#endif
    if (byte == 'L') {
        if (__real_write(fd, data, n) != 1) _exit(98);
        sleep(2);
        dprintf(2, "[LOSS-PROBE] exiting while locked\n");
        _exit(97);
    }
    return __real_write(fd, data, n);
}
