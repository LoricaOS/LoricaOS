/* Synthetic syscall-510 records. No disk, account or filesystem access. */
#include "libinstall.h"
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#if !defined(unlink) || !defined(rmdir) || !defined(access) || !defined(sync)
#error Build through test-install-disks.sh with all filesystem calls redirected
#endif

static long test_syscall(long number, ...);
#define syscall test_syscall
#include "../user/lib/libinstall/run.c"

#define DEV(n) {n, 1048576, 512, 0}
#define ROOT_SECTORS 1030111 /* exclude alignment, ESP and backup GPT */
static install_blkdev_t devices[] = {
    {"ramdisk0", 129, 512, 0}, {"ramdisk1", 16384, 512, 0}, DEV("nvme0p1"), DEV("usb0d128"),
    DEV("cryptroot"), DEV("pvscsi0p10"), DEV("pmem0d1"), DEV("usb0p1x"),
    DEV("pvscsi0"), {"pmem0", 524288, 4096, 0}, DEV("nvme0"), DEV("usb0"),
    DEV("nvme01p1"), DEV("pvscsi0p"), DEV("nvme0d3"), {"pvscsi0p1", ROOT_SECTORS, 512, 0}
};
static int ndevices = sizeof(devices) / sizeof(devices[0]);

int install_list_blkdevs(install_blkdev_t *out, int max)
{
    if (ndevices < 0) return ndevices;
    int n = ndevices < max ? ndevices : max;
    memcpy(out, devices, n * sizeof(*out));
    return n;
}

/* Each stub observes a real call from run.c. Failure must stop the sequence. */
enum phase { NONE, AUTOLOGIN, ACCOUNTS, GPT, RESCAN, GUI_INI, GUI_POLICY,
             TEXT_POLICY, GUI_EXE, TEXT_EXE, GUI_DIR, FLUSH, ROOT, ESP, SYNCED };
static const char *const paths[SYNCED + 1] = {
    [AUTOLOGIN] = "/etc/aegis/autologin",
    [GUI_INI] = "/apps/gui-installer/app.ini",
    [GUI_POLICY] = "/etc/aegis/caps.d/gui-installer",
    [TEXT_POLICY] = "/etc/aegis/caps.d/installer",
    [GUI_EXE] = "/apps/gui-installer/gui-installer",
    [TEXT_EXE] = "/bin/installer",
    [GUI_DIR] = "/apps/gui-installer"
};
static int present[SYNCED + 1], missing_errno = EPERM;
static enum phase last, fail;
static int steps, completions, errors;
static int partitions = 1;
static int change_parent;
static const char *root_password;

static int record(enum phase phase)
{
    assert(phase == last + 1);
    last = phase;
    return phase == fail ? -1 : 0;
}

static void live_image(int desktop)
{
    for (int i = 0; i <= SYNCED; i++)
        present[i] = paths[i] && (desktop || i == TEXT_POLICY || i == TEXT_EXE);
}

static int remove_entry(const char *path, int dir)
{
    enum phase phase = last + 1;
    assert(phase <= GUI_DIR && paths[phase] && !strcmp(paths[phase], path));
    assert(dir == (phase == GUI_DIR));
    if (record(phase) < 0 || !present[phase]) {
        errno = present[phase] ? EPERM : missing_errno;
        return -1;
    }
    present[phase] = 0;
    return 0;
}

int test_unlink(const char *path) { return remove_entry(path, 0); }
int test_rmdir(const char *path) { return remove_entry(path, 1); }
int test_access(const char *path, int mode)
{
    assert(mode == F_OK && paths[last] && !strcmp(paths[last], path));
    if (present[last]) return 0;
    errno = ENOENT;
    return -1;
}

int install_write_credentials(const char *user, const char *hash, const char *admin)
{
    assert(!strcmp(user, "user") && !strcmp(hash, "hash") && !admin);
    return record(ACCOUNTS);
}

int install_write_gpt(const char *disk, uint64_t blocks, uint32_t size, install_progress_t *p)
{
    assert(!strcmp(disk, "pvscsi0") && blocks == devices[8].block_count &&
           size == devices[8].block_size && p);
    return record(GPT);
}

int install_rescan_gpt(const char *disk)
{
    assert(!strcmp(disk, "pvscsi0"));
    if (change_parent) devices[8].block_count++;
    return record(RESCAN) < 0 ? 0 : partitions;
}

static long test_syscall(long number, ...)
{
    assert(number == SYS_sync);
    for (int i = 0; i <= GUI_DIR; i++) assert(!present[i]);
    if (record(last == GUI_DIR ? FLUSH : SYNCED) == 0) return 0;
    errno = EIO;
    return -1;
}

/* libc's void sync() discards the result of the underlying syscall. */
void test_sync(void) { (void)test_syscall(SYS_sync); }

int install_copy_rootfs(const char *name, uint64_t blocks, uint32_t size,
                        const char *password, install_progress_t *p)
{
    assert(!strcmp(name, "pvscsi0p1") && blocks == devices[15].block_count &&
           size == devices[15].block_size && password == root_password && p);
    return record(ROOT);
}

int install_copy_esp(const char *disk, uint32_t size, install_progress_t *p)
{
    assert(!strcmp(disk, "pvscsi0") && size == devices[8].block_size && p);
    return record(ESP);
}

static void step(const char *label, void *ctx)
{
    /* Only labels emitted directly by run.c. */
    const char *expected[] = {
        "Disabling live autologin", "Writing user accounts", "Rescanning partitions",
        "Removing live installers", "Flushing filesystem", "Syncing disk"
    };
    assert(!ctx && steps == completions && steps < 6 && !strcmp(label, expected[steps]));
    steps++;
}

static void progress(int pct, void *ctx)
{
    assert(!ctx && pct == 100 && completions < steps);
    completions++;
}

static void error(const char *msg, void *ctx)
{
    assert(!ctx && msg && *msg);
    errors++;
}

static void run(const char *disk, uint64_t blocks, uint32_t size,
                enum phase inject, enum phase expected)
{
    install_progress_t p = {step, progress, error, NULL};
    last = NONE;
    fail = inject;
    steps = completions = errors = 0;
    int rc = install_run_all(disk, blocks, size, "user", "hash", NULL, root_password, &p);
    int success = expected == SYNCED && inject == NONE;
    assert(last == expected && rc == (success ? 0 : -1));
    /* GPT and copy implementations would report their own failures. */
    int sync_error = inject == FLUSH || inject == SYNCED;
    assert(errors == (last == NONE || paths[last] || last == ACCOUNTS ||
                      last == RESCAN || sync_error));
    if (paths[last]) assert(steps == completions + 1 && present[last]);
    if (sync_error) assert(steps == completions + 1);
    if (last == NONE) assert(!steps);
    if (success) assert(steps == 6 && completions == 6);
}

int main(void)
{
    install_blkdev_t out[INSTALL_MAX_BLKDEVS];
    assert(install_list_disks(NULL) < 0 && !install_disk_has_aegis(NULL));
    assert(install_list_disks(out) == 4);
    for (int i = 0; i < 4; i++) {
        assert(!strcmp(out[i].name, devices[8 + i].name));
        assert(out[i].block_count == devices[8 + i].block_count);
        assert(out[i].block_size == devices[8 + i].block_size);
    }
    assert(install_disk_has_aegis("pvscsi0"));
    assert(!install_disk_has_aegis("pmem0"));
    assert(!install_disk_has_aegis("usb0"));

    /* A rescan must register p1. When the registry is full, the target's
     * old data/system children are the only slots the rescan can reclaim. */
    install_blkdev_t old_child = devices[6];
    devices[6] = (install_blkdev_t)DEV("pmem01d1");
    assert(install_list_disks(out) == 3);
    assert(!strcmp(out[0].name, "pvscsi0") && !strcmp(out[1].name, "nvme0") &&
           !strcmp(out[2].name, "usb0"));
    run("pmem0", 524288, 4096, NONE, NONE);
    ndevices--;
    assert(install_list_disks(out) == 4);
    ndevices++;
    devices[6] = old_child;

    install_blkdev_t valid[] = {
        DEV("sata0"), DEV("hvdisk0"), DEV("vblk0"), DEV("scsi0"), DEV("nvme1234567"),
        {"nvme1", UINT64_MAX / 4096, 4096, 0}
    };
    for (size_t i = 0; i < sizeof(valid) / sizeof(*valid); i++)
        assert(install_disk_eligible(&valid[i]));
    assert(install_disk_mib(&valid[5]) == UINT64_MAX / (1024 * 1024));
    install_blkdev_t invalid[] = {
        DEV(""), DEV("unknown0"), DEV("usb"), DEV("pmem0p1"), DEV("nvme0p1d1"),
        DEV("nvme12345678"), {"nvme1", UINT64_MAX / 4096 + 1, 4096, 0},
        {"nvme0", 0, 512, 0}, {"nvme0", 1048576, 2048, 0},
        {"nvme0", 18466, 512, 0}, {"nvme0", 2310, 4096, 0}
    };
    for (size_t i = 0; i < sizeof(invalid) / sizeof(*invalid); i++)
        assert(!install_disk_eligible(&invalid[i]));

    install_blkdev_t unterminated = DEV("nvme");
    memset(unterminated.name + 4, '0', sizeof(unterminated.name) - 4);
    assert(!install_disk_eligible(&unterminated));

    ndevices = -1;
    assert(install_list_disks(out) < 0);
    run("pvscsi0", 1048576, 512, NONE, NONE);
    ndevices = 8;
    assert(install_list_disks(out) == 0);
    assert(install_disk_has_aegis("pvscsi0")); /* p10 alone */
    run("pvscsi0", 1048576, 512, NONE, NONE);
    ndevices = 15;
    run("nvme0p1", 1048576, 512, NONE, NONE);
    run("pvscsi0", 1234, 512, NONE, NONE);
    run("pvscsi0", 1048576, 4096, NONE, NONE);
    devices[1].block_count--;
    run("pvscsi0", 1048576, 512, NONE, NONE);
    devices[1].block_count += 2;
    run("pvscsi0", 1048576, 512, NONE, NONE);
    devices[1].block_count--;
    devices[0].block_size = 4096;
    run("pvscsi0", 1048576, 512, NONE, NONE);
    devices[0].block_size = 512;
    devices[0].block_count = UINT64_MAX / 512 + 1;
    assert(!install_image_sectors("ramdisk0", NULL));
    devices[0].block_count = 129;
    /* p10 and the malformed p suffix must never substitute for p1. */
    run("pvscsi0", 1048576, 512, NONE, RESCAN);
    ndevices = 16;
    const enum phase failures[] = {AUTOLOGIN, ACCOUNTS, GPT, RESCAN, GUI_INI,
        GUI_POLICY, TEXT_POLICY, GUI_EXE, TEXT_EXE, GUI_DIR, FLUSH, ROOT, ESP, SYNCED};
    for (size_t i = 0; i < sizeof(failures) / sizeof(*failures); i++) {
        live_image(1);
        run("pvscsi0", 1048576, 512, failures[i], failures[i]);
        /* In-process retry with partially or entirely removed live files. */
        run("pvscsi0", 1048576, 512, NONE, SYNCED);
    }
    live_image(1);
    run("pvscsi0", 1048576, 512, NONE, SYNCED);
    live_image(0); /* Server lacks autologin, the GUI directory and its policy. */
    run("pvscsi0", 1048576, 512, NONE, SYNCED);
    missing_errno = ENOENT;
    live_image(0);
    run("pvscsi0", 1048576, 512, NONE, SYNCED);
    /* Correct name, wrong partition geometry, or unexpected rescan result. */
    partitions = 2;
    run("pvscsi0", 1048576, 512, NONE, RESCAN);
    partitions = 1;
    change_parent = 1;
    run("pvscsi0", 1048576, 512, NONE, RESCAN);
    change_parent = 0;
    devices[8].block_count--;
    devices[15].block_count++;
    run("pvscsi0", 1048576, 512, NONE, RESCAN);
    devices[15].block_count--;
    devices[15].block_size = 4096;
    run("pvscsi0", 1048576, 512, NONE, RESCAN);
    devices[15].block_size = 512;

    /* Oversized live images and tiny disks must fail before any writes. */
    devices[0].block_count = ROOT_SECTORS + 1;
    run("pvscsi0", 1048576, 512, NONE, NONE);
    devices[0].block_count--;
    run("pvscsi0", 1048576, 512, NONE, SYNCED);
    root_password = "test";
    run("pvscsi0", 1048576, 512, NONE, NONE);
    devices[0].block_count -= 8;
    run("pvscsi0", 1048576, 512, NONE, SYNCED);
    devices[8].block_count = 1;
    run("pvscsi0", 1, 512, NONE, NONE);

    /* 4 KiB parent, 512-byte child on a 512 MiB disk. */
    devices[8].block_count = 131072;
    devices[8].block_size = 4096;
    devices[15].block_count = (131072 - 2304 - 5) * 8;
    devices[0].block_count = devices[15].block_count - 8;
    run("pvscsi0", 131072, 4096, NONE, SYNCED);
    devices[0].block_count++;
    run("pvscsi0", 131072, 4096, NONE, NONE);
    /* A small 4Kn disk, with a one-sector tail in the 512-byte root image. */
    root_password = NULL;
    devices[8].block_count = 65536;
    devices[15].block_count = (65536 - 2304 - 5) * 8;
    devices[0].block_count = 129;
    run("pvscsi0", 65536, 4096, NONE, SYNCED);
    puts("Installer disk selection and sequencing passed");
    return 0;
}
