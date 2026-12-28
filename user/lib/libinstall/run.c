/* run.c — install_run_all orchestrator (libinstall) */
#include "libinstall.h"
#include "syscalls.h"
#include "../first_boot.h"
#include <string.h>
#include <unistd.h>

static void report_err(install_progress_t *p, const char *msg)
{
    if (p && p->on_error)
        p->on_error(msg, p->ctx);
}

static int disk_present(const install_blkdev_t *devs, int n, const char *name,
                        uint64_t blocks, uint32_t size)
{
    for (int i = 0; i < n; i++)
        if (!strncmp(devs[i].name, name, sizeof(devs[i].name)))
            return devs[i].block_count == blocks && devs[i].block_size == size;
    return 0;
}

int install_run_all(const char *devname, uint64_t disk_blocks,
                    uint32_t block_size,
                    const char *username,
                    const char *user_hash,
                    const char *admin_hash,
                    const char *root_password,
                    install_progress_t *p)
{
    if (!devname || !username || !user_hash) {
        report_err(p, "invalid arguments to install_run_all");
        return -1;
    }

    /* The user may have unplugged the selected disk while entering account
     * details. Recheck its name and geometry before making any changes. */
    install_blkdev_t devs[INSTALL_MAX_BLKDEVS];
    int n = install_list_disks(devs);
    if (!disk_present(devs, n, devname, disk_blocks, block_size)) {
        report_err(p, "target disk unavailable or changed");
        return -1;
    }

    /* Reject incomplete live media and undersized disks before changing
     * accounts or overwriting the target's partition table. */
    uint64_t image = install_image_sectors("ramdisk0", p);
    if (!image || !install_image_sectors("ramdisk1", p))
        return -1;
    uint64_t root = install_root_sectors(disk_blocks, block_size);
    if (!install_root_fits(root, image, root_password && *root_password)) {
        report_err(p, "disk too small for the installation image");
        return -1;
    }

    /* The new account could have the same name as the live user. */
    if (p && p->on_step)
        p->on_step("Disabling live autologin", p->ctx);
    if (remove_boot_file("/etc/aegis/autologin") != 0) {
        report_err(p, "cannot disable live autologin");
        return -1;
    }
    if (p && p->on_progress) p->on_progress(100, p->ctx);

    if (p && p->on_step)
        p->on_step("Writing user accounts", p->ctx);
    if (install_write_credentials(username, user_hash, admin_hash) < 0) {
        report_err(p, "writing user accounts failed");
        return -1;
    }
    if (p && p->on_progress) p->on_progress(100, p->ctx);

    if (install_write_gpt(devname, disk_blocks, block_size, p) < 0)
        return -1;

    if (p && p->on_step)
        p->on_step("Rescanning partitions", p->ctx);
    int nparts = install_rescan_gpt(devname);
    if (nparts != 1) {
        report_err(p, "partition rescan failed");
        return -1;
    }

    /* Our GPT has exactly one Aegis root, registered as <disk>p1. */
    n = install_list_blkdevs(devs, INSTALL_MAX_BLKDEVS);
    if (!disk_present(devs, n, devname, disk_blocks, block_size)) {
        report_err(p, "target disk unavailable or changed after rescan");
        return -1;
    }
    size_t devname_len = strlen(devname);
    int i;
    for (i = 0; i < n; i++) {
        if (strncmp(devs[i].name, devname, devname_len) == 0 &&
            strncmp(devs[i].name + devname_len, "p1", 3) == 0)
            break;
    }
    if (i >= n) {
        report_err(p, "root partition not found after rescan");
        return -1;
    }
    if (devs[i].block_size != 512 || devs[i].block_count != root) {
        report_err(p, "root partition size changed after rescan");
        return -1;
    }
    if (p && p->on_progress) p->on_progress(100, p->ctx);

    /* The raw copy must exclude live-only files. This process already has
     * INSTALL and can retry even after its executable has been unlinked.
     * An installed system cannot rely on init having that authority. */
    if (p && p->on_step)
        p->on_step("Removing live installers", p->ctx);
    static const char *const files[] = {
        "/apps/gui-installer/app.ini",
        "/etc/aegis/caps.d/gui-installer",
        "/etc/aegis/caps.d/installer",
        "/apps/gui-installer/gui-installer",
        "/bin/installer",
    };
    for (size_t j = 0; j < sizeof(files) / sizeof(files[0]); j++) {
        if (remove_boot_file(files[j]) != 0) {
            char msg[96];
            snprintf(msg, sizeof(msg), "cannot remove %s", files[j]);
            report_err(p, msg);
            return -1;
        }
    }
    /* As with unlink, Aegis ext2 can report EPERM for an absent directory
     * on server media or a retry. Confirm it is actually gone. */
    const char *dir = "/apps/gui-installer";
    if (rmdir(dir) != 0 && errno != ENOENT &&
        !(errno == EPERM && access(dir, F_OK) != 0 && errno == ENOENT)) {
        report_err(p, "cannot remove /apps/gui-installer");
        return -1;
    }
    if (p && p->on_progress) p->on_progress(100, p->ctx);

    /* Flush the account and cleanup changes from ext2's cache to ramdisk0
     * before the raw block copy reads it. */
    if (p && p->on_step)
        p->on_step("Flushing filesystem", p->ctx);
    if (aegis_sync() != 0) {
        report_err(p, "filesystem flush failed before copying");
        return -1;
    }
    if (p && p->on_progress) p->on_progress(100, p->ctx);

    if (install_copy_rootfs(devs[i].name, devs[i].block_count, devs[i].block_size,
                            root_password, p) < 0)
        return -1;

    /* The ESP image already includes Limine and its configuration. */
    if (install_copy_esp(devname, block_size, p) < 0)
        return -1;

    if (p && p->on_step)
        p->on_step("Syncing disk", p->ctx);
    if (aegis_sync() != 0) {
        report_err(p, "disk sync failed after copying");
        return -1;
    }
    if (p && p->on_progress) p->on_progress(100, p->ctx);

    return 0;
}
