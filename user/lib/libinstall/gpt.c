/* gpt.c — GPT partition table writing + CRC32 (libinstall) */
#include "install_internal.h"
#include "syscalls.h"
#include <string.h>
#include <sys/random.h>

/* ── CRC32 (file-local) ─────────────────────────────────────────────── */

static unsigned int crc32_table[256];
static int crc32_ready = 0;

static void crc32_init(void)
{
    unsigned int i, j, c;
    for (i = 0; i < 256; i++) {
        c = i;
        for (j = 0; j < 8; j++)
            c = (c >> 1) ^ (c & 1 ? 0xEDB88320U : 0U);
        crc32_table[i] = c;
    }
    crc32_ready = 1;
}

static unsigned int crc32_calc(const void *data, unsigned int len)
{
    if (!crc32_ready) crc32_init();
    const unsigned char *p = data;
    unsigned int crc = 0xFFFFFFFF;
    unsigned int i;
    for (i = 0; i < len; i++)
        crc = (crc >> 8) ^ crc32_table[(crc ^ p[i]) & 0xFF];
    return crc ^ 0xFFFFFFFF;
}

/* ── Protective MBR ─────────────────────────────────────────────────── */

static void write_protective_mbr(unsigned char *mbr,
                                  unsigned long long disk_sectors)
{
    memset(mbr, 0, 512);
    mbr[446] = 0x00;
    mbr[447] = 0x00; mbr[448] = 0x02; mbr[449] = 0x00;
    mbr[450] = 0xEE;
    mbr[451] = 0xFF; mbr[452] = 0xFF; mbr[453] = 0xFF;
    mbr[454] = 0x01; mbr[455] = 0; mbr[456] = 0; mbr[457] = 0;
    unsigned int sz = (disk_sectors - 1 > 0xFFFFFFFFULL)
                      ? 0xFFFFFFFFu : (unsigned int)(disk_sectors - 1);
    memcpy(&mbr[458], &sz, 4);
    mbr[510] = 0x55;
    mbr[511] = 0xAA;
}

/* GUID: C12A7328-F81F-11D2-BA4B-00A0C93EC93B (EFI System Partition) */
static const unsigned char ESP_GUID[16] = {
    0x28,0x73,0x2A,0xC1, 0x1F,0xF8, 0xD2,0x11,
    0xBA,0x4B, 0x00,0xA0,0xC9,0x3E,0xC9,0x3B
};
/* GUID: A3618F24-0C76-4B3D-0001-000000000000 (Aegis root) */
static const unsigned char AEGIS_ROOT_GUID[16] = {
    0x24,0x8F,0x61,0xA3, 0x76,0x0C, 0x3D,0x4B,
    0x00,0x01, 0x00,0x00,0x00,0x00,0x00,0x00
};

/* ESP layout in bytes (ESP_ALIGN_BYTES / ESP_SIZE_BYTES in libinstall.h,
 * shared with copy.c) — converted to native LBAs at runtime */

/* Number of logical 512-byte sectors the rescan must report for p1.
 * Validate before subtracting: even a 1-sector device must fail closed. */
uint64_t install_root_sectors(uint64_t blocks, uint32_t bs)
{
    if (bs != 512 && bs != 4096) return 0;
    uint64_t overhead = (ESP_ALIGN_BYTES + ESP_SIZE_BYTES + GPT_ENTRIES_BYTES) / bs + 1;
    if (blocks <= overhead + 1 || blocks > UINT64_MAX / bs) return 0;
    return (blocks - overhead) * (bs / SECTOR);
}

static void make_guid(unsigned char *id)
{
    /* EFI_GUID stores the first three fields little endian. */
    id[7] = (id[7] & 15) | 0x40;
    id[8] = (id[8] & 63) | 0x80;
}

/* ── Write one full block, zero-padding data shorter than block_size ── */

static int write_block(const char *devname, unsigned long long lba,
                       const unsigned char *data, unsigned int data_len,
                       unsigned int block_size)
{
    static unsigned char s_blkbuf[4096], check[4096];
    memset(s_blkbuf, 0, block_size);
    if (data_len > block_size) data_len = block_size;
    memcpy(s_blkbuf, data, data_len);
    return li_blkdev_io(devname, lba, 1, s_blkbuf, 1) ||
           li_blkdev_io(devname, lba, 1, check, 0) ||
           memcmp(check, s_blkbuf, block_size) ? -1 : 0;
}

/* Publish the code only once every payload has passed readback. Preserve
 * the protective partition entry and signature generated for THIS disk. */
int install_bios_mbr(const char *name, uint64_t blocks, const unsigned char *bios)
{
    unsigned char sector[SECTOR];
    write_protective_mbr(sector, blocks);
    memcpy(sector, bios, MBR_CODE_BYTES);
    return write_block(name, 0, sector, SECTOR, SECTOR);
}

int install_write_gpt(const char *devname, uint64_t disk_blocks,
                      uint32_t block_size, int bios, install_progress_t *p)
{
    static unsigned char sector[512];
    static unsigned char entries[GPT_ENTRIES_BYTES];
    unsigned char ids[4][16];
    if (!install_root_sectors(disk_blocks, block_size) || (bios && block_size != SECTOR))
        return install_error(p, "Invalid disk size or sector format.");
    if (getrandom(ids, sizeof(ids), 0) != sizeof(ids))
        return install_error(p, "Could not generate disk identifiers.");
    for (int i = 0; i < 4; ++i) make_guid(ids[i]);

    /* All LBA values in native block_size units */
    unsigned long long esp_start    = ESP_ALIGN_BYTES / block_size;
    unsigned long long esp_lbas     = ESP_SIZE_BYTES  / block_size;
    unsigned long long esp_end      = esp_start + esp_lbas - 1ULL;
    unsigned long long root_start   = esp_end + 1ULL;
    unsigned long long entry_bytes  = sizeof(entries);
    unsigned long long entry_lbas   = (entry_bytes + block_size - 1) / block_size;
    unsigned long long last_lba     = disk_blocks - 1;
    unsigned long long first_usable = 2ULL + entry_lbas;
    unsigned long long last_usable  = last_lba - entry_lbas - 1ULL;
    unsigned long long root_end     = last_usable;

    install_step(p, "Writing and checking partition tables");

    /* ── Protective MBR (LBA 0) ──────────────────────────────────────── */
    write_protective_mbr(sector, disk_blocks);
    p->writes_started = 1;
    if (write_block(devname, 0, sector, 512, block_size) < 0) {
        return install_error(p, "Could not write or verify the protective MBR.");
    }

    /* ── Build partition entries ─────────────────────────────────────── */
    memset(entries, 0, sizeof(entries));

    /* Entry 0: EFI System Partition */
    memcpy(&entries[0], ESP_GUID, 16);
    memcpy(entries + 16, ids[1], 16);
    {
        unsigned long long s = esp_start, e = esp_end;
        memcpy(&entries[32], &s, 8);
        memcpy(&entries[40], &e, 8);
    }

    /* Entry 1: Aegis Root */
    memcpy(&entries[128], AEGIS_ROOT_GUID, 16);
    memcpy(entries + 128 + 16, ids[2], 16);
    {
        unsigned long long s = root_start, e = root_end;
        memcpy(&entries[128+32], &s, 8);
        memcpy(&entries[128+40], &e, 8);
    }

    if (bios) {
        /* Standard BIOS Boot GUID 21686148-6449-6E6F-744E-656564454649.
         * Use only the gap between the GPT and the fixed 1 MiB ESP start.
         * The existing ESP and root retain their entries and exact sizes. */
        _Static_assert(BIOS_LBA >= 2 + GPT_ENTRIES_BYTES / SECTOR, "BIOS overlaps GPT");
        _Static_assert(BIOS_LBA + BIOS_STAGE_SECTORS <= ESP_ALIGN_BYTES / SECTOR,
                       "BIOS overlaps ESP");
        uint64_t s = BIOS_LBA, e = esp_start - 1;
        memcpy(entries + 256, "Hah!IdontNeedEFI", 16);
        memcpy(entries + 256 + 16, ids[3], 16);
        memcpy(entries + 256 + 32, &s, 8);
        memcpy(entries + 256 + 40, &e, 8);
    }
    unsigned int entry_crc = crc32_calc(entries, 128 * 128);

    /* ── Primary GPT header (LBA 1) ─────────────────────────────────── */
    memset(sector, 0, 512);
    memcpy(sector, "EFI PART", 8);
    unsigned int rev = 0x00010000;
    memcpy(&sector[8], &rev, 4);
    unsigned int hsz = 92;
    memcpy(&sector[12], &hsz, 4);
    {
        unsigned long long v;
        v = 1;             memcpy(&sector[24], &v, 8); /* my_lba */
        v = last_lba;      memcpy(&sector[32], &v, 8); /* alt_lba */
        v = first_usable;  memcpy(&sector[40], &v, 8); /* first_usable */
        v = last_usable;   memcpy(&sector[48], &v, 8); /* last_usable */
    }
    memcpy(sector + 56, ids[0], 16);
    {
        unsigned long long v = 2;
        memcpy(&sector[72], &v, 8); /* partition_entry_lba */
    }
    unsigned int nentries = 128;
    memcpy(&sector[80], &nentries, 4);
    unsigned int entry_sz = 128;
    memcpy(&sector[84], &entry_sz, 4);
    memcpy(&sector[88], &entry_crc, 4);
    unsigned int hcrc = crc32_calc(sector, 92);
    memcpy(&sector[16], &hcrc, 4);
    if (write_block(devname, 1, sector, 512, block_size) < 0) {
        return install_error(p, "Could not write or verify the primary GPT header.");
    }

    /* ── Primary partition entries (LBAs 2 .. 2+entry_lbas-1) ────────── */
    {
        unsigned long long i;
        for (i = 0; i < entry_lbas; i++) {
            unsigned long long off = i * block_size;
            unsigned int to_copy   = block_size;
            if (off + to_copy > sizeof(entries))
                to_copy = (unsigned int)(sizeof(entries) - (size_t)off);
            if (write_block(devname, 2 + i,
                            entries + off, to_copy, block_size) < 0) {
                return install_error(p, "Could not write or verify the partition entries.");
            }
        }
    }

    /* ── Backup partition entries (last_lba-entry_lbas .. last_lba-1) ── */
    {
        unsigned long long i;
        for (i = 0; i < entry_lbas; i++) {
            unsigned long long off = i * block_size;
            unsigned int to_copy   = block_size;
            if (off + to_copy > sizeof(entries))
                to_copy = (unsigned int)(sizeof(entries) - (size_t)off);
            unsigned long long dst_lba = last_lba - entry_lbas + i;
            if (write_block(devname, dst_lba,
                            entries + off, to_copy, block_size) < 0) {
                return install_error(p, "Could not write or verify the backup entries.");
            }
        }
    }

    /* ── Backup GPT header (last LBA) ────────────────────────────────── */
    memset(sector, 0, 512);
    memcpy(sector, "EFI PART", 8);
    memcpy(&sector[8], &rev, 4);
    memcpy(&sector[12], &hsz, 4);
    {
        unsigned long long v;
        v = last_lba;                  memcpy(&sector[24], &v, 8);
        v = 1;                         memcpy(&sector[32], &v, 8);
        v = first_usable;              memcpy(&sector[40], &v, 8);
        v = last_usable;               memcpy(&sector[48], &v, 8);
    }
    memcpy(sector + 56, ids[0], 16);
    {
        unsigned long long v = last_lba - entry_lbas;
        memcpy(&sector[72], &v, 8); /* partition_entry_lba for backup */
    }
    memcpy(&sector[80], &nentries, 4);
    memcpy(&sector[84], &entry_sz, 4);
    memcpy(&sector[88], &entry_crc, 4);
    memset(&sector[16], 0, 4);
    hcrc = crc32_calc(sector, 92);
    memcpy(&sector[16], &hcrc, 4);
    if (write_block(devname, last_lba, sector, 512, block_size) < 0) {
        return install_error(p, "Could not write or verify the backup GPT header.");
    }

    if (p && p->on_progress)
        p->on_progress(100, p->ctx);
    return 0;
}
