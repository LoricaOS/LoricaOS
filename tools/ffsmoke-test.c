/* Run the real FFmpeg paths against a simulated Aegis audio device and time. */
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

static long elapsed, bytes;
static int closed;

static ssize_t audio_write(int fd, const void *buf, size_t len)
{
    assert(fd == 123 && buf && len && !closed);
    if (getenv("FAIL_WRITE") && bytes >= 700 * 192) {
        errno = EIO;
        return -1;
    }
    if (len > 128) len = 128;   /* force partial writes */
    bytes += len;
    return (ssize_t)len;
}

static long audio_position(void)
{
    long fed = bytes / 192;
    if (getenv("STALL") || getenv("FAIL_WRITE"))
        return fed < 700 ? fed : 700;
    /* Short clips only start to play when the device closes. */
    if (!closed) return 0;
    const char *tail = getenv("TAIL_MS");
    if (tail && elapsed >= fed) return fed + strtol(tail, NULL, 10);
    return elapsed < fed ? elapsed : fed;
}

static int tick(const struct timespec *delay)
{
    assert(closed && elapsed < 5000);
    elapsed += delay->tv_sec * 1000 + delay->tv_nsec / 1000000;
    return 0;
}

#define open(path, flags) (!strcmp(path, "/dev/audio") ? 123 : open(path, flags))
#define close(fd) ((fd) == 123 ? (closed = 1, 0) : close(fd))
#define write audio_write
#define syscall(nr) audio_position()
#define clock_gettime(id, ts) (*(ts) = (struct timespec){elapsed / 1000, elapsed % 1000 * 1000000}, 0)
#define nanosleep(delay, rem) tick(delay)
#include "../user/bin/ffsmoke/main.c"
