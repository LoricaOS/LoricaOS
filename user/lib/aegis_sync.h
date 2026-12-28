#ifndef LORICA_AEGIS_SYNC_H
#define LORICA_AEGIS_SYNC_H

#include <sys/syscall.h>
#include <unistd.h>

/* libc sync() returns void. Aegis reports writeback and device flush
 * failures to callers that need to decide whether a change is durable. */
static inline long aegis_sync(void)
{
    return syscall(SYS_sync);
}

#endif
