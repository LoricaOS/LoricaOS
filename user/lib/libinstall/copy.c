/* Copy the private, personalized template. All reads and writes use the
 * device's own sector size. The kernel presents GPT children as 512e. */
#include "install_internal.h"
#include "syscalls.h"
#include "cryptroot_crypto.h"
#include "ext2_grow.h"
#include <stdio.h>
#include <string.h>
#include <sys/random.h>

typedef struct {
    char name[16];
    int encrypted;
    install_progress_t *progress;
    install_xts_ctx_t xts;
} root_io_t;

static void grow_progress(void *ctx, int percent)
{
    progress(((root_io_t *)ctx)->progress, percent);
}

static int root_io(void *opaque, uint64_t sector, uint64_t count, void *buf, int write)
{
    root_io_t *root = opaque;
    if (write && !count) return (int)syscall(SYS_sync);
    if (!root->encrypted)
        return (int)li_blkdev_io(root->name, sector, count, buf, write);
    if (count > TRANSFER / SECTOR) return -1;
    unsigned char tmp[TRANSFER];
    unsigned char *data = write ? tmp : buf;
    uint64_t lba = sector + CRYPT_SECTORS;
    if (write) memcpy(tmp, buf, count * SECTOR);
    else if (li_blkdev_io(root->name, lba, count, buf, 0)) return -1;
    for (uint64_t i = 0; i < count; ++i)
        install_xts(&root->xts, data + i * SECTOR, SECTOR, sector + i, write);
    if (!write) return 0;
    int rc = (int)li_blkdev_io(root->name, lba, count, tmp, 1);
    install_wipe(tmp, count * SECTOR);
    return rc;
}

static int prepare_encryption(root_io_t *root, unsigned char *header, const char *password)
{
    uint32_t fields[] = { 1, CRYPT_SECTORS, 100000 };
    memcpy(header, "LORICRY1", 8);
    memcpy(header + 8, fields, sizeof(fields));
    if (getrandom(header + 20, 16, 0) != 16) return -1;
    unsigned char key[64];
    install_pbkdf2((const unsigned char *)password, (uint32_t)strlen(password),
                   header + 20, fields[2], key);
    install_key_verifier(key, header + 36);
    install_xts_init(&root->xts, key);
    install_wipe(key, sizeof(key));
    root->encrypted = 1;
    return 0;
}

static int check_partition(const install_blkdev_t *d, const char *name, uint64_t expected)
{
    /* Aegis only registers LoricaOS roots, so the second GPT entry is p1.
     * Don't accept a prefix match or stale geometry after a rescan. */
    if (li_gpt_rescan(d->name) != 1) return -1;
    install_blkdev_t list[INSTALL_MAX_DEVICES];
    int n = install_list_blkdevs(list, INSTALL_MAX_DEVICES), found = 0;
    for (int i = 0; i < n; ++i)
        if (!strcmp(list[i].name, name) && list[i].block_size == SECTOR &&
            list[i].block_count == expected) ++found;
    return found == 1 ? 0 : -1;
}

static int copy_verified(const char *name, uint64_t lba, unsigned bs, unsigned char *src,
                         uint64_t bytes, root_io_t *root, install_progress_t *p)
{
    static unsigned char check[TRANSFER];
    int last = 0;
    for (uint64_t pos = 0; pos < bytes;) {
        size_t size = bytes - pos > TRANSFER ? TRANSFER : (size_t)(bytes - pos);
        uint64_t count = size / bs;
        int bad;
        if (root) {
            bad = root_io(root, lba, count, src + pos, 1) ||
                  root_io(root, lba, count, check, 0);
        } else {
            bad = li_blkdev_io(name, lba, count, src + pos, 1) ||
                  li_blkdev_io(name, lba, count, check, 0);
        }
        if (bad || memcmp(src + pos, check, size)) {
            char message[100];
            snprintf(message, sizeof(message), "%s: %s at sector %llu.", name,
                     bad ? "disk I/O failed" : "verification failed", (unsigned long long)lba);
            install_wipe(check, sizeof(check));
            return install_error(p, message);
        }
        p->verified_bytes += size;
        pos += size;
        lba += count;
        int percent = (int)(pos * 100 / bytes);
        if (percent != last) progress(p, percent);
        last = percent;
    }
    install_wipe(check, sizeof(check));
    return 0;
}

int install_copy(const install_target_t *t, const install_media_t *m, const char *password,
                 install_progress_t *p)
{
    root_io_t root = { .progress = p };
    const install_blkdev_t *d = &t->disk;
    int bios = m->bios && d->block_size == SECTOR;
    p->image_bytes = m->root_sectors * SECTOR + ESP_SIZE_BYTES +
                     (password ? CRYPT_SECTORS * SECTOR : 0) +
                     (bios ? BIOS_STAGE_SECTORS * SECTOR : 0);
    uint64_t sectors = install_root_sectors(d->block_count, d->block_size);
    unsigned char header[CRYPT_SECTORS * SECTOR] = {0};
    int rc = -1;
    if (m->journaled) {
        uint64_t generation=li_media_generation(d->name);
        if (!generation || syscall(522,4,d->name,generation)<0)
            return install_error(p,"Journaling needs a compatible kernel and disk cache flush.");
    }
    if (snprintf(root.name, sizeof(root.name), "%sp1", d->name) >= (int)sizeof(root.name))
        return install_error(p, "Unsupported disk name.");
    if (password) {
        install_step(p, "Preparing encrypted storage");
        if (prepare_encryption(&root, header, password)) {
            install_error(p, "Random data unavailable. Cannot encrypt the system.");
            goto done;
        }
        progress(p, 100);
    }
    if (install_write_gpt(d->name, d->block_count, d->block_size, bios, p)) goto done;
    if (check_partition(d, root.name, sectors)) {
        install_error(p, "The new system partition did not match the planned layout.");
        goto done;
    }
    if (password) {
        install_step(p, "Writing and checking the unlock header");
        if (copy_verified(root.name, 0, SECTOR, header, sizeof(header), NULL, p)) goto done;
        sectors -= CRYPT_SECTORS;
    }
    install_step(p, password ? "Encrypting and verifying system files" : "Copying and verifying system files");
    if (copy_verified(root.name, 0, SECTOR, m->bytes + ESP_SIZE_BYTES,
                      m->root_sectors * SECTOR, &root, p)) goto done;
    install_step(p, "Expanding the system filesystem");
    const char *error = NULL;
    uint64_t grown = 0;
    if (ext2_grow(root_io, &root, sectors, &grown, &error, grow_progress) < 0) {
        install_error(p, error ? error : "Filesystem expansion failed.");
        goto done;
    }
    if (m->journaled) {
        install_step(p,"Creating and verifying the ext3 journal");
        if (ext3_install_journal(root_io,&root,m->root_sectors,grown,&error)<0) {
            install_error(p,error);
            goto done;
        }
    }
    p->filesystem_bytes = grown * SECTOR;
    progress(p, 100);
    install_step(p, "Installing and verifying UEFI boot files");
    if (copy_verified(d->name, ESP_ALIGN_BYTES / d->block_size, d->block_size,
                      m->bytes, ESP_SIZE_BYTES, NULL, p)) goto done;
    if (bios) {
        install_step(p, "Installing and verifying BIOS boot files");
        if (copy_verified(d->name, BIOS_LBA, SECTOR, m->bios + SECTOR,
                          BIOS_STAGE_SECTORS * SECTOR, NULL, p)) goto done;
        if (syscall(SYS_sync) < 0 || install_bios_mbr(d->name, d->block_count, m->bios)) {
            install_error(p, "Could not flush or verify the BIOS boot record.");
            goto done;
        }
    }
    if (syscall(SYS_sync) < 0) {
        install_error(p, "Disk cache flush failed. Installation could not be verified.");
        goto done;
    }
    p->bios_installed = bios;
    rc = 0;
done:
    install_wipe(&root, sizeof(root));
    install_wipe(header, sizeof(header));
    return rc;
}
