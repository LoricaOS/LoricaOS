/* Disposable installed-guest fixture. Link only into the test copy of
 * Vigil with --wrap=nanosleep. No new policy, service or control channel.
 * Sample after a complete idle supervisor sleep, never on a drain tick. */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

static int number(const char *s)
{
    char *end;
    long value = strtol(s, &end, 10);
    return *s && !*end && value >= 0 && value <= INT_MAX ? (int)value : -1;
}

static int descriptors(int pid)
{
    char path[48];
    snprintf(path, sizeof(path), "/proc/%d/fd", pid);
    DIR *dir = opendir(path);
    if (!dir) return -1;
    int count = 0, own = 0;
    for (;;) {
        errno = 0;
        struct dirent *e = readdir(dir);
        if (!e) {
            if (errno) count = -1;
            break;
        }
        int fd = number(e->d_name);
        if (fd < 0) continue;
        if (pid == 1 && fd == dirfd(dir)) ++own;
        else ++count;
    }
    if (closedir(dir) || own != (pid == 1)) return -1;
    return count;
}

static int mapped(int pid, char name[32])
{
    char path[48], line[384], state = 0;
    snprintf(path, sizeof(path), "/proc/%d/status", pid);
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    int id = -1, group = -1, kib = -1;
    *name = 0;
    while (fgets(line, sizeof(line), f)) {
        if (sscanf(line, "Name: %31s", name) == 1) continue;
        if (sscanf(line, "State: %c", &state) == 1) continue;
        if (sscanf(line, "Pid: %d", &id) == 1) continue;
        if (sscanf(line, "Tgid: %d", &group) == 1) continue;
        sscanf(line, "VmSize: %d kB", &kib);
    }
    int ok = !ferror(f) && id == pid && group == pid && *name &&
             (state == 'R' || state == 'S');
    fclose(f);
    return ok ? kib : -1;
}

static int free_kib(void)
{
    FILE *f = fopen("/proc/meminfo", "r");
    if (!f) return -1;
    int kib = -1;
    char line[96];
    while (fgets(line, sizeof(line), f))
        if (sscanf(line, "MemFree: %d kB", &kib) == 1) break;
    fclose(f);
    return kib;
}

static void point(const char *name)
{
    char task[32];
    int vm = mapped(1, task), available = free_kib();
    dprintf(2, "[ACCOUNTING] %s %d %d\n", name, vm, available);
}

static void calibrate(void)
{
    enum { SIZE = 4 << 20, RW = PROT_READ | PROT_WRITE };
    point("base");
    unsigned char *p = mmap(NULL, SIZE, RW, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) goto fail;
    point("reserved");
    for (int i = 0; i < SIZE; i += 4096) ((volatile unsigned char *)p)[i] = 1;
    point("touched");
    if (munmap(p, SIZE)) goto fail;
    point("unmapped");
    int fd = memfd_create("measurement", 0);
    if (fd < 0 || ftruncate(fd, SIZE)) goto fail;
    p = mmap(NULL, SIZE, RW, MAP_SHARED, fd, 0);
    if (p == MAP_FAILED) goto fail;
    point("shared");
    unsigned char *alias = mmap(NULL, SIZE, RW, MAP_SHARED, fd, 0);
    if (alias == MAP_FAILED || close(fd)) goto fail;
    for (int i = 0; i < SIZE; i += 4096) {
        ((volatile unsigned char *)p)[i] = 23;
        if (((volatile unsigned char *)alias)[i] != 23) goto fail;
    }
    point("alias");
    if (munmap(p, SIZE) || munmap(alias, SIZE)) goto fail;
    point("released");
    return;
fail:
    dprintf(2, "[ACCOUNTING] failed errno=%d\n", errno);
}

static void sample(void)
{
    struct timespec start, stop;
    if (clock_gettime(CLOCK_MONOTONIC, &start)) return;
    DIR *dir = opendir("/proc");
    if (!dir) return;
    int pids[32], count = 0;
    for (;;) {
        errno = 0;
        struct dirent *e = readdir(dir);
        if (!e) {
            if (errno) count = -1;
            break;
        }
        int pid = number(e->d_name);
        if (pid <= 0) continue;
        if (count == 32) { count = -1; break; }
        pids[count++] = pid;
    }
    if (closedir(dir) || count <= 0) return;
    char rows[1536] = "";
    size_t used = 0;
    for (int i = 0; i < count; ++i) {
        char name[32];
        int pid = pids[i], vm = mapped(pid, name), slots = descriptors(pid);
        int n = snprintf(rows + used, sizeof(rows) - used, " %s:%d:%d:%d",
                         vm < 0 ? "unknown" : name, pid, slots, vm);
        if (n <= 0 || (size_t)n >= sizeof(rows) - used) return;
        used += (size_t)n;
    }
    int available = free_kib();
    if (clock_gettime(CLOCK_MONOTONIC, &stop)) return;
    long us = (stop.tv_sec - start.tv_sec) * 1000000 + (stop.tv_nsec - start.tv_nsec) / 1000;
    dprintf(2, "[METRICS] free=%d us=%ld%s\n", available, us, rows);
}

int __real_nanosleep(const struct timespec *, struct timespec *);
int __wrap_nanosleep(const struct timespec *ts, struct timespec *rest)
{
    static int warmup = 3;
    int rc = __real_nanosleep(ts, rest);
    if (!rc && ts->tv_sec == 1 && !ts->tv_nsec && getpid() == 1) {
        /* Let first-boot helpers exit before calibrating. The driver
         * holds the initial greeter until all calibration points arrive. */
        if (warmup && --warmup == 0) calibrate();
        if (warmup) return rc;
        sample();
    }
    return rc;
}
