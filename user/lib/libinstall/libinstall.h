/* libinstall.h — LoricaOS installation logic shared by the text and GUI
 * installers. Callers handle prompts and display progress via callbacks. */
#ifndef LIBINSTALL_H
#define LIBINSTALL_H

#include <stdint.h>
#include "install_elevate.h"

/* On-disk ESP layout, shared by gpt.c (partition table math) and copy.c
 * (raw image copy).  ESP_SIZE_BYTES MUST equal the size of esp.img exactly
 * (Makefile ESP rule: dd count=16384 512B sectors = 8 MiB) — the
 * installer raw-copies the esp.img ramdisk onto the ESP partition. */
#define ESP_ALIGN_BYTES (1ULL * 1024 * 1024)   /* 1 MiB start alignment */
#define ESP_SIZE_BYTES  (8ULL * 1024 * 1024)   /* 8 MiB: two 3 MiB kernels */
#define GPT_ENTRY_BYTES (128ULL * 128)
#define CRYPT_HEADER_SECTORS 8ULL

/* Aegis exposes the root partition in 512-byte sectors, including on
 * 4 KiB disks. Leave space for the backup entries and final GPT header.
 * The Aegis GPT scanner skips single-native-block partitions. */
static inline uint64_t install_root_sectors(uint64_t disk_blocks, uint32_t block_size)
{
    if ((block_size != 512 && block_size != 4096) ||
        disk_blocks > UINT64_MAX / block_size)
        return 0;
    uint64_t reserved = (ESP_ALIGN_BYTES + ESP_SIZE_BYTES + GPT_ENTRY_BYTES)
                        / block_size + 1;
    if (disk_blocks <= reserved + 1) return 0;
    return (disk_blocks - reserved) * (block_size / 512);
}

/* Compare in 512-byte sectors after reserving the GPT and ESP. */
static inline int install_root_fits(uint64_t root, uint64_t image, int encrypted)
{
    return image && image <= root && (!encrypted || root - image >= CRYPT_HEADER_SECTORS);
}

/* Progress callback struct.  All callbacks are optional (NULL is OK).
 *
 *   on_step     — called at the start of each named phase
 *                 ("Writing partition table", "Copying root filesystem", ...).
 *   on_progress — called while a phase is running, 0..100.
 *   on_error    — called with a human-readable message if a step fails.
 *                 libinstall always returns -1 from the failing call;
 *                 the error callback is purely for UI display.
 *
 * `ctx` is an opaque caller pointer passed back to every callback. */
typedef struct {
    void (*on_step)(const char *label, void *ctx);
    void (*on_progress)(int pct, void *ctx);
    void (*on_error)(const char *msg, void *ctx);
    void *ctx;
} install_progress_t;

/* Block device enumeration.  Layout matches the kernel syscall-510
 * ABI exactly: {char[16], uint64, uint32, uint32 pad}. */
#define INSTALL_MAX_BLKDEVS 16  /* Aegis BLKDEV_MAX */
typedef struct {
    char     name[16];
    uint64_t block_count;
    uint32_t block_size;
    uint32_t _pad;
} install_blkdev_t;

int install_list_blkdevs(install_blkdev_t *out, int max);

/* Validate ramdisk0 (rootfs) or ramdisk1 (exact ESP image) and return
 * its length in 512-byte sectors, or zero with a diagnostic. */
uint64_t install_image_sectors(const char *name, install_progress_t *p);

/* Only whole disks supported by the installer. The filtered list preserves
 * kernel order and returns a negative value if enumeration failed. */
int install_disk_eligible(const install_blkdev_t *dev);
int install_list_disks(install_blkdev_t out[INSTALL_MAX_BLKDEVS]);

/* Live installers only. Keep disks that can fit the root image and flag
 * whether the optional header also fits. On zero or error, set *reason. */
typedef struct {
    install_blkdev_t disk;
    int fits_encrypted;
} install_target_t;

int install_list_targets(install_target_t out[INSTALL_MAX_BLKDEVS], const char **reason);

/* For whole disks returned by install_list_disks. Both the block count
 * and size are native, and eligibility checks their product fits. */
static inline uint64_t install_disk_mib(const install_blkdev_t *dev)
{
    return dev->block_count * dev->block_size / (1024 * 1024);
}

/* Aegis registers system partitions as <disk>pN and data partitions as
 * <disk>dN. Only a system partition indicates an existing installation. */
int install_disk_has_aegis(const char *devname);

/* GPT — write protective MBR + primary GPT + backup GPT.
 * Creates the ESP described above at 1 MiB and an Aegis root after it.
 * (rest of disk).
 * block_size must be 512 or 4096 (native LBA size of the device).
 * Returns 0 on success, -1 on I/O error (error callback fired). */
int install_write_gpt(const char *devname, uint64_t disk_blocks,
                      uint32_t block_size, install_progress_t *p);

/* Ask the kernel to re-enumerate partitions on `devname`.
 * Returns the number of partitions found (>0 on success). */
int install_rescan_gpt(const char *devname);

/* Copy ramdisk1 (the ESP image embedded as module 2 in the live
 * ISO) to the ESP partition on `devname`.
 * block_size: native LBA size of devname (512 or 4096). */
int install_copy_esp(const char *devname, uint32_t block_size,
                     install_progress_t *p);

/* Copy ramdisk0 (the ext2 rootfs image embedded as module 1) to
 * `dst_dev` (the Aegis root partition found via install_rescan_gpt).
 * Then grow the copied filesystem to the partition, capped at 16 GiB by
 * the installer's one-block ext2 group-descriptor table. dst_blocks and
 * block_size refer to the partition's logical 512-byte sectors, even on
 * 4 KiB disks. Emits on_progress every 10%. */
int install_copy_rootfs(const char *dst_dev, uint64_t dst_blocks,
                        uint32_t block_size, const char *root_password,
                        install_progress_t *p);

/* Hash a password using crypt(3) with a fresh SHA-512 salt.
 * `out` must be at least 128 bytes.  Returns 0 on success. */
int install_hash_password(const char *password, char *out, int outsz);

/* Validate a username: [a-z_][a-z0-9_-]* up to 31 chars. Rejects ':' and
 * newlines (which would corrupt the colon/line-delimited account files).
 * Returns 1 if valid, 0 otherwise. */
int install_username_valid(const char *username);

/* Create a user's home directory: mkdir /home (if needed) and `home`, then
 * chown it to uid:gid. Idempotent if the home already exists. One shared home-
 * creation policy for the installer (primary user) and useradd (additional
 * users) — LoricaOS always creates a home when an account is created. Returns
 * 0 on success, -1 on failure. */
int install_make_home(const char *home, int uid, int gid);

/* Write a complete account record through the existing protected path.
 * flags selects O_APPEND or O_TRUNC (optionally O_CREAT). Pass mode 0 to
 * retain existing permissions. Returns -1 on write, mode, sync or close error. */
int install_write_account_file(const char *path, const char *text,
                               int flags, unsigned mode);

/* Write /etc/passwd, /etc/shadow, /etc/group and the /etc/aegis/admin
 * elevation credential on the currently mounted rootfs for the single
 * primary user. LoricaOS has no "root": that user IS uid 0 (uid 0 is just
 * the first assigned uid and grants no power). `username` and `user_hash`
 * are required. `admin_hash` is the SEPARATE admin-elevation credential;
 * pass NULL (or "") to default it to `user_hash` (sudo-style elevation
 * with the user's own password). */
int install_write_credentials(const char *username,
                              const char *user_hash,
                              const char *admin_hash);

/* One-shot orchestration driver.  Runs every phase in order using
 * the supplied progress struct.  Both the TUI and GUI installer
 * drive this after collecting disk + credentials from the user.
 *
 * Write accounts, write and rescan the GPT, flush the live filesystem,
 * copy and verify the root filesystem, grow it, then copy and verify the
 * ESP (including Limine and its configuration) and sync the disk.
 *
 * Returns 0 on success, -1 on any failure.  On failure, the error
 * callback has been called with a diagnostic and the partially-
 * written disk is left in place (caller may retry or abort). */
int install_run_all(const char *devname, uint64_t disk_blocks,
                    uint32_t block_size,
                    const char *username,
                    const char *user_hash,
                    const char *admin_hash,   /* NULL/"" = user_hash */
                    const char *root_password, /* NULL/"" = plaintext root */
                    install_progress_t *p);

/* Obtain a sudo-style admin session for THIS process so the kernel will
 * authorize raw whole-disk writes (CAP_KIND_DISK_ADMIN). Fork/exec's
 * /bin/login -elevate, which verifies the separate admin credential
 * (/etc/aegis/admin) and elevates its parent (this process).
 *
 *   admin_pw != NULL — feed the password to login over a pipe on its stdin
 *                      (GUI installer: no controlling tty).
 *   admin_pw == NULL — leave stdin connected to the shared tty so login
 *                      prompts interactively (text installer).
 *
 * Returns 0 if login verified the credential and elevation succeeded,
 * <0 on any failure (bad password, fork/exec error). Must be called before
 * the first install_run_all / install_copy_* on the target disk. */
int install_elevate(const char *admin_pw);

#endif /* LIBINSTALL_H */
