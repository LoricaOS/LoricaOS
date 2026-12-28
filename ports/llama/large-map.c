/* LoricaOS x86-64, linked with --wrap=mmap,--wrap=mmap64,--wrap=munmap.
 * Aegis bounds each page-table walk to 4 GiB. Map large read-only GGUF
 * files in adjacent slices before starting any worker threads. Aegis
 * normally grows mappings upward, but can also reuse a hole. Never
 * replace an existing mapping to force adjacency. */
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/mman.h>

_Static_assert(sizeof(off_t) == 8 && sizeof(void *) == 8, "requires the 64-bit ABI");
#define GIB ((size_t)1 << 30)
#define USER_END (UINT64_C(1) << 47)

extern void *__real_mmap(void *, size_t, int, int, int, off_t);
extern int __real_munmap(void *, size_t);

int __wrap_munmap(void *addr, size_t len)
{
    uintptr_t base = (uintptr_t)addr;
    if (len <= 4 * GIB)
        return __real_munmap(addr, len);
    if (base >= USER_END || len > USER_END - base) {
        errno = EINVAL;
        return -1;
    }
    while (len > GIB) {
        if (__real_munmap((void *)base, GIB) < 0)
            return -1;
        base += GIB;
        len -= GIB;
    }
    return __real_munmap((void *)base, len);
}

void *__wrap_mmap(void *addr, size_t len, int prot, int flags, int fd, off_t off)
{
    int mode = flags;
#ifdef MAP_POPULATE
    mode &= ~MAP_POPULATE;
#endif
    if (len <= 4 * GIB || addr || fd < 0 || prot != PROT_READ ||
        (mode != MAP_PRIVATE && mode != MAP_SHARED))
        return __real_mmap(addr, len, prot, flags, fd, off);

    if (off < 0 || ((uint64_t)off & 4095)) {
        errno = EINVAL;
        return MAP_FAILED;
    }
    if (len > (uint64_t)INT64_MAX - off) {
        errno = EOVERFLOW;
        return MAP_FAILED;
    }
    if (len > USER_END) {
        errno = ENOMEM;
        return MAP_FAILED;
    }

    uintptr_t start = 0;
    size_t done = 0;
    while (done < len) {
        /* Fold a short tail into the last slice. A small standalone tail
         * could land in a previously freed allocation below the model. */
        size_t n = len - done < 2 * GIB ? len - done : GIB;
        void *p = __real_mmap(NULL, n, prot, mode, fd, off + (off_t)done);
        if (p == MAP_FAILED || (done && (uintptr_t)p != start + done)) {
            int saved = p == MAP_FAILED ? errno : ENOMEM;
            if (p != MAP_FAILED)
                __real_munmap(p, n);
            if (done)
                __wrap_munmap((void *)start, done);
            errno = saved;
            return MAP_FAILED;
        }
        if (!done)
            start = (uintptr_t)p;
        done += n;
    }
    return (void *)start;
}

void *__wrap_mmap64(void *addr, size_t len, int prot, int flags, int fd, off_t off)
{
    return __wrap_mmap(addr, len, prot, flags, fd, off);
}
