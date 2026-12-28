/* Exercise both copy passes in memory. Never link Aegis disk syscalls. */
#include "libinstall.h"
#include <assert.h>
#include <sys/random.h>
#include <string.h>

#define LIBINSTALL_SYSCALLS_H
static long li_blkdev_list(install_blkdev_t *out, unsigned long bytes);
static long li_blkdev_io(const char *name, uint64_t lba, uint64_t blocks,
                         void *buf, int write);

/* Exercise volume I/O only. Use recognizable dummy metadata and leave
 * payload bytes unchanged so the same block checks cover both layouts. */
#define LORICA_CRYPTROOT_CRYPTO_H
typedef int install_xts_ctx_t;
static int volume;
#define install_xts(ctx, data, ...) assert(volume && *(ctx) && (data) != NULL)
#define install_xts_init(ctx, key) (*(ctx) = 1)
#define install_key_verifier(key, dst) memset(dst, 0x33, 32)
#define install_pbkdf2(pw, n, salt, rounds, key) ((void)(pw), memset(key, 0x22, 64))
#define getrandom(buf, n, flags) (assert(volume), memset(buf, 0x11, n), (int)(n))
#include "../user/lib/libinstall/copy.c"

static install_blkdev_t images[] = {
    {"ramdisk0", 129, 512, 0}, /* one full transfer plus a single sector */
    {"ramdisk1", 16384, 512, 0}
};
static unsigned char source[ESP_SIZE_BYTES], target[ESP_SIZE_BYTES];
static unsigned char header[CRYPT_HEADER_SECTORS * 512];
static uint32_t native;
static uint64_t written, checked, pending;
static int steps, completions, errors, grown;
enum fault { OK, SOURCE_READ, TARGET_WRITE, SOURCE_REREAD, TARGET_READ,
             CLOBBER_FIRST, CORRUPT_FIRST, CORRUPT_LAST, GROW, GROW_EMPTY, GROW_OVERSIZE,
             HEADER_WRITE, DROP_HEADER, SHORT_HEADER, HEADER_READ };
static enum fault fault;

static long li_blkdev_list(install_blkdev_t *out, unsigned long bytes)
{
    assert(out && bytes > 0 && bytes <= INSTALL_MAX_BLKDEVS * sizeof(*out));
    memcpy(out, images, bytes < sizeof(images) ? bytes : sizeof(images));
    return 2;
}

static long li_blkdev_io(const char *name, uint64_t lba, uint64_t blocks,
                         void *buf, int write)
{
    int esp = native != 0;
    uint64_t length = images[esp].block_count * 512;
    int src = !strcmp(name, images[esp].name);
    uint32_t size = esp && !src ? native : 512;
    uint64_t start = esp && !src ? ESP_ALIGN_BYTES / size : 0;
    assert(!errors && length <= sizeof(source) && blocks && blocks <= 65536 / size);
    if (volume && !src) {
        assert(!esp && !strcmp(name, "nvme0p1"));
        if (!lba) {
            assert(blocks == CRYPT_HEADER_SECTORS && !written);
            if (write) {
                if (fault == HEADER_WRITE) return -1;
                if (fault != DROP_HEADER)
                    memcpy(header, buf, fault == SHORT_HEADER ? 512 : sizeof(header));
            } else {
                if (fault == HEADER_READ) return -1;
                memcpy(buf, header, sizeof(header));
            }
            return 0;
        }
        start = CRYPT_HEADER_SECTORS;
    }
    assert(lba >= start && lba - start <= length / size);
    uint64_t offset = (lba - start) * size, bytes = blocks * size;
    assert(bytes <= length - offset);
    if (src) {
        int verify = written == length;
        assert(!write && !pending && offset == (verify ? checked : written));
        if (offset && fault == (verify ? SOURCE_REREAD : SOURCE_READ)) return -1;
        memcpy(buf, source + offset, bytes);
        pending = bytes;
        return 0;
    }
    assert(!strcmp(name, esp ? "nvme0" : "nvme0p1"));
    assert(bytes == pending);
    pending = 0;
    if (write) {
        assert(offset == written && !checked);
        if (offset && fault == TARGET_WRITE) return -1;
        memcpy(target + offset, buf, bytes);
        /* A subsequent write damages an earlier, apparently good block. */
        if (offset == 65536 && fault == CLOBBER_FIRST) target[0] ^= 1;
        written += bytes;
    } else {
        assert(written == length && offset == checked);
        if (offset && fault == TARGET_READ) return -1;
        memcpy(buf, target + offset, bytes);
        checked += bytes;
        if (fault == CORRUPT_FIRST && !offset) ((unsigned char *)buf)[0] ^= 1;
        if (fault == CORRUPT_LAST && checked == length)
            ((unsigned char *)buf)[bytes - 1] ^= 1;
    }
    return 0;
}

int ext2_grow(ext2_grow_io_fn io, void *ctx, uint64_t count,
              uint64_t *result, const char **error)
{
    assert(io && result && error);
    if (volume) assert(io == crypt_io && count == 512 - CRYPT_HEADER_SECTORS);
    else assert(!strcmp(ctx, "nvme0p1") && count == 512);
    assert(!errors && checked == 129 * 512);
    grown++;
    *result = fault == GROW_EMPTY ? 0 : fault == GROW_OVERSIZE ? count + 1 : count;
    return fault == GROW ? -1 : 0;
}

static void step(const char *label, void *ctx)
{
    assert(label && !ctx && steps == completions && !errors);
    steps++;
}

static void progress(int pct, void *ctx)
{
    assert(!ctx && pct >= 0 && pct <= 100 && completions < steps && !errors);
    if (pct == 100) completions++;
}

static void error(const char *msg, void *ctx)
{
    assert(!ctx && msg && *msg);
    errors++;
}

int main(void)
{
    install_progress_t p = {step, progress, error, NULL};
    install_blkdev_t list[2];
    assert(install_list_blkdevs(list, 1) < 0); /* syscall reports two records */
    assert(install_list_blkdevs(list, -1) < 0);
    assert(install_list_blkdevs(list, 0) < 0);
    assert(install_list_blkdevs(NULL, 1) < 0);
    assert(install_copy_rootfs("nvme0p1", UINT64_MAX / 512 + 1, 512, NULL, &p) < 0);
    assert(install_copy_rootfs("nvme0p1", 512, 4096, NULL, &p) < 0);
    assert(!written && !checked && !pending && !grown && !steps && errors == 2);
    errors = 0;
    assert(install_copy_rootfs("nvme0p1", 128, 512, NULL, &p) < 0);
    assert(!written && !checked && !pending && !grown && errors == 1);
    native = 4096;
    images[1].block_count++;
    errors = 0;
    assert(install_copy_esp("nvme0", native, &p) < 0);
    assert(!written && !checked && !pending && !completions && errors == 1);
    images[1].block_count--;
    steps = errors = 0;
    assert(install_copy_esp("nvme0", 0, &p) < 0);
    assert(!written && !checked && !pending && !completions && errors == 1);

    for (size_t i = 0; i < sizeof(source); i++)
        source[i] = (unsigned char)(i ^ (i >> 8) ^ (i >> 16));
    const struct { uint32_t esp_size; int encrypted; enum fault last; } cases[] = {
        {0, 0, GROW_OVERSIZE}, {512, 0, CORRUPT_LAST}, {4096, 0, CORRUPT_LAST},
        {0, 1, HEADER_READ}
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
        native = cases[i].esp_size;
        volume = cases[i].encrypted;
        uint64_t length = native ? ESP_SIZE_BYTES : 129 * 512;
        for (fault = OK; fault <= cases[i].last; fault++) {
            memset(header, 0x5a, sizeof(header));
            written = checked = pending = steps = completions = errors = grown = 0;
            int rc = native ? install_copy_esp("nvme0", native, &p)
                            : install_copy_rootfs("nvme0p1", 512, 512, volume ? "test" : NULL, &p);
            assert(rc == (fault == OK ? 0 : -1) && errors == (fault != OK));
            assert(!pending && completions == steps - errors);
            if (fault >= HEADER_WRITE) {
                assert(steps == 1 && !written && !checked && !grown);
                continue;
            }
            /* Read and write failures occur after one successful transfer. */
            int copying = fault == SOURCE_READ || fault == TARGET_WRITE;
            int verifying = fault == SOURCE_REREAD || fault == TARGET_READ ||
                            fault == CLOBBER_FIRST || fault == CORRUPT_FIRST;
            assert(written == (copying ? 65536 : length));
            assert(checked == (copying ? 0 : verifying ? 65536 : length));
            if (fault == CLOBBER_FIRST) assert(target[0] != source[0]);
            else assert(!memcmp(target, source, written));
            assert(grown == (!native && (fault == OK || fault >= GROW)));
            assert(steps == 2 - copying + grown);
        }
    }
    puts("Installer copy and verification passed");
    return 0;
}
