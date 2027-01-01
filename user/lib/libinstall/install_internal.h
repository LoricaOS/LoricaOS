#ifndef INSTALL_INTERNAL_H
#define INSTALL_INTERNAL_H

#include "libinstall.h"

#define SECTOR 512u
#define TRANSFER 65536u
#define CRYPT_SECTORS 8u
#define GPT_ENTRIES_BYTES (128u * 128u)
#define BIOS_LBA 64u
#define BIOS_STAGE_SECTORS 128u
#define MBR_CODE_BYTES 440u

typedef struct {
    unsigned char *bytes;
    unsigned char *bios;
    uint64_t root_sectors;
    int journaled;
} install_media_t;

/* Both media descriptors use this order. */
enum { ACCOUNT_PASSWD, ACCOUNT_SHADOW, ACCOUNT_GROUP, ACCOUNT_ADMIN, ACCOUNT_FILES };
int install_account_lines(char lines[ACCOUNT_FILES][256], const char *name,
                          const char *hash, const char *admin);
int install_has_root(const install_blkdev_t *list, int count, const char *name);
uint64_t install_media_live_sectors(uint64_t sectors, int *bios);
int install_load_media(install_media_t *media, const install_account_t *account,
                       install_progress_t *p);
uint64_t install_root_sectors(uint64_t blocks, uint32_t block_size);
int install_write_gpt(const char *name, uint64_t blocks, uint32_t block_size,
                      int bios, install_progress_t *p);
int install_bios_mbr(const char *name, uint64_t blocks, const unsigned char *bios);
int install_copy(const install_target_t *target, const install_media_t *media,
                 const char *password, install_progress_t *p);

static inline int install_error(install_progress_t *p, const char *msg)
{
    if (p->on_error) p->on_error(msg, p->ctx);
    return -1;
}

static inline void install_step(install_progress_t *p, const char *label)
{
    if (p->on_step) p->on_step(label, p->ctx);
}

static inline void progress(install_progress_t *p, int percent)
{
    if (p->on_progress) p->on_progress(percent, p->ctx);
}

#endif
