/* Offline ext2 growth for the freshly copied LoricaOS root filesystem.
 *
 * The live image is intentionally one partial 4 KiB block group so it stays
 * small in RAM and on the ISO. The installed partition is much larger. This
 * grows that copy by constructing ordinary ext2 block groups, including sparse
 * backup superblocks and the resize inode's reserved-GDT references. It is not
 * a general resize2fs replacement: unsupported geometry fails closed. */
#include "ext2_grow.h"
#include "ext2_layout.h"
#include <stdint.h>
#include <stddef.h>
#include <string.h>

#define SECTOR_SIZE             512u
#define SECTORS_PER_BLOCK       (EXT2_BLOCK_SIZE / SECTOR_SIZE)
#define EXT2_MAGIC              0xEF53u
#define EXT2_VALID_FS           0x0001u
#define ZERO_CHUNK              65536u

static unsigned char s_zero[ZERO_CHUNK];
static unsigned char s_check[ZERO_CHUNK];

static uint16_t rd16(const unsigned char *p, size_t off)
{
    return (uint16_t)(p[off] | ((uint16_t)p[off + 1] << 8));
}

static uint32_t rd32(const unsigned char *p, size_t off)
{
    return (uint32_t)p[off] | ((uint32_t)p[off + 1] << 8) |
           ((uint32_t)p[off + 2] << 16) | ((uint32_t)p[off + 3] << 24);
}

static void wr16(unsigned char *p, size_t off, uint16_t v)
{
    p[off] = (unsigned char)v;
    p[off + 1] = (unsigned char)(v >> 8);
}

static void wr32(unsigned char *p, size_t off, uint32_t v)
{
    p[off] = (unsigned char)v;
    p[off + 1] = (unsigned char)(v >> 8);
    p[off + 2] = (unsigned char)(v >> 16);
    p[off + 3] = (unsigned char)(v >> 24);
}

static void jbd32(unsigned char *p, size_t off, uint32_t v)
{
    wr32(p,off,__builtin_bswap32(v));
}

static int rw(ext2_grow_io_fn io, void *ctx, uint64_t sector,
              uint64_t count, void *buf, int write)
{
    return io(ctx, sector, count, buf, write) < 0 ? -1 : 0;
}

static int write_checked(ext2_grow_io_fn io, void *ctx, uint64_t sector,
                         uint64_t count, const void *buf)
{
    size_t bytes = (size_t)(count * SECTOR_SIZE);
    if (bytes > sizeof(s_check) ||
        rw(io, ctx, sector, count, (void *)buf, 1) < 0 ||
        rw(io, ctx, sector, count, s_check, 0) < 0 ||
        memcmp(buf, s_check, bytes) != 0)
        return -1;
    return 0;
}

static int write_block(ext2_grow_io_fn io, void *ctx, uint32_t block,
                       const void *buf)
{
    return write_checked(io, ctx, (uint64_t)block * SECTORS_PER_BLOCK,
                         SECTORS_PER_BLOCK, buf);
}

static int read_block(ext2_grow_io_fn io, void *ctx, uint32_t block, void *buf)
{
    return rw(io, ctx, (uint64_t)block * SECTORS_PER_BLOCK,
              SECTORS_PER_BLOCK, buf, 0);
}

static int zero_blocks(ext2_grow_io_fn io, void *ctx,
                       uint32_t first, uint32_t count)
{
    uint32_t done = 0;
    while (done < count) {
        uint32_t blocks = count - done;
        if (blocks > ZERO_CHUNK / EXT2_BLOCK_SIZE)
            blocks = ZERO_CHUNK / EXT2_BLOCK_SIZE;
        if (write_checked(io, ctx,
                          (uint64_t)(first + done) * SECTORS_PER_BLOCK,
                          (uint64_t)blocks * SECTORS_PER_BLOCK, s_zero) < 0)
            return -1;
        done += blocks;
    }
    return 0;
}

static void bitmap_clear_range(unsigned char *map, uint32_t first, uint32_t end)
{
    uint32_t i;
    for (i = first; i < end; i++)
        map[i >> 3] &= (unsigned char)~(1u << (i & 7));
}

static void bgd_set(unsigned char *gdt, uint32_t group,
                    uint32_t block_bitmap, uint32_t inode_bitmap,
                    uint32_t inode_table, uint16_t free_blocks,
                    uint16_t free_inodes)
{
    size_t o = (size_t)group * EXT2_DESC_SIZE;
    memset(gdt + o, 0, EXT2_DESC_SIZE);
    wr32(gdt, o + 0, block_bitmap);
    wr32(gdt, o + 4, inode_bitmap);
    wr32(gdt, o + 8, inode_table);
    wr16(gdt, o + 12, free_blocks);
    wr16(gdt, o + 14, free_inodes);
}

static int fail(const char **out, const char *msg)
{
    if (out)
        *out = msg;
    return -1;
}

int ext2_grow(ext2_grow_io_fn io, void *ctx, uint64_t target_sectors,
              uint64_t *grown_sectors, const char **error_out,
              ext2_grow_progress_fn progress)
{
    /* Reuse this bounded scratch buffer like s_zero and s_check. Don't put
     * the 512 KiB maximum table on the installer's stack. */
    static unsigned char gdt[EXT2_MAX_GDT * EXT2_BLOCK_SIZE];
    unsigned char sb[1024], block[EXT2_BLOCK_SIZE], resize[EXT2_BLOCK_SIZE];
    unsigned char bitmap[EXT2_BLOCK_SIZE];
    uint32_t old_blocks, blocks_per_group, inodes_per_group, inode_size;
    uint32_t groups, target_blocks, inode_table_blocks;
    uint32_t reserved_gdt, compat, ro_compat, g, backup_count = 0;
    uint64_t free_blocks;

    if (error_out) *error_out = NULL;
    if (grown_sectors) *grown_sectors = 0;
    if (!io || target_sectors < SECTORS_PER_BLOCK ||
        rw(io, ctx, 2, 2, sb, 0) < 0)
        return fail(error_out, "cannot read ext2 superblock");

    if (rd16(sb, 56) != EXT2_MAGIC || rd32(sb, 24) != 2 ||
        rd32(sb, 20) != 0)
        return fail(error_out, "root filesystem is not supported 4 KiB ext2");

    old_blocks = rd32(sb, 4);
    blocks_per_group = rd32(sb, 32);
    inodes_per_group = rd32(sb, 40);
    inode_size = rd16(sb, 88);
    reserved_gdt = rd16(sb, 206);
    compat = rd32(sb, 92);
    ro_compat = rd32(sb, 100);
    if (!old_blocks || old_blocks > blocks_per_group ||
        old_blocks > target_sectors / SECTORS_PER_BLOCK ||
        blocks_per_group > EXT2_BLOCK_SIZE * 8u ||
        inodes_per_group < 11 || inodes_per_group > EXT2_BLOCK_SIZE * 8u ||
        rd32(sb, 0) != inodes_per_group || rd32(sb, 76) != 1 ||
        rd16(sb, 58) != EXT2_VALID_FS || rd32(sb, 12) > old_blocks ||
        rd32(sb, 16) > inodes_per_group ||
        inode_size < 128 || inode_size > EXT2_BLOCK_SIZE ||
        (inode_size & (inode_size - 1)) != 0 || reserved_gdt >= EXT2_MAX_GDT ||
        !ext2_supported(compat, rd32(sb, 96), ro_compat) ||
        !(compat & EXT2_FEATURE_RESIZE_INO) ||
        !(ro_compat & EXT2_FEATURE_SPARSE_SB))
        return fail(error_out, "root filesystem has unsupported resize geometry");

    {
        uint64_t partition_blocks = target_sectors / SECTORS_PER_BLOCK;
        uint64_t max_blocks = (uint64_t)EXT2_MAX_GROUPS * blocks_per_group;
        if (partition_blocks > max_blocks)
            partition_blocks = max_blocks;
        if (partition_blocks > UINT32_MAX)
            partition_blocks = UINT32_MAX;
        target_blocks = (uint32_t)partition_blocks;
    }
    if (target_blocks <= old_blocks) {
        if (grown_sectors) *grown_sectors = (uint64_t)old_blocks * SECTORS_PER_BLOCK;
        return 0;
    }

    groups = (target_blocks + blocks_per_group - 1) / blocks_per_group;
    inode_table_blocks = (inodes_per_group * inode_size + EXT2_BLOCK_SIZE - 1) /
                         EXT2_BLOCK_SIZE;

    /* A tiny final group cannot hold its own metadata; omit it rather than
     * creating a filesystem resize2fs/e2fsck would reject. */
    if (groups > 1) {
        uint32_t last_valid = target_blocks - (groups - 1) * blocks_per_group;
        uint32_t last_prefix = 2 + inode_table_blocks +
            (has_sparse_super(groups - 1) ? 2 + reserved_gdt : 0);
        if (last_valid <= last_prefix) {
            groups--;
            target_blocks = groups * blocks_per_group;
        }
    }

    uint32_t tables = (groups + EXT2_DESC_PER_BLOCK - 1) / EXT2_DESC_PER_BLOCK;
    if (tables > 1 + reserved_gdt)
        return fail(error_out, "image lacks reserved descriptor space; rebuild the live ISO");
    uint32_t remaining = 1 + reserved_gdt - tables;
    memset(gdt, 0, tables * EXT2_BLOCK_SIZE);
    if (read_block(io, ctx, 1, gdt) < 0)
        return fail(error_out, "cannot read ext2 group descriptors");

    /* Only consume blocks actually reserved by mke2fs. Validate group zero
     * and the resize inode's double-indirect map before changing any bytes. */
    uint32_t bb0 = rd32(gdt, 0), ib0 = rd32(gdt, 4), it0 = rd32(gdt, 8);
    if (bb0 != 2 + reserved_gdt || ib0 != bb0 + 1 || it0 != ib0 + 1 ||
        it0 >= old_blocks || inode_table_blocks > old_blocks - it0 ||
        rd16(gdt, 12) != rd32(sb, 12) || rd16(gdt, 14) != rd32(sb, 16))
        return fail(error_out, "unexpected factory filesystem layout");
    uint32_t inode_block = it0 + 6 * inode_size / EXT2_BLOCK_SIZE;
    uint32_t inode_off = (6 * inode_size) % EXT2_BLOCK_SIZE;
    if (read_block(io, ctx, inode_block, block) < 0)
        return fail(error_out, "cannot read ext2 resize inode");
    uint32_t dind = rd32(block, inode_off + 40 + 13 * 4);
    if (dind < it0 + inode_table_blocks || dind >= old_blocks ||
        read_block(io, ctx, dind, resize) < 0)
        return fail(error_out, "invalid ext2 resize inode");
    for (uint32_t i = 0; i < EXT2_BLOCK_SIZE / 4; i++) {
        uint32_t expected = i && i <= reserved_gdt ? 1 + i : 0;
        if (rd32(resize, 4*i) != expected)
            return fail(error_out, "unexpected ext2 reserved descriptor map");
    }

    /* Expand group 0 to its full bitmap span. Bits beyond the old filesystem
     * were allocated padding; they become ordinary free blocks. */
    {
        uint32_t bb = rd32(gdt, 0);
        uint32_t group0_end = groups == 1 ? target_blocks : blocks_per_group;
        uint32_t added = group0_end - old_blocks;
        if (read_block(io, ctx, bb, bitmap) < 0)
            return fail(error_out, "cannot read ext2 block bitmap");
        for (uint32_t i = 0; i < it0 + inode_table_blocks; i++)
            if (!(bitmap[i >> 3] & (1u << (i & 7))))
                return fail(error_out, "factory metadata is not reserved");
        if (!(bitmap[dind >> 3] & (1u << (dind & 7))))
            return fail(error_out, "resize map is not reserved");
        wr16(sb, 58, 0);
        if (write_checked(io, ctx, 2, 2, sb) < 0 || rw(io, ctx, 0, 0, NULL, 1) < 0)
            return fail(error_out, "cannot mark ext2 growth in progress");
        bitmap_clear_range(bitmap, old_blocks, group0_end);
        if (write_block(io, ctx, bb, bitmap) < 0)
            return fail(error_out, "cannot expand ext2 group zero bitmap");
        wr16(gdt, 12, (uint16_t)(rd16(gdt, 12) + added));
        free_blocks = (uint64_t)rd32(sb, 12) + added;
    }

    /* Describe and initialize every new group. All metadata is written and
     * read back before the primary superblock advertises the larger size. */
    int last_percent = 0;
    for (g = 1; g < groups; g++) {
        uint32_t start = g * blocks_per_group;
        uint32_t valid = target_blocks - start;
        uint32_t prefix, bb, ib, it, free;
        int backup = has_sparse_super(g);
        if (valid > blocks_per_group) valid = blocks_per_group;
        prefix = backup ? 1 + tables + remaining : 0;
        bb = start + prefix;
        ib = bb + 1;
        it = ib + 1;
        prefix += 2 + inode_table_blocks;
        if (valid <= prefix)
            return fail(error_out, "target ext2 group is too small for metadata");
        free = valid - prefix;
        bgd_set(gdt, g, bb, ib, it, (uint16_t)free,
                (uint16_t)inodes_per_group);
        free_blocks += free;

        memset(bitmap, 0xff, sizeof(bitmap));
        bitmap_clear_range(bitmap, prefix, valid);
        if (write_block(io, ctx, bb, bitmap) < 0)
            return fail(error_out, "cannot write ext2 block bitmap");

        memset(bitmap, 0xff, sizeof(bitmap));
        bitmap_clear_range(bitmap, 0, inodes_per_group);
        if (write_block(io, ctx, ib, bitmap) < 0)
            return fail(error_out, "cannot write ext2 inode bitmap");
        if (zero_blocks(io, ctx, it, inode_table_blocks) < 0)
            return fail(error_out, "cannot initialize ext2 inode table");
        if (backup) backup_count++;
        /* Initializing inode tables can be the longest step on a large
         * encrypted disk. Reserve the last 5% for metadata publication. */
        int percent = (int)(95u * g / (groups - 1));
        if (progress && percent > last_percent) progress(ctx, percent);
        last_percent = percent;
    }

    wr32(sb, 0, groups * inodes_per_group);
    wr32(sb, 4, target_blocks);
    wr32(sb, 8, target_blocks / 20u); /* preserve mke2fs's 5% reserve policy */
    wr32(sb, 12, (uint32_t)free_blocks);
    wr32(sb, 16, rd32(sb, 16) + (groups - 1) * inodes_per_group);
    wr16(sb, 206, (uint16_t)remaining);
    wr16(sb, 58, (uint16_t)(rd16(sb, 58) | EXT2_VALID_FS));

    /* Link every sparse-super reserved GDT block into resize inode 7, exactly
     * as resize2fs does. The inode's double-indirect block points at each
     * primary reserved GDT block; those blocks point at their backup copies. */
    for (uint32_t i = 1; i < tables; i++)
        wr32(resize, i * 4, 0);
    for (uint32_t i = tables; i <= reserved_gdt; i++) {
        uint32_t primary = 1 + i, idx = 0;
        memset(bitmap, 0, sizeof(bitmap));
        for (g = 1; g < groups; g++)
            if (has_sparse_super(g))
                wr32(bitmap, idx++ * 4, g * blocks_per_group + primary);
        if (write_block(io, ctx, primary, bitmap) < 0)
            return fail(error_out, "cannot update ext2 resize inode map");
    }
    wr32(block, inode_off + 28,
         (1 + (1 + backup_count) * remaining) * SECTORS_PER_BLOCK);
    if (write_block(io, ctx, dind, resize) < 0 ||
        write_block(io, ctx, inode_block, block) < 0)
        return fail(error_out, "cannot update ext2 resize inode");

    /* Sparse backup copies. Reserved GDT blocks are owned by resize inode 7
     * and deliberately zero until a future descriptor-table expansion. */
    for (g = 1; g < groups; g++) {
        uint32_t start, r;
        if (!has_sparse_super(g)) continue;
        start = g * blocks_per_group;
        memset(block, 0, sizeof(block));
        memcpy(block, sb, sizeof(sb));
        wr16(block, 90, (uint16_t)g);
        if (write_block(io, ctx, start, block) < 0)
            return fail(error_out, "cannot write ext2 backup metadata");
        for (r = 0; r < tables; r++)
            if (write_block(io, ctx, start + 1 + r, gdt + r * EXT2_BLOCK_SIZE) < 0)
                return fail(error_out, "cannot write ext2 backup descriptors");
        if (zero_blocks(io, ctx, start + 1 + tables, remaining) < 0)
            return fail(error_out, "cannot write ext2 reserved GDT backup");
    }

    for (uint32_t i = 0; i < tables; i++)
        if (write_block(io, ctx, 1 + i, gdt + i * EXT2_BLOCK_SIZE) < 0)
            return fail(error_out, "cannot commit ext2 group descriptors");
    /* Publish the new geometry and clean state last. No rollback: an
     * interrupted installation must be restarted from the live ISO. */
    if (rw(io, ctx, 0, 0, NULL, 1) < 0 || write_checked(io, ctx, 2, 2, sb) < 0 ||
        rw(io, ctx, 0, 0, NULL, 1) < 0)
        return fail(error_out, "cannot commit expanded ext2 superblock");

    if (grown_sectors)
        *grown_sectors = (uint64_t)target_blocks * SECTORS_PER_BLOCK;
    return 0;
}

/* Native 4 MiB internal JBD journal: twelve direct blocks, one indirect
 * map, then 1012 payload blocks. The map itself is not part of the log.
 * The installer has just cleared the new tail; verify every reservation
 * and publish has_journal only after the entire layout is durable. */
int ext3_install_journal(ext2_grow_io_fn io, void *ctx, uint64_t factory_sectors,
                         uint64_t grown_sectors, const char **error_out)
{
    /* Only group zero changes. Other descriptor blocks are preserved. */
    unsigned char gdt[EXT2_BLOCK_SIZE];
    unsigned char sb[1024], map[EXT2_BLOCK_SIZE], block[EXT2_BLOCK_SIZE];
    uint32_t count=EXT3_JOURNAL_BLOCKS+1;
    if (!io || factory_sectors%8 || factory_sectors>32768u*8 ||
        rw(io,ctx,2,2,sb,0)<0) return fail(error_out,"Cannot inspect journal space.");
    uint32_t start=factory_sectors/8, blocks=rd32(sb,4), stride=rd16(sb,88);
    if (rd16(sb,56)!=EXT2_MAGIC || rd16(sb,58)!=EXT2_VALID_FS ||
        rd32(sb,24)!=2 || rd32(sb,32)!=32768 || rd32(sb,84)!=11 ||
        rd32(sb,20) || !ext2_supported(rd32(sb,92),rd32(sb,96),rd32(sb,100)) ||
        !(rd32(sb,96)&2) || !(rd32(sb,100)&EXT2_FEATURE_SPARSE_SB) ||
        !start || start+count>32768 || start+count>blocks ||
        (uint64_t)blocks*8!=grown_sectors || rd32(sb,12)<count ||
        stride<128 || stride>4096 || (stride&(stride-1)) || rd32(sb,224) || rd32(sb,232))
        return fail(error_out,"Unsupported journal installation layout.");
    uint32_t groups=1+(blocks-1)/32768, tables=(groups+EXT2_DESC_PER_BLOCK-1)/EXT2_DESC_PER_BLOCK;
    if (groups>EXT2_MAX_GROUPS) return fail(error_out,"Journal target too large.");
    if (read_block(io,ctx,1,gdt)<0) return fail(error_out,"Cannot read group table.");
    uint32_t bb=rd32(gdt,0), ib=rd32(gdt,4), it=rd32(gdt,8);
    if (bb!=1+tables+rd16(sb,206) || ib!=bb+1 || it!=ib+1 ||
        it+7*stride/4096>=start || rd16(gdt,12)<count ||
        read_block(io,ctx,ib,block)<0 || !(block[0]&128) || read_block(io,ctx,bb,map)<0)
        return fail(error_out,"Invalid journal reservation.");
    for (uint32_t i=start;i<start+count;i++) {
        if (map[i/8]&(1u<<(i%8))) return fail(error_out,"Journal space is not free.");
        map[i/8]|=1u<<(i%8);
    }
    unsigned ino_block=it+7*stride/4096, off=7*stride%4096;
    if (read_block(io,ctx,ino_block,block)<0 || rd16(block,off) || rd32(block,off+28))
        return fail(error_out,"Journal inode is not empty.");
    wr16(sb,58,0);
    if (write_checked(io,ctx,2,2,sb)<0 || rw(io,ctx,0,0,NULL,1)<0 ||
        zero_blocks(io,ctx,start,count)<0) return fail(error_out,"Cannot initialize journal.");
    unsigned char *inode=block+off;
    memset(inode,0,stride);
    wr16(inode,0,0100600);
    wr32(inode,4,EXT3_JOURNAL_BLOCKS*4096);
    for (unsigned i=8;i<=16;i+=4) wr32(inode,i,rd32(sb,48));
    wr16(inode,26,1);
    wr32(inode,28,count*8);
    for (unsigned i=0;i<=12;i++) wr32(inode,40+4*i,start+i);
    if (stride>=160) wr16(inode,128,32);
    memcpy(sb+268,inode+40,60);
    wr32(sb,328,0);
    wr32(sb,332,EXT3_JOURNAL_BLOCKS*4096);
    sb[253]=1;
    if (write_block(io,ctx,ino_block,block)<0 || write_block(io,ctx,bb,map)<0)
        return fail(error_out,"Cannot reserve journal.");
    memset(block,0,sizeof(block));
    for (unsigned i=12;i<EXT3_JOURNAL_BLOCKS;i++) wr32(block,4*(i-12),start+i+1);
    if (write_block(io,ctx,start+12,block)<0) return fail(error_out,"Cannot write journal map.");
    memset(block,0,sizeof(block));
    /* JBD v2 superblock, big endian; classic CRC32 commit checksums. */
    jbd32(block,0,0xc03b3998);
    jbd32(block,4,4);  /* superblock v2 */
    jbd32(block,12,EXT2_BLOCK_SIZE);
    jbd32(block,16,EXT3_JOURNAL_BLOCKS);
    jbd32(block,20,1); /* first log block */
    jbd32(block,24,1); /* initial sequence */
    jbd32(block,36,1); /* compatible journal_checksum */
    jbd32(block,64,1); /* internal journal, one filesystem */
    memcpy(block+48,sb+104,16);
    if (write_block(io,ctx,start,block)<0) return fail(error_out,"Cannot write journal header.");
    wr16(gdt,12,rd16(gdt,12)-count);
    wr32(sb,12,rd32(sb,12)-count);
    wr32(sb,92,rd32(sb,92)|EXT3_HAS_JOURNAL);
    wr32(sb,224,8);
    memset(sb+120,0,16);
    memcpy(sb+120,EXT3_ROOT_LABEL,sizeof(EXT3_ROOT_LABEL));
    wr16(sb,58,EXT2_VALID_FS);
    for (unsigned g=1;g<groups;g++) {
        if (!has_sparse_super(g)) continue;
        uint32_t base=g*32768;
        memset(block,0,sizeof(block));
        memcpy(block,sb,sizeof(sb));
        wr16(block,90,g);
        if (write_block(io,ctx,base,block)<0 || write_block(io,ctx,base+1,gdt)<0)
            return fail(error_out,"Cannot update journal backups.");
    }
    if (write_block(io,ctx,1,gdt)<0 || rw(io,ctx,0,0,NULL,1)<0 ||
        write_checked(io,ctx,2,2,sb)<0 || rw(io,ctx,0,0,NULL,1)<0)
        return fail(error_out,"Cannot publish journaled root.");
    return 0;
}
