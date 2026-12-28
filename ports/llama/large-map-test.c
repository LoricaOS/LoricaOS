/* cc -std=c11 -D_GNU_SOURCE large-map.c large-map-test.c -o large-map-test */
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/mman.h>

#define GIB (UINT64_C(1) << 30)
#define BASE UINT64_C(0x700000000000)
#define GAP  UINT64_C(0x600000000000)

void *__wrap_mmap(void *, size_t, int, int, int, off_t);
void *__wrap_mmap64(void *, size_t, int, int, int, off_t);
int __wrap_munmap(void *, size_t);

static size_t mapped, retired, detached;
static int calls, fail_at, gap_at;

void *__real_mmap(void *addr, size_t len, int prot, int flags, int fd, off_t off)
{
    assert(addr == NULL && fd == 3);
    assert(prot == PROT_READ && flags == MAP_SHARED);
    assert((uint64_t)off == 8 * GIB + mapped);
    assert(len >= GIB && len <= 4 * GIB);
    if (++calls == fail_at) {
        errno = EIO;
        return MAP_FAILED;
    }
    if (calls == gap_at) {
        detached = len;
        return (void *)GAP;
    }
    void *p = (void *)(BASE + mapped);
    mapped += len;
    return p;
}

int __real_munmap(void *addr, size_t len)
{
    assert(len > 0 && len <= 4 * GIB);
    if ((uintptr_t)addr == GAP) {
        assert(len == detached);
        detached = 0;
    } else {
        assert((uintptr_t)addr == BASE + retired && retired + len <= mapped);
        retired += len;
    }
    errno = EBUSY; /* A successful rollback must preserve the mapping error. */
    return 0;
}

int main(void)
{
    int flags = MAP_SHARED;
#ifdef MAP_POPULATE
    flags |= MAP_POPULATE;
#endif
    const size_t lengths[] = {4 * GIB, 4 * GIB + 1, 5 * GIB, 31 * GIB + 12345};
    for (unsigned i = 0; i < sizeof(lengths) / sizeof(lengths[0]); ++i) {
        size_t n = lengths[i];
        mapped = retired = calls = 0;
        void *p = __wrap_mmap(NULL, n, PROT_READ, i ? flags : MAP_SHARED, 3, 8 * GIB);
        assert((uintptr_t)p == BASE && mapped == n);
        assert(i ? calls > 1 : calls == 1);
        assert(!__wrap_munmap(p, n) && retired == n);
    }

    for (int gap = 0; gap <= 1; ++gap) {
        for (int index = gap ? 2 : 1; index <= 31; ++index) {
            mapped = retired = calls = 0;
            gap_at = gap ? index : 0;
            fail_at = gap ? 0 : index;
            assert(__wrap_mmap64(NULL, 31 * GIB, PROT_READ, flags, 3, 8 * GIB) == MAP_FAILED);
            assert(errno == (gap ? ENOMEM : EIO));
            assert(calls == index && retired == mapped && detached == 0);
        }
    }

    calls = 0;
    assert(__wrap_mmap(NULL, 5 * GIB, PROT_READ, flags, 3, 1) == MAP_FAILED && errno == EINVAL);
    assert(__wrap_mmap(NULL, 5 * GIB, PROT_READ, flags, 3, INT64_MAX - 4095) == MAP_FAILED &&
           errno == EOVERFLOW);
    assert(!calls);
    assert(__wrap_munmap((void *)BASE, SIZE_MAX) < 0 && errno == EINVAL);
    puts("PASS large GGUF offsets, tail, adjacency, rollback and unmap");
}
