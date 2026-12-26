/* Removable data disks only. Never use an address, size or entry count
 * taken from disk to decide where to read or write. Instead, regenerate
 * the one supported layout and compare it byte for byte, including CRCs. */
#include "layout.h"
#include <string.h>

enum {
    SECTOR=512, START=2048, ENTRIES=128, ENTRY_SIZE=128,
    TABLE=ENTRIES*ENTRY_SIZE/SECTOR, TAIL=TABLE+1,
    RESERVED=32, BACKUP_BOOT=6, BATCH=32
};

static const char io_error[]="Disk I/O or verification failed. Check the disk offline.";

static void put16(uint8_t *p, uint16_t x) { p[0]=(uint8_t)x; p[1]=x>>8; }
static void put32(uint8_t *p, uint32_t x) { put16(p,(uint16_t)x); put16(p+2,x>>16); }
static void put64(uint8_t *p, uint64_t x) { put32(p,(uint32_t)x); put32(p+4,x>>32); }

static int flush(layout_disk_t *d)
{
    return d->io(d->ctx,0,0,NULL,0);
}

static int verify(layout_disk_t *d, uint64_t lba, uint32_t n, const uint8_t *expected)
{
    uint8_t buf[BATCH*SECTOR];
    return n>BATCH || d->io(d->ctx,lba,n,buf,0) || memcmp(buf,expected,n*SECTOR);
}

static int commit(layout_disk_t *d, uint64_t lba, uint32_t n, uint8_t *bytes)
{
    return d->io(d->ctx,lba,n,bytes,1) || flush(d) || verify(d,lba,n,bytes);
}

/* libinstall's GPT helpers are private to its installer-specific writer,
 * which targets a named device rather than the caller's exclusive claim. */
typedef struct {
    uint8_t mbr[SECTOR], primary[SECTOR], backup[SECTOR], entries[TABLE*SECTOR];
} gpt_t;

static uint32_t crc32(const uint8_t *p, size_t n)
{
    uint32_t crc=UINT32_MAX;
    while (n--) {
        crc^=*p++;
        for (int bit=0;bit<8;bit++)
            crc=(crc>>1) ^ (crc&1 ? 0xedb88320u : 0);
    }
    return ~crc;
}

static void make_guid(uint8_t *id)
{
    /* EFI_GUID stores the first three fields little endian. */
    id[7]=(id[7]&15)|0x40;
    id[8]=(id[8]&63)|0x80;
}

static int valid_guid(const uint8_t *id)
{
    return (id[7]&0xf0)==0x40 && (id[8]&0xc0)==0x80;
}

static void make_gpt(gpt_t *g, uint64_t sectors, const uint8_t *disk_id,
                     const uint8_t *part_id)
{
    static const uint8_t basic_data[16]={
        0xa2,0xa0,0xd0,0xeb,0xe5,0xb9,0x33,0x44,0x87,0xc0,0x68,0xb6,0xb7,0x26,0x99,0xc7
    };
    static const uint8_t name[]="LoricaOS Data";
    uint64_t last=sectors-1;
    memset(g,0,sizeof(*g));
    uint8_t *m=g->mbr;
    m[448]=2;
    m[450]=0xee;
    m[451]=m[452]=m[453]=0xff;
    put32(m+454,1);
    put32(m+458,(uint32_t)last);
    put16(m+510,0xaa55);

    if (part_id) {
        uint8_t *e=g->entries;
        memcpy(e,basic_data,16);
        memcpy(e+16,part_id,16);
        put64(e+32,START);
        put64(e+40,last-TAIL);
        for (size_t i=0;i<sizeof(name)-1;i++) e[56+2*i]=name[i];
    }
    uint32_t crc=crc32(g->entries,sizeof(g->entries));
    for (int backup=0;backup<=1;backup++) {
        uint8_t *h=backup ? g->backup : g->primary;
        memcpy(h,"EFI PART",8);
        put32(h+8,0x10000);
        put32(h+12,92);
        put64(h+24,backup ? last : 1);
        put64(h+32,backup ? 1 : last);
        put64(h+40,2+TABLE);
        put64(h+48,last-TAIL);
        memcpy(h+56,disk_id,16);
        put64(h+72,backup ? last-TABLE : 2);
        put32(h+80,ENTRIES);
        put32(h+84,ENTRY_SIZE);
        put32(h+88,crc);
        put32(h+16,crc32(h,92));
    }
}

static int verify_gpt(layout_disk_t *d, const gpt_t *g)
{
    return verify(d,0,1,g->mbr) || verify(d,1,1,g->primary) ||
           verify(d,2,TABLE,g->entries) || verify(d,d->sectors-TAIL,TABLE,g->entries) ||
           verify(d,d->sectors-1,1,g->backup);
}

static const char *inspect(layout_disk_t *d, gpt_t *g, int empty, uint64_t start, uint64_t count)
{
    if (!d || !d->io) return "Disk access unavailable.";
    /* All supported disks fit the protective MBR and FAT32 sector fields
     * and leave at least 65525 clusters after GPT and FAT overhead. */
    if (d->sectors<34*2048 || d->sectors>(UINT64_C(1)<<32))
        return "Use a disk between 34 MiB and 2 TiB.";
    if (!empty && (start!=START || count!=d->sectors-START-TAIL))
        return "Partition does not match. Refresh the disk list.";

    /* Like Setup, exclude installation media. ISO9660's system area can
     * be entirely zero even on a bootable image. */
    uint8_t descriptor[SECTOR];
    if (d->io(d->ctx,32768/SECTOR,1,descriptor,0)) return io_error;
    if (!memcmp(descriptor+1,"CD001",5)) return "Cannot change installation media.";

    /* Only the two unique IDs vary. Even an otherwise valid GPT with an
     * extra entry, changed name, read-only bit or hybrid MBR must fail. */
    uint8_t prefix[2*SECTOR];
    if (d->io(d->ctx,1,2,prefix,0)) return io_error;
    const uint8_t *disk_id=prefix+56, *part_id=empty ? NULL : prefix+SECTOR+16;
    if (empty && !memcmp(prefix,(uint8_t[SECTOR]){0},SECTOR))
        memset(g,0,sizeof(*g));
    else {
        if (!valid_guid(disk_id) ||
            (part_id && (!valid_guid(part_id) || !memcmp(disk_id,part_id,16))))
            return "Invalid or unsupported partition table.";
        make_gpt(g,d->sectors,disk_id,part_id);
    }
    if (memcmp(prefix,g->primary,SECTOR) || memcmp(prefix+SECTOR,g->entries,SECTOR) ||
        verify_gpt(d,g))
        return empty ? "Cannot verify a blank disk or empty GPT." :
                       "Cannot verify a single LoricaOS data partition.";
    if (flush(d)) return "Cannot flush this disk. Changes refused.";
    return NULL;
}

static const char *write_gpt(layout_disk_t *d, gpt_t *g, int create)
{
    /* Finish the backup before changing the primary. Each array must be
     * durable and verified before its header is published. */
    if (commit(d,d->sectors-TAIL,TABLE,g->entries) ||
        commit(d,d->sectors-1,1,g->backup) ||
        (create && commit(d,0,1,g->mbr)) ||
        commit(d,2,TABLE,g->entries) || commit(d,1,1,g->primary) ||
        verify_gpt(d,g)) return io_error;
    return NULL;
}

const char *layout_create(layout_disk_t *disk, const uint8_t ids[32])
{
    uint8_t guid[32];
    static const uint8_t nil[16]={0};
    if (!ids || !memcmp(ids,nil,16) || !memcmp(ids+16,nil,16))
        return "Missing disk identifiers.";
    memcpy(guid,ids,sizeof(guid));
    make_guid(guid);
    make_guid(guid+16);
    if (!memcmp(guid,guid+16,16)) return "Duplicate disk identifiers.";
    gpt_t g;
    const char *error=inspect(disk,&g,1,0,0);
    if (error) return error;
    make_gpt(&g,disk->sectors,guid,guid+16);
    return write_gpt(disk,&g,1);
}

const char *layout_delete(layout_disk_t *disk, uint64_t start, uint64_t count)
{
    gpt_t g;
    const char *error=inspect(disk,&g,0,start,count);
    if (error) return error;
    uint8_t disk_id[16];
    memcpy(disk_id,g.primary+56,16);
    make_gpt(&g,disk->sectors,disk_id,NULL);
    return write_gpt(disk,&g,0);
}

/* FAT32 quick format. Both FATs start with media/reserved entries and
 * one allocated cluster (the empty root). Stream and verify every sector,
 * not just the nonzero prefixes. */
static int allocation_pass(layout_disk_t *d, uint32_t fat, uint32_t spc, int write)
{
    uint8_t bytes[BATCH*SECTOR]={0};
    uint64_t lba=START+RESERVED;
    for (int region=0;region<3;region++) {
        uint32_t left=region<2 ? fat : spc;
        if (region<2) {
            put32(bytes,0x0ffffff8);
            put32(bytes+4,0x0fffffff);
            put32(bytes+8,0x0fffffff);
        }
        while (left) {
            uint32_t n=left>BATCH ? BATCH : left;
            if (write ? d->io(d->ctx,lba,n,bytes,1) : verify(d,lba,n,bytes)) return -1;
            memset(bytes,0,12);
            left-=n;
            lba+=n;
        }
    }
    return 0;
}

static void make_boot(uint8_t *b, uint32_t total, uint32_t serial, uint32_t spc,
                      uint32_t fat, uint32_t clusters)
{
    b[0]=0xeb; b[1]=0x58; b[2]=0x90;
    memcpy(b+3,"MSWIN4.1",8);
    put16(b+11,SECTOR);
    b[13]=(uint8_t)spc;
    put16(b+14,RESERVED);
    b[16]=2;
    b[21]=0xf8;
    put16(b+24,63);
    put16(b+26,255);
    put32(b+28,START);
    put32(b+32,total);
    put32(b+36,fat);
    put32(b+44,2);             /* root cluster */
    put16(b+48,1);             /* FSInfo sector */
    put16(b+50,BACKUP_BOOT);
    b[64]=0x80;
    b[66]=0x29;
    put32(b+67,serial);
    memcpy(b+71,"NO NAME    ",11);
    memcpy(b+82,"FAT32   ",8);
    put16(b+510,0xaa55);

    uint8_t *info=b+SECTOR;
    put32(info,0x41615252);
    put32(info+484,0x61417272);
    put32(info+488,clusters-1);
    put32(info+492,3);
    put32(info+508,0xaa550000);
    put16(b+2*SECTOR+510,0xaa55);
}

const char *layout_format(layout_disk_t *disk, uint64_t start, uint64_t count, uint32_t serial)
{
    gpt_t g;
    const char *error=inspect(disk,&g,0,start,count);
    if (error) return error;

    /* Power-of-two clusters up to 32 KiB. Each FAT sector holds 128
     * entries. Solve 128*fat >= (count - reserved - 2*fat)/spc + 2
     * rounding up, including the two reserved entries. */
    uint32_t spc=1;
    while (spc<64 && count/spc>=524288) spc*=2;
    uint32_t divisor=128*spc+2;
    uint32_t fat=(uint32_t)((count-RESERVED+2*spc+divisor-1)/divisor);
    uint32_t clusters=(uint32_t)((count-RESERVED-2*fat)/spc);
    if (clusters<65525 || clusters>0x0fffffee || clusters+2>128*fat)
        return "Partition size unsuitable for FAT32.";

    /* Invalidate old boot records before changing allocation metadata.
     * Publish the new primary only after the backup and data are verified. */
    uint8_t reserved[RESERVED*SECTOR]={0};
    if (commit(disk,start,RESERVED,reserved) ||
        allocation_pass(disk,fat,spc,1) || flush(disk) ||
        allocation_pass(disk,fat,spc,0)) return io_error;
    make_boot(reserved,(uint32_t)count,serial,spc,fat,clusters);
    memcpy(reserved+BACKUP_BOOT*SECTOR,reserved,3*SECTOR);
    if (commit(disk,start+1,RESERVED-1,reserved+SECTOR) ||
        commit(disk,start,1,reserved) || verify_gpt(disk,&g)) return io_error;
    return NULL;
}
