/* Offline personalization of a factory template. See tools/build-install-media.py.
 * All offsets are relative to the unpacked ext2 image, not the target disk.
 * We only replace existing, single-block files and rename the factory home;
 * there is no filesystem allocator or directory traversal in the installer. */
#include "install_internal.h"
#include "ext2_layout.h"
#include "syscalls.h"
#include <bearssl.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

#define BLOCK 4096u

typedef struct {
    char magic[8];
    uint32_t blocks, home;
    uint32_t inode[ACCOUNT_FILES], data[ACCOUNT_FILES];
    uint32_t live_blocks;
    unsigned char digest[32], reserved[428];
} media_header_t;
_Static_assert(sizeof(media_header_t) == SECTOR, "media descriptor must fit one sector");

static int read_header(uint64_t sectors, media_header_t *h)
{
    if (sectors < 2 || li_blkdev_io("ramdisk1", 0, 1, h, 0) ||
        (memcmp(h->magic, "LORINST3", 8) && memcmp(h->magic, "LORINST4", 8)) || !h->blocks ||
        h->blocks > h->live_blocks || h->live_blocks > 32768 ||
        sectors - 1 > (ESP_SIZE_BYTES + h->blocks * BLOCK) / SECTOR)
        return -1;
    if (h->magic[7] == '4' && sectors - 1 != (ESP_SIZE_BYTES + h->blocks * BLOCK) / SECTOR)
        return -1;
    for (size_t i = 0; i < sizeof(h->reserved); ++i)
        if (h->reserved[i]) return -1;
    return 0;
}

/* New unsigned x86 templates carry the BIOS loader in the FAT16 reserved
 * area. Accept only the fixed build layout. Neither offsets nor transfer
 * sizes are chosen by the media. Return -1 for inconsistent metadata. */
static int bios_layout(const unsigned char *esp)
{
    unsigned reserved = esp[14] | ((unsigned)esp[15] << 8);
    const unsigned char *tag = esp + SECTOR + MBR_CODE_BYTES;
    int marker = !memcmp(tag, "LORBIOS1", 8);
    if (!marker && reserved < 2 + BIOS_STAGE_SECTORS) return 0;
    uint32_t lba, count;
    memcpy(&lba, tag + 8, sizeof(lba));
    memcpy(&count, tag + 12, sizeof(count));
    if (reserved != 2 + BIOS_STAGE_SECTORS || !marker ||
        lba != BIOS_LBA || count != BIOS_STAGE_SECTORS ||
        esp[11] != 0 || esp[12] != 2) return -1;
    return 1;
}

uint64_t install_media_live_sectors(uint64_t sectors, int *bios)
{
    media_header_t h;
    *bios = 0;
    if (read_header(sectors, &h)) return 0;
    if (h.magic[7] == '4') {
        /* Preview only. Commit repeats this against the full verified ESP. */
        unsigned char esp[2 * SECTOR];
        if (li_blkdev_io("ramdisk1", 1, 2, esp, 0)) return 0;
        *bios = bios_layout(esp);
        if (*bios < 0) return 0;
    }
    return h.live_blocks * (BLOCK / SECTOR);
}

/* Inflate directly into the bounded staging copy, not a second full buffer.
 * Only a partial sector of zero padding may follow the single zlib stream. */
static int unpack(uint64_t sectors, unsigned char *out, size_t size)
{
    unsigned char *buf = malloc(TRANSFER);
    z_stream stream = { .next_out = out, .avail_out = (unsigned)size };
    if (!buf || inflateInit(&stream) != Z_OK) {
        free(buf);
        return -1;
    }
    int rc = -1;
    for (uint64_t lba = 1; lba < sectors;) {
        unsigned count = TRANSFER / SECTOR;
        if (sectors - lba < count) count = (unsigned)(sectors - lba);
        if (li_blkdev_io("ramdisk1", lba, count, buf, 0)) break;
        lba += count;
        stream.next_in = buf;
        stream.avail_in = count * SECTOR;
        int status = inflate(&stream, Z_NO_FLUSH);
        if (status == Z_STREAM_END) {
            if (stream.avail_out || lba != sectors || stream.avail_in >= SECTOR) break;
            rc = 0;
            for (unsigned i = 0; i < stream.avail_in; ++i)
                if (stream.next_in[i]) rc = -1;
            break;
        }
        if (status != Z_OK || stream.avail_in) break;
    }
    inflateEnd(&stream);
    free(buf);
    return rc;
}

static uint16_t read16(const unsigned char *p)
{
    return p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t read32(const unsigned char *p)
{
    return read16(p) | ((uint32_t)read16(p + 2) << 16);
}

static int personalize(unsigned char *root, const media_header_t *h,
                       const install_account_t *a, install_progress_t *p)
{
    uint32_t bytes = h->blocks * BLOCK;
    const unsigned char *sb = root + 1024;
    if (read16(sb + 56) != 0xef53 || read32(sb + 4) != h->blocks ||
        read32(sb + 24) != 2 || read32(sb + 32) != 32768 ||
        !ext2_supported(read32(sb + 92), read32(sb + 96), read32(sb + 100)) ||
        !(read32(sb + 92) & EXT2_FEATURE_RESIZE_INO) ||
        !(read32(sb + 100) & EXT2_FEATURE_SPARSE_SB) ||
        read16(sb + 206) != EXT2_MAX_GDT - 1)
        return install_error(p, "Unsupported system image. Recreate the installation media.");
    if (h->home > bytes - 40 || read16(root + h->home + 4) < 40 ||
        root[h->home + 6] != 4 || root[h->home + 7] != 2 ||
        memcmp(root + h->home + 8, "live", 4))
        return install_error(p, "Invalid home directory in the installation image.");
    for (int i = 0; i < ACCOUNT_FILES; ++i) {
        uint32_t offset = h->inode[i], data = h->data[i];
        int mode = (i == ACCOUNT_SHADOW || i == ACCOUNT_ADMIN) ? 0100600 : 0100644;
        if (offset > bytes - 128 || data < BLOCK || data > bytes - BLOCK ||
            data % BLOCK || read16(root + offset) != mode ||
            read32(root + offset + 40) != data / BLOCK ||
            read32(root + offset + 4) > BLOCK)
            return install_error(p, "Invalid account layout in the installation image.");
    }

    int rc = -1;
    char hash[128], admin[128] = "", lines[ACCOUNT_FILES][256];
    if (install_hash_password(a->password, hash, sizeof(hash)) ||
        (a->admin[0] && install_hash_password(a->admin, admin, sizeof(admin))) ||
        install_account_lines(lines, a->username, hash, admin)) {
        install_error(p, "Could not prepare account credentials.");
        goto done;
    }
    for (int i = 0; i < ACCOUNT_FILES; ++i) {
        uint32_t len = (uint32_t)strlen(lines[i]);
        memset(root + h->data[i], 0, BLOCK);
        memcpy(root + h->data[i], lines[i], len);
        memcpy(root + h->inode[i] + 4, &len, sizeof(len)); /* ext2 i_size */
    }
    size_t len = strlen(a->username);
    root[h->home + 6] = (unsigned char)len;
    memset(root + h->home + 8, 0, 32);
    memcpy(root + h->home + 8, a->username, len);
    rc = 0;
done:
    install_wipe(hash, sizeof(hash));
    install_wipe(admin, sizeof(admin));
    install_wipe(lines, sizeof(lines));
    return rc;
}

int install_load_media(install_media_t *m, const install_account_t *a, install_progress_t *p)
{
    install_blkdev_t devs[INSTALL_MAX_DEVICES];
    int n = install_list_blkdevs(devs, INSTALL_MAX_DEVICES);
    uint64_t sectors = 0, live = 0;
    for (int i = 0; i < n; ++i) {
        if (!strcmp(devs[i].name, "ramdisk1") && devs[i].block_size == SECTOR)
            sectors = devs[i].block_count;
        if (!strcmp(devs[i].name, "ramdisk0") && devs[i].block_size == SECTOR)
            live = devs[i].block_count;
    }
    media_header_t h;
    if (read_header(sectors, &h) || h.live_blocks * (BLOCK / SECTOR) != live)
        return install_error(p, "Missing system image. Boot the current LoricaOS live ISO.");

    m->root_sectors = (uint64_t)h.blocks * (BLOCK / SECTOR);
    size_t size = ESP_SIZE_BYTES + m->root_sectors * SECTOR;
    m->bytes = malloc(size);
    if (!m->bytes) return install_error(p, "Not enough memory to stage the system image.");
    if (h.magic[7] == '4') {
        /* The indexed disk already expands blocks from its private snapshot. */
        for (size_t off = 0; off < size; off += TRANSFER) {
            size_t n = size - off < TRANSFER ? size - off : TRANSFER;
            if (li_blkdev_io("ramdisk1", 1 + off / SECTOR, n / SECTOR, m->bytes + off, 0))
                return install_error(p, "Could not read the installation media.");
        }
    } else if (unpack(sectors, m->bytes, size))
        return install_error(p, "Could not unpack the installation media.");

    /* Check the exact expanded snapshot before personalization or disk I/O. */
    br_sha256_context ctx;
    unsigned char digest[32];
    br_sha256_init(&ctx);
    br_sha256_update(&ctx, &h, offsetof(media_header_t, digest));
    br_sha256_update(&ctx, m->bytes, size);
    br_sha256_out(&ctx, digest);
    if (memcmp(digest, h.digest, sizeof(digest)))
        return install_error(p, "Media verification failed. Recreate the live ISO.");
    int bios = h.magic[7] == '4' ? bios_layout(m->bytes) : 0;
    if (bios < 0)
        return install_error(p, "Invalid BIOS boot files. Recreate the live ISO.");
    m->bios = bios ? m->bytes + SECTOR : NULL;
    return personalize(m->bytes + ESP_SIZE_BYTES, &h, a, p);
}
