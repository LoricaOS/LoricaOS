#ifndef DISK_UTILITY_LAYOUT_H
#define DISK_UTILITY_LAYOUT_H

#include <stdint.h>

/* The caller holds an exclusive, generation-bound claim on the entire
 * writable, non-system removable disk. Native sectors must be 512 bytes.
 * Transfer 1..32 sectors exactly (write=0 reads; write=1 leaves the buffer
 * unchanged). io(ctx,0,0,NULL,0) requests a cache flush. Return 0 only for
 * a complete transfer or successful flush; report even short I/O as -1. */
typedef int (*layout_io_fn)(void *ctx, uint64_t lba, uint32_t sectors, void *buf, int write);
typedef struct {
    layout_io_fn io;
    void *ctx;
    uint64_t sectors;
} layout_disk_t;

/* Whole disks: 34 MiB through 2 TiB. Supply 32 fresh random bytes for the
 * two GUIDs. Create requires zeroed MBR/GPT regions or a canonical empty
 * GPT. Slot 0 starts at LBA 2048 and spans disk->sectors - 2081 sectors.
 * Delete leaves an empty GPT. Neither delete nor quick format securely
 * erases old data. Return NULL on success, a static message on failure.
 * Writes are NOT atomic: after an I/O error the disk may need repair. */
const char *layout_create(layout_disk_t *disk, const uint8_t ids[32]);
const char *layout_delete(layout_disk_t *disk, uint64_t start, uint64_t count);
const char *layout_format(layout_disk_t *disk, uint64_t start, uint64_t count, uint32_t serial);

#endif
