/* Installer admission tests. No syscall can touch a host disk or /etc. */
#define _GNU_SOURCE
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "install_internal.h"

static install_blkdev_t devices[INSTALL_MAX_DEVICES] = {
    { "ramdisk0", 98304, 512, 0 }, { "ramdisk1", 9000, 512, 0 },
    { "nvme0", 393216, 512, 0 }, { "nvme0p1", 20000, 512, 0 },
    { "vblk0", 393216, 512, 0 }, { "cryptroot", 98000, 512, 0 },
    { "pvscsi0", 393216, 512, 0 }, { "pmem0", 1024, 512, 0 }
};
static int count = 8, changed, iso, busy, locked, copied, errors, media_failed;
static int corrupt, writes, dual;

#define LIBINSTALL_SYSCALLS_H
static long li_blkdev_list(install_blkdev_t *list, unsigned long size)
{
    if (count < 0) return -1;
    assert(count * sizeof(*list) <= size);
    memcpy(list, devices, count * sizeof(*list));
    return count;
}
static long li_blkdev_io(const char *name, uint64_t lba, uint64_t n, void *buf, int write)
{
    static unsigned char last[4096];
    assert(n == 1);
    int bs = !strcmp(name, "nvme0") ? devices[2].block_size : 512;
    if (write) {
        assert(locked && !strcmp(name, "nvme0"));
        memcpy(last, buf, bs);
        ++writes;
    } else if (writes) {
        memcpy(buf, last, bs);
        if (corrupt && lba == 1) ((unsigned char *)buf)[0] ^= 1;
    } else {
        memset(buf, changed, bs);
        if (iso && lba * bs == 32768) memcpy((char *)buf + 1, "CD001", 5);
    }
    return 0;
}

static int lock_dir(const char *path, mode_t mode)
{
    assert(!strcmp(path, "/etc/aegis/installing") && mode == 0700);
    if (busy) return -1;
    locked = 1;
    return 0;
}
static int unlock_dir(const char *path)
{
    assert(locked && !strcmp(path, "/etc/aegis/installing"));
    locked = 0;
    return 0;
}
static ssize_t random_bytes(void *out, size_t size, unsigned flags)
{ (void)flags; memset(out, 43, size); return (ssize_t)size; }

#define mkdir lock_dir
#define rmdir unlock_dir
#define getrandom random_bytes
#include "../../lib/libinstall/devices.c"
#include "../../lib/libinstall/run.c"
#include "../../lib/libinstall/gpt.c"

int install_username_valid(const char *s) { return s && *s; }
uint64_t install_media_live_sectors(uint64_t sectors, int *bios)
{
    *bios = dual;
    return sectors == 9000 ? 98304 : 0;
}
int install_load_media(install_media_t *m, const install_account_t *a, install_progress_t *p)
{
    (void)a;
    m->root_sectors = 98304;
    m->bios = dual ? (unsigned char *)"stage" : NULL;
    return media_failed ? install_error(p, "media failed") : 0;
}
int install_copy(const install_target_t *t, const install_media_t *m, const char *password,
                 install_progress_t *p)
{
    assert(locked && m->root_sectors && password && *password);
    ++copied;
    return install_write_gpt(t->disk.name, t->disk.block_count, t->disk.block_size, 0, p);
}
static void on_error(const char *msg, void *ctx)
{ (void)ctx; assert(msg && *msg); ++errors; }

static void run(const install_target_t *t, const char *name, int success, int started)
{
    install_account_t a = { "demo", "test", "test", "", "", 1, 0 };
    install_progress_t p = { .on_error = on_error };
    errors = writes = copied = 0;
    assert((install_run_all(t, name, &a, &p) == 0) == success);
    assert(!locked && errors == !success && copied == started);
    assert(p.writes_started == started && !!writes == started);
    assert(!memcmp(&a, &(install_account_t){0}, sizeof(a)));
}

int main(void)
{
    install_target_t targets[INSTALL_MAX_DEVICES];
    const char *error;
    devices[1].block_count = 0;
    assert(install_targets(targets, &error) < 0 && error);
    devices[1].block_count = 9000;
    devices[0].block_count++;
    assert(install_targets(targets, &error) < 0 && error);
    devices[0].block_count--;
    assert(install_targets(targets, &error) == 3 && !error);
    assert(targets[0].existing && !targets[0].unavailable && targets[1].unavailable);
    assert(!strcmp(targets[2].disk.name, "pvscsi0"));
    strcpy(devices[3].name, "other");
    devices[2].block_count = 5;
    assert(install_targets(targets, &error) == 3 && targets[0].unavailable);
    devices[2].block_count = 393216;
    devices[2].block_size = 2048;
    assert(install_targets(targets, &error) == 3 && targets[0].unavailable);
    devices[2].block_size = 512;
    iso = 1;
    assert(install_targets(targets, &error) == 3 && targets[0].unavailable);
    iso = 0;
    assert(install_targets(targets, &error) == 3 && !targets[0].unavailable);
    assert(!targets[0].bios);
    dual = 1;
    run(targets, "nvme0", 0, 0); /* changed boot layout since review */
    assert(install_targets(targets, &error) == 3 && targets[0].bios);
    devices[2].block_size = 4096;
    assert(install_targets(targets, &error) == 3 && !targets[0].bios);
    devices[2].block_size = 512;
    dual = 0;
    assert(install_targets(targets, &error) == 3 && !targets[0].bios);
    run(targets, "nvme0x", 0, 0);
    run(targets, "", 0, 0);
    changed = 1;
    run(targets, "nvme0", 0, 0);
    changed = 0;
    busy = 1;
    run(targets, "nvme0", 0, 0);
    busy = 0;
    media_failed = 1;
    run(targets, "nvme0", 0, 0);
    media_failed = 0;
    count = -1;
    run(targets, "nvme0", 0, 0);
    count = 8;
    corrupt = 1;
    run(targets, "nvme0", 0, 1);
    corrupt = 0;
    run(targets, "nvme0", 1, 1);
    assert(writes == 67);
    assert(install_root_sectors(5, 512) == 0 && install_root_sectors(5, 0) == 0);
    assert(install_root_sectors(49152, 4096) == (49152 - 2304 - 5) * 8);
    puts("disks: preflight, changed target, lock, confirmation, failed verification and wipe passed");
}
