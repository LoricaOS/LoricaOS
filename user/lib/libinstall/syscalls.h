/* syscalls.h — private: Aegis syscall wrappers used by libinstall.
 * Not part of the public libinstall.h API. */
#ifndef LIBINSTALL_SYSCALLS_H
#define LIBINSTALL_SYSCALLS_H

#include "libinstall.h"
#include <sys/syscall.h>
#include <unistd.h>
#include <string.h>

/* Require the matching journal-aware kernel and a physical flush before
 * Setup starts erasing a target. Recovery uses the same generation ABI. */
static inline uint64_t li_media_generation(const char *name)
{
    struct {
        char name[16],drive[16];
        uint64_t generation,blocks,start;
        uint32_t sector,flags;
    } list[INSTALL_MAX_DEVICES];
    long count=syscall(522,0,list,sizeof(list));
    for (long i=0;i<count && i<INSTALL_MAX_DEVICES;i++)
        if (!strcmp(list[i].name,name)) return list[i].generation;
    return 0;
}

static inline long li_blkdev_list(install_blkdev_t *buf, unsigned long bufsize)
{
    return syscall(510, buf, bufsize);
}

static inline long li_blkdev_io(const char *name, unsigned long long lba,
                                unsigned long long count, void *buf, int wr)
{
    return syscall(511, name, lba, count, buf, (unsigned long)wr);
}

static inline long li_gpt_rescan(const char *name)
{
    return syscall(512, name);
}

#endif /* LIBINSTALL_SYSCALLS_H */
