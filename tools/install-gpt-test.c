/* Real GPT writer, synthetic whole disk. No Aegis or host disk syscalls. */
#include "libinstall.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

#define LIBINSTALL_SYSCALLS_H
static long li_gpt_rescan(const char *name) { (void)name; assert(0); return -1; }
static long li_blkdev_io(const char *name, uint64_t lba, uint64_t blocks,
                         void *buf, int write);
#include "../user/lib/libinstall/gpt.c"

/* Store only the two GPT regions so the same checks cover multi-TiB disks.
 * Any I/O in the intervening space would overwrite partition contents. */
static unsigned char primary[2 * 4096 + 16384], secondary[16384 + 4096];
static uint32_t size;
static uint64_t disk_blocks, fault_lba;
static int errors, done, writes;
enum fault { OK, WRITE_ERROR, READ_ERROR, DROPPED_WRITE, CORRUPTION };
static enum fault fault;

static long li_blkdev_io(const char *name, uint64_t lba, uint64_t blocks,
                         void *buf, int write)
{
    assert(!strcmp(name, "nvme0") && blocks == 1 && lba < disk_blocks);
    assert(!errors && !done);
    uint64_t backup = disk_blocks - 1 - 16384 / size;
    assert(lba < 2 + 16384 / size || lba >= backup);
    unsigned char *block = lba >= backup ? secondary + (lba - backup) * size
                                         : primary + lba * size;
    if (write) {
        writes++;
        if (lba == fault_lba && fault == WRITE_ERROR) return -1;
        if (lba == fault_lba && fault == DROPPED_WRITE) return 0;
        memcpy(block, buf, size);
        if (lba == fault_lba && fault == CORRUPTION) block[size - 1] ^= 1;
    } else {
        if (lba == fault_lba && fault == READ_ERROR) return -1;
        memcpy(buf, block, size);
    }
    return 0;
}

static void error(const char *msg, void *ctx) { assert(!ctx && msg && *msg); errors++; }
static void progress(int pct, void *ctx) { assert(!ctx && pct == 100); done++; }

static uint64_t u64(const unsigned char *p)
{
    uint64_t value;
    memcpy(&value, p, sizeof(value));
    return value;
}

static void check_layout(void)
{
    uint64_t last = disk_blocks - 1, backup = last - 16384 / size;
    const unsigned char *head = primary + size, *tail = secondary + 16384;
    const unsigned char *esp = primary + 2 * size, *root = esp + 128;
    uint32_t protected_blocks;
    memcpy(&protected_blocks, primary + 458, sizeof(protected_blocks));
    assert(primary[450] == 0xee && primary[510] == 0x55 && primary[511] == 0xaa);
    assert(protected_blocks == (last > UINT32_MAX ? UINT32_MAX : last));
    assert(!memcmp(head, "EFI PART", 8) && !memcmp(tail, "EFI PART", 8));
    assert(u64(head + 24) == 1 && u64(head + 32) == last && u64(head + 72) == 2);
    assert(u64(tail + 24) == last && u64(tail + 32) == 1 && u64(tail + 72) == backup);
    assert(u64(head + 40) == 2 + 16384 / size && u64(head + 48) == backup - 1);
    assert(!memcmp(head + 40, tail + 40, 32));
    assert(!memcmp(esp, secondary, 16384));
    assert(u64(esp + 32) * size == 1024 * 1024);
    assert((u64(esp + 40) + 1) * size == 9 * 1024 * 1024);
    assert(u64(root + 32) == u64(esp + 40) + 1 && u64(root + 40) == backup - 1);
    assert(install_root_sectors(disk_blocks, size) ==
           (u64(root + 40) - u64(root + 32) + 1) * (size / 512));
}

int main(void)
{
    install_progress_t p = {NULL, progress, error, NULL};
    assert(install_write_gpt("nvme0", 1, 512, &p) == -1);
    assert(install_write_gpt("nvme0", 1, 0, &p) == -1);
    assert(!writes && !done && errors == 2);
    for (size = 512; size <= 4096; size *= 8) {
        errors = done = writes = 0;
        assert(install_write_gpt("nvme0", UINT64_MAX / size + 1, size, &p) == -1);
        assert(install_write_gpt("nvme0", (9 * 1024 * 1024 + 16384) / size + 2,
                                 size, &p) == -1);
        assert(errors == 2 && !writes && !done);
        disk_blocks = (10 * 1024 * 1024) / size;
        uint64_t backup = disk_blocks - 1 - 16384 / size;
        const uint64_t targets[] = {0, 1, 2, backup, disk_blocks - 1};
        for (size_t i = 0; i < sizeof(targets) / sizeof(*targets); i++) {
            fault_lba = targets[i];
            for (fault = OK; fault <= CORRUPTION; fault++) {
                errors = done = writes = 0;
                memset(primary, 0x5a, sizeof(primary));
                memset(secondary, 0x5a, sizeof(secondary));
                int rc = install_write_gpt("nvme0", disk_blocks, size, &p);
                assert(writes && rc == (fault == OK ? 0 : -1));
                assert(errors == (fault != OK) && done == (fault == OK));
                if (fault != OK) continue;
                assert(writes == 3 + 2 * 16384 / (int)size);
                check_layout();
            }
        }
        fault = OK;
        errors = done = writes = 0;
        disk_blocks = UINT64_MAX / size;
        assert(install_write_gpt("nvme0", disk_blocks, size, &p) == 0);
        assert(!errors && done == 1);
        check_layout();
    }
    puts("Installer GPT geometry and write verification passed");
    return 0;
}
