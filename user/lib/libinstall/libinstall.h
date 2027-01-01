/* Shared LoricaOS installer contract. No UI or host disk access here. */
#ifndef LIBINSTALL_H
#define LIBINSTALL_H

#include <stddef.h>
#include <stdint.h>
#include "install_elevate.h"

#define ESP_ALIGN_BYTES (1ULL << 20)
#define ESP_SIZE_BYTES  (8ULL << 20)
#define INSTALL_MAX_DEVICES 16 /* Aegis BLKDEV_MAX */
#define INSTALL_PASSWORD_MAX 63

/* Syscall 510 ABI. Only the raw disk uses native sectors; GPT child devices
 * and the two ramdisks always present 512-byte logical sectors. */
typedef struct {
    char name[16];
    uint64_t block_count;
    uint32_t block_size, _pad;
} install_blkdev_t;

typedef struct {
    install_blkdev_t disk;
    int existing;             /* a LoricaOS root was enumerated */
    const char *unavailable;  /* NULL if eligible, otherwise a display reason */
    uint32_t signature;       /* detect changed partition metadata at commit */
    int bios;                 /* media and target both support BIOS in addition to UEFI */
} install_target_t;

typedef struct {
    char username[32];
    char password[INSTALL_PASSWORD_MAX + 1];
    char confirm[INSTALL_PASSWORD_MAX + 1];
    char admin[INSTALL_PASSWORD_MAX + 1];
    char admin_confirm[INSTALL_PASSWORD_MAX + 1];
    int encrypted, journaled;
} install_account_t;

typedef struct {
    void (*on_step)(const char *label, void *ctx);
    void (*on_progress)(int percent, void *ctx); /* current phase, 0..100 */
    void (*on_error)(const char *message, void *ctx);
    void *ctx;
    int writes_started;       /* never report an untouched disk after this */
    uint64_t filesystem_bytes;
    /* Bytes written AND read back from the root image, optional unlock
     * header and EFI partition. Phase callbacks continue to serve the CLI. */
    uint64_t verified_bytes, image_bytes;
    int bios_installed;       /* set only after the boot record is verified and flushed */
} install_progress_t;

int install_list_blkdevs(install_blkdev_t *out, int max);
int install_disk_has_aegis(const char *devname);
int install_targets(install_target_t out[INSTALL_MAX_DEVICES], const char **error);
void install_size(char *buf, size_t size, uint64_t bytes);
const char *install_validate_account(const install_account_t *account);
int install_confirmed(const install_target_t *target, const char *typed);
/* Rechecks the plan before committing. Consumes and wipes the account. */
int install_run_all(const install_target_t *target, const char *typed,
                    install_account_t *account, install_progress_t *progress);

/* Also used by first-boot configure, useradd and adminpw. */
int install_hash_password(const char *password, char *out, int outsz);
int install_username_valid(const char *username);
int install_make_home(const char *home, int uid, int gid);
int install_write_credentials(const char *username, const char *user_hash,
                              const char *admin_hash);

static inline void install_wipe(void *ptr, size_t len)
{
    volatile unsigned char *p = ptr;
    while (len--) *p++ = 0;
}

#endif
