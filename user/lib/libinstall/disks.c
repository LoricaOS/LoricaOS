/* disks.c — target selection shared by the text and graphical installers. */
#include "libinstall.h"
#include <string.h>

static int decimal_index(const char *s)
{
    return *s && s[strspn(s, "0123456789")] == '\0';
}

int install_disk_eligible(const install_blkdev_t *dev)
{
    /* Syscall 510 has no parent or device-type field. Match the whole
     * Aegis driver name and unit number, excluding ramdisks, cryptroot,
     * both GPT child suffixes (pN and dN), and unknown devices. */
    static const char *const drivers[] = {
        "nvme", "sata", "vblk", "scsi", "pvscsi", "hvdisk", "pmem", "usb"
    };
    /* Aegis leaves four characters for GPT suffixes up to d128. */
    if (!dev || !memchr(dev->name, '\0', sizeof(dev->name) - 4) ||
        !install_root_sectors(dev->block_count, dev->block_size))
        return 0;

    for (size_t i = 0; i < sizeof(drivers) / sizeof(drivers[0]); i++) {
        size_t len = strlen(drivers[i]);
        if (!strncmp(dev->name, drivers[i], len) && decimal_index(dev->name + len))
            return 1;
    }
    return 0;
}

static int has_partition(const install_blkdev_t *devs, int n,
                         const char *devname, int include_data)
{
    size_t len = strlen(devname);
    if (!len || len > sizeof(devs[0].name) - 3) return 0;
    for (int i = 0; i < n; i++) {
        const char *name = devs[i].name;
        if (memchr(name, '\0', sizeof(devs[i].name)) &&
            !strncmp(name, devname, len) &&
            (name[len] == 'p' || (include_data && name[len] == 'd')) &&
            name[len + 1] != '0' && decimal_index(name + len + 1))
            return 1;
    }
    return 0;
}

int install_list_disks(install_blkdev_t out[INSTALL_MAX_BLKDEVS])
{
    if (!out) return -1;
    install_blkdev_t devs[INSTALL_MAX_BLKDEVS];
    int n = install_list_blkdevs(devs, INSTALL_MAX_BLKDEVS);
    if (n < 0) return n;
    int count = 0;
    for (int i = 0; i < n; i++) {
        if (!install_disk_eligible(&devs[i])) continue;
        /* Rescanning needs one slot for p1. Aegis unregisters the target's
         * old partitions first, so even a full registry can replace them. */
        if (n == INSTALL_MAX_BLKDEVS && !has_partition(devs, n, devs[i].name, 1))
            continue;
        out[count++] = devs[i];
    }
    return count;
}

uint64_t install_image_sectors(const char *name, install_progress_t *p)
{
    if (!name || (strcmp(name, "ramdisk0") && strcmp(name, "ramdisk1"))) {
        if (p && p->on_error) p->on_error("unknown installation image", p->ctx);
        return 0;
    }
    int esp = !strcmp(name, "ramdisk1");
    install_blkdev_t devs[INSTALL_MAX_BLKDEVS];
    int n = install_list_blkdevs(devs, INSTALL_MAX_BLKDEVS);
    for (int i = 0; i < n; i++) {
        if (strncmp(devs[i].name, name, sizeof(devs[i].name))) continue;
        if (devs[i].block_size != 512 || !devs[i].block_count ||
            devs[i].block_count > UINT64_MAX / 512) break;
        /* Truncating the source would let verification of the prefix pass. */
        if (esp && devs[i].block_count != ESP_SIZE_BYTES / 512) break;
        return devs[i].block_count;
    }
    if (p && p->on_error)
        p->on_error(esp ? "missing or incorrectly sized EFI image (ramdisk1)"
                        : "missing or invalid root filesystem image (ramdisk0)", p->ctx);
    return 0;
}

int install_list_targets(install_target_t out[INSTALL_MAX_BLKDEVS], const char **reason)
{
    install_blkdev_t devs[INSTALL_MAX_BLKDEVS];
    int n = install_list_disks(devs);
    if (n <= 0) {
        *reason = n < 0 ? "Cannot list disks. Check administrator access."
                        : "No suitable disk found.";
        return n;
    }
    uint64_t image = install_image_sectors("ramdisk0", NULL);
    if (!image || !install_image_sectors("ramdisk1", NULL)) {
        *reason = "Missing or invalid installation image.";
        return -1;
    }
    int count = 0;
    for (int i = 0; i < n; i++) {
        uint64_t root = install_root_sectors(devs[i].block_count, devs[i].block_size);
        if (!install_root_fits(root, image, 0)) continue;
        out[count++] = (install_target_t){devs[i], install_root_fits(root, image, 1)};
    }
    *reason = count ? NULL : "No disk has room for the installation image.";
    return count;
}

int install_disk_has_aegis(const char *devname)
{
    if (!devname) return 0;
    install_blkdev_t devs[INSTALL_MAX_BLKDEVS];
    int n = install_list_blkdevs(devs, INSTALL_MAX_BLKDEVS);
    return has_partition(devs, n, devname, 0);
}
