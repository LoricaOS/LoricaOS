#ifndef LIBINSTALL_EXT2_GROW_H
#define LIBINSTALL_EXT2_GROW_H

#include <stdint.h>

/* A zero-sector write is a barrier, not a transfer. */
typedef int (*ext2_grow_io_fn)(void *ctx, uint64_t sector, uint64_t count,
                               void *buf, int write);
typedef void (*ext2_grow_progress_fn)(void *ctx, int percent);

/* Grow the single-group 4 KiB ext2 image copied by the installer to fit the
 * target partition (up to 2 TiB). Only use space reserved by the factory
 * image. Publish new geometry last; interrupted installs must be restarted.
 * Returns 0 on success, -1 with a static diagnostic in *error_out on failure. */
int ext2_grow(ext2_grow_io_fn io, void *ctx, uint64_t target_sectors,
              uint64_t *grown_sectors, const char **error_out,
              ext2_grow_progress_fn progress);

/* Fresh factory copy only. Reserve the journal immediately after the
 * original image, never search arbitrary existing volumes for space. */
int ext3_install_journal(ext2_grow_io_fn io, void *ctx, uint64_t factory_sectors,
                         uint64_t grown_sectors, const char **error_out);

#endif
