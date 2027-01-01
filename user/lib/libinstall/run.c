/* Shared discovery, review and commit boundary for both installers. */
#include "install_internal.h"
#include "ext2_layout.h"
#include "syscalls.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

/* The kernel boots these roots in this order, NOT in enumeration order.
 * Until the kernel exposes a boot-disk identity, never promise a second
 * installation will boot in preference to an existing higher-priority one. */
static const char *const boot_disks[] = {
    "nvme0", "sata0", "vblk0", "scsi0", "pvscsi0", "hvdisk0", "usb0"
};

static const char *probe(install_target_t *t, uint64_t source_sectors)
{
    install_blkdev_t *d = &t->disk;
    if (d->block_size != 512 && d->block_size != 4096)
        return "Unsupported sector size";
    if (install_root_sectors(d->block_count, d->block_size) < source_sectors + CRYPT_SECTORS)
        return "Too small for LoricaOS";
    /* A live ISO written to USB or another raw disk can itself appear in
     * the list. Never offer ISO9660 media as a whole-disk target. */
    unsigned char buf[4096];
    if (li_blkdev_io(d->name, 32768 / d->block_size, 1, buf, 0))
        return "Cannot read this disk";
    if (!memcmp(buf + 1, "CD001", 5)) return "Installation media";
    t->signature = 2166136261u;
    for (int i = 0; i < 2; ++i) {
        if (li_blkdev_io(d->name, i, 1, buf, 0)) return "Cannot read this disk";
        for (unsigned j = 0; j < d->block_size; ++j)
            t->signature = (t->signature ^ buf[j]) * 16777619u;
    }
    return NULL;
}

int install_targets(install_target_t out[INSTALL_MAX_DEVICES], const char **error)
{
    install_blkdev_t list[INSTALL_MAX_DEVICES];
    int n = install_list_blkdevs(list, INSTALL_MAX_DEVICES);
    *error = NULL;
    if (n < 0) {
        *error = "Cannot list disks. Check administrator authorization.";
        return -1;
    }
    uint64_t sectors = 0, media = 0;
    int bios = 0;
    for (int i = 0; i < n; ++i) {
        if (!strcmp(list[i].name, "ramdisk0") && list[i].block_size == SECTOR)
            sectors = list[i].block_count;
        if (!strcmp(list[i].name, "ramdisk1") && list[i].block_size == SECTOR)
            media = install_media_live_sectors(list[i].block_count, &bios);
    }
    if (!sectors || media != sectors) {
        *error = "Boot the current LoricaOS installation ISO.";
        return -1;
    }
    int count = 0, earlier_root = 0;
    for (size_t k = 0; k < sizeof(boot_disks) / sizeof(*boot_disks); ++k) {
        for (int i = 0; i < n; ++i) {
            if (strcmp(list[i].name, boot_disks[k])) continue;
            install_target_t *t = &out[count++];
            *t = (install_target_t){ .disk = list[i], .existing = install_has_root(list, n, list[i].name) };
            t->bios = bios && list[i].block_size == SECTOR;
            if (earlier_root)
                t->unavailable = "Disconnect the other LoricaOS disk first";
            else if (!t->existing && n == INSTALL_MAX_DEVICES)
                t->unavailable = "No free partition slots";
            else
                t->unavailable = probe(t, sectors);
            if (t->existing) earlier_root = 1;
        }
    }
    if (!count) *error = "No supported disks found. Connect a disk and rescan.";
    return count;
}

void install_size(char *buf, size_t size, uint64_t bytes)
{
    uint64_t mib = bytes >> 20;
    if (mib >= 1024)
        snprintf(buf, size, "%llu.%llu GiB", (unsigned long long)(mib / 1024),
                 (unsigned long long)(mib % 1024 * 10 / 1024));
    else
        snprintf(buf, size, "%llu MiB", (unsigned long long)mib);
}

const char *install_validate_account(const install_account_t *a)
{
    if (!a || !install_username_valid(a->username))
        return "Use a-z, 0-9, _ or -; start with a letter or underscore.";
    if (!strcmp(a->username, "wheel")) return "Choose another name. The wheel group already exists.";
    if (!a->password[0]) return "Enter a password for your account.";
    if (strcmp(a->password, a->confirm)) return "The account passwords do not match.";
    if (strcmp(a->admin, a->admin_confirm)) return "The admin passwords do not match.";
    /* Early boot unlock accepts only printable ASCII. */
    for (int i = 0; i < 2; ++i)
        for (const char *p = i ? a->admin : a->password; *p; ++p)
            if (*p < 32 || *p > 126) return "Use printable ASCII characters in passwords.";
    return NULL;
}

int install_confirmed(const install_target_t *t, const char *typed)
{
    return t && !t->unavailable && t->disk.name[0] && typed && !strcmp(t->disk.name, typed);
}

int install_run_all(const install_target_t *t, const char *typed, install_account_t *a,
                    install_progress_t *p)
{
    install_progress_t silent = {0};
    if (!p) p = &silent;
    p->writes_started = 0;
    p->bios_installed = 0;
    p->filesystem_bytes = 0;
    p->verified_bytes = p->image_bytes = 0;
    int rc = -1, locked = 0;
    install_media_t media = {0};
    const char *error = install_validate_account(a);
    if (!install_confirmed(t, typed)) error = "Type the exact disk name to confirm.";
    if (error) {
        install_error(p, error);
        goto done;
    }
    install_step(p, "Checking media and preparing your account");
    if (install_load_media(&media, a, p)) goto done;
    /* Both front ends can be open. The live root is RAM-only, so a crash
     * leaves a fail-closed lock until reboot, never on the installed disk. */
    if (mkdir("/etc/aegis/installing", 0700)) {
        install_error(p, "Could not lock Setup. Check for another install or reboot live media.");
        goto done;
    }
    locked = 1;
    install_target_t disks[INSTALL_MAX_DEVICES];
    int n = install_targets(disks, &error);
    if (n <= 0) {
        install_error(p, error);
        goto done;
    }
    const install_blkdev_t *d = &t->disk;
    int found = 0;
    for (int i = 0; i < n; ++i) {
        const install_target_t *v = &disks[i];
        if (!strcmp(d->name, v->disk.name) && !v->unavailable &&
            v->disk.block_count == d->block_count && v->disk.block_size == d->block_size &&
            v->existing == t->existing && v->signature == t->signature &&
            v->bios == t->bios && v->bios == (media.bios && d->block_size == SECTOR)) ++found;
    }
    uint64_t available = install_root_sectors(d->block_count, d->block_size);
    media.journaled=a->journaled;
    uint64_t extra=media.journaled ? (EXT3_JOURNAL_BLOCKS+1)*8u : 0;
    if (found != 1 || available < media.root_sectors + extra + (a->encrypted ? CRYPT_SECTORS : 0) ||
        (extra && media.root_sectors+extra>32768u*8)) {
        install_error(p, "Disk changed or no longer fits. Rescan and select again.");
        goto done;
    }
    progress(p, 100);
    rc = install_copy(t, &media, a->encrypted ? a->password : NULL, p);
done:
    if (locked) rmdir("/etc/aegis/installing");
    if (a) install_wipe(a, sizeof(*a));
    if (media.bytes) {
        install_wipe(media.bytes, ESP_SIZE_BYTES + media.root_sectors * SECTOR);
        free(media.bytes);
    }
    return rc;
}
