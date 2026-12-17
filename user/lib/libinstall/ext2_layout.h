/* Shared on-disk contract of Setup and Recovery. Only the classic ext2
 * layout made by build-rootfs.sh; never interpret a journal as ext2. */
#ifndef LIBINSTALL_EXT2_LAYOUT_H
#define LIBINSTALL_EXT2_LAYOUT_H

#include <stdint.h>

#define EXT2_BLOCK_SIZE 4096u
#define EXT2_DESC_SIZE 32u
#define EXT2_MAX_GROUPS 16384u
#define EXT2_DESC_PER_BLOCK (EXT2_BLOCK_SIZE / EXT2_DESC_SIZE)
#define EXT2_MAX_GDT (EXT2_MAX_GROUPS / EXT2_DESC_PER_BLOCK)
#define EXT2_FEATURE_RESIZE_INO 0x0010u
#define EXT2_FEATURE_SPARSE_SB 0x0001u
#define EXT2_FEATURE_LARGE_FILE 0x0002u
#define EXT3_JOURNAL_BLOCKS 1024u
#define EXT3_ROOT_LABEL "lorica-journal"
#define EXT3_HAS_JOURNAL 4u
#define EXT3_RECOVER 4u

static inline int ext2_supported(uint32_t compat, uint32_t incompat, uint32_t ro)
{
    /* ext_attr, resize_inode, dir_index; filetype; sparse_super, large_file */
    return !(compat & ~0x38u) && !(incompat & ~2u) &&
           !(ro & ~(EXT2_FEATURE_SPARSE_SB | EXT2_FEATURE_LARGE_FILE));
}

static inline int has_sparse_super(uint32_t g)
{
    if (g <= 1) return 1;
    for (unsigned base = 3; base <= 7; base += 2) {
        uint32_t n = g;
        while (n % base == 0) n /= base;
        if (n == 1) return 1;
    }
    return 0;
}

#endif
