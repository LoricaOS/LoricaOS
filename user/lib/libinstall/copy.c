/* copy.c — block device enumeration + rootfs/ESP copy (libinstall) */
#include "libinstall.h"
#include "syscalls.h"
#include "ext2_grow.h"
#include "cryptroot_crypto.h"
#include <string.h>
#include <stdio.h>
#include <sys/random.h>

/* Aegis presents the ramdisks and GPT children in 512-byte sectors.
 * The EFI image goes directly to the raw disk, which may use 4 KiB LBAs. */
#define RAM_BLOCK_SIZE   512ULL
#define XFER_BYTES       65536ULL /* One kernel block I/O bounce buffer. */

static void report_err(install_progress_t *p, const char *msg)
{
    if (p && p->on_error)
        p->on_error(msg, p->ctx);
}

static int grow_io(void *ctx, uint64_t sector, uint64_t count,
                   void *buf, int write)
{
    return (int)li_blkdev_io((const char *)ctx, sector, count, buf, write);
}

#define CRYPT_PBKDF2_ROUNDS 100000U
typedef struct { const char *dev; install_xts_ctx_t xts; } crypt_io_t;

static int crypt_io(void *opaque,uint64_t sector,uint64_t count,void *buf,int write)
{
    crypt_io_t *c=opaque;unsigned char *p=buf;
    if(write){
        static unsigned char tmp[XFER_BYTES];
        if(count>sizeof(tmp)/RAM_BLOCK_SIZE)return -1;
        memcpy(tmp,buf,(size_t)(count*RAM_BLOCK_SIZE));
        for(uint64_t i=0;i<count;i++)install_xts(&c->xts,tmp+i*RAM_BLOCK_SIZE,512,sector+i,1);
        int rc=(int)li_blkdev_io(c->dev,sector+CRYPT_HEADER_SECTORS,count,tmp,1);
        memset(tmp,0,(size_t)(count*RAM_BLOCK_SIZE));return rc;
    }
    if(li_blkdev_io(c->dev,sector+CRYPT_HEADER_SECTORS,count,buf,0)<0)return -1;
    for(uint64_t i=0;i<count;i++)install_xts(&c->xts,p+i*RAM_BLOCK_SIZE,512,sector+i,0);
    return 0;
}

static void put32(unsigned char *p,uint32_t v)
{ p[0]=v;p[1]=v>>8;p[2]=v>>16;p[3]=v>>24; }

static int crypt_setup(const char *dev,const char *password,crypt_io_t *out,install_progress_t *p)
{
    static unsigned char header[CRYPT_HEADER_SECTORS*RAM_BLOCK_SIZE];
    unsigned char key[64];memset(header,0,sizeof(header));
    memcpy(header,"LORICRY1",8);put32(header+8,1);put32(header+12,CRYPT_HEADER_SECTORS);put32(header+16,CRYPT_PBKDF2_ROUNDS);
    if(getrandom(header+20,16,0)!=16){report_err(p,"secure random unavailable for encrypted root");return -1;}
    install_pbkdf2((const unsigned char *)password,(uint32_t)strlen(password),header+20,CRYPT_PBKDF2_ROUNDS,key);
    install_key_verifier(key,header+36);install_xts_init(&out->xts,key);out->dev=dev;memset(key,0,sizeof(key));
    if(li_blkdev_io(dev,0,CRYPT_HEADER_SECTORS,header,1)<0){report_err(p,"encrypted-root header write failed");return -1;}

    /* Payload I/O uses the in-memory context and skips the header, so it
     * could verify successfully even if the drive lost the header write. */
    static unsigned char check[sizeof(header)];
    if (li_blkdev_io(dev, 0, CRYPT_HEADER_SECTORS, check, 0) < 0 ||
        memcmp(header, check, sizeof(header))) {
        report_err(p, "encrypted-root header verification failed");
        return -1;
    }
    return 0;
}

/* Verify after the last write so a later transfer that damaged an earlier
 * block cannot slip past an immediate read-back. */
static int copy_and_verify(const char *src, uint64_t sectors, const char *dst,
                           uint64_t start_bytes, uint32_t block_size,
                           crypt_io_t *crypt, const char *verify_label,
                           install_progress_t *p)
{
    static unsigned char data[XFER_BYTES], check[XFER_BYTES];
    uint64_t sectors_per_block = block_size / RAM_BLOCK_SIZE;
    if ((block_size != 512 && block_size != 4096) ||
        !sectors || sectors % sectors_per_block) {
        report_err(p, "invalid image or target block size");
        return -1;
    }

    int result = -1;
    uint64_t start_lba = start_bytes / block_size;
    for (int verify = 0; verify < 2; verify++) {
        if (verify && p && p->on_step)
            p->on_step(verify_label, p->ctx);

        int last_pct = -1;
        uint64_t done = 0;
        while (done < sectors) {
            uint64_t chunk = sectors - done;
            if (chunk > XFER_BYTES / RAM_BLOCK_SIZE)
                chunk = XFER_BYTES / RAM_BLOCK_SIZE;
            uint64_t lba = start_lba + done / sectors_per_block;
            uint64_t blocks = chunk / sectors_per_block;

            if (li_blkdev_io(src, done, chunk, data, 0) < 0) {
                report_err(p, verify ? "verify: source read failed" : "block read failed");
                goto out;
            }
            void *buf = verify ? check : data;
            long rc = crypt ? crypt_io(crypt, lba, blocks, buf, !verify)
                            : li_blkdev_io(dst, lba, blocks, buf, !verify);
            if (rc < 0) {
                report_err(p, verify ? "verify: target read failed" : "block write failed");
                goto out;
            }
            if (verify && memcmp(data, check, chunk * RAM_BLOCK_SIZE)) {
                char msg[96];
                snprintf(msg, sizeof(msg), "verification failed on %s at LBA %llu",
                         dst, (unsigned long long)lba);
                report_err(p, msg);
                goto out;
            }
            done += chunk;
            int pct = (int)(done * 100 / sectors);
            if (p && p->on_progress && pct != last_pct && pct % 10 == 0) {
                p->on_progress(pct, p->ctx);
                last_pct = pct;
            }
        }
    }
    result = 0;
out:
    if (crypt) {
        memset(data, 0, sizeof(data));
        memset(check, 0, sizeof(check));
    }
    return result;
}

/* ── Public: install_list_blkdevs ───────────────────────────────────── */

int install_list_blkdevs(install_blkdev_t *out, int max)
{
    if (!out || max <= 0) return -1;
    long n = li_blkdev_list(out,
                            (unsigned long)(sizeof(install_blkdev_t) * (unsigned)max));
    /* No caller can safely inspect more entries than fit in its buffer. */
    return n > max ? -1 : (int)n;
}

/* ── Public: install_copy_esp ───────────────────────────────────────── */

int install_copy_esp(const char *devname, uint32_t block_size,
                     install_progress_t *p)
{
    if (p && p->on_step)
        p->on_step("Installing EFI bootloader", p->ctx);

    uint64_t sectors = install_image_sectors("ramdisk1", p);
    if (!sectors) return -1;
    return copy_and_verify("ramdisk1", sectors, devname, ESP_ALIGN_BYTES,
                           block_size, NULL, "Verifying EFI bootloader", p);
}

/* ── Public: install_copy_rootfs ────────────────────────────────────── */

int install_copy_rootfs(const char *dst_dev, uint64_t dst_blocks,
                        uint32_t block_size, const char *password,
                        install_progress_t *p)
{
    if (block_size != RAM_BLOCK_SIZE || dst_blocks > UINT64_MAX / RAM_BLOCK_SIZE) {
        report_err(p, "invalid root partition geometry");
        return -1;
    }
    uint64_t src_blocks = install_image_sectors("ramdisk0", p);
    if (!src_blocks) return -1;
    int encrypted = password && password[0];
    uint64_t usable_blocks=dst_blocks;
    if (encrypted) {
        if(dst_blocks<=CRYPT_HEADER_SECTORS){report_err(p,"target too small for encrypted root");return -1;}
        usable_blocks-=CRYPT_HEADER_SECTORS;
    }
    if (src_blocks > usable_blocks) {
        report_err(p, "rootfs larger than target partition");
        return -1;
    }

    crypt_io_t crypt;
    if (p && p->on_step)
        p->on_step(encrypted ? "Encrypting root filesystem" : "Copying root filesystem", p->ctx);
    if (encrypted && crypt_setup(dst_dev, password, &crypt, p) < 0)
        return -1;
    if (copy_and_verify("ramdisk0", src_blocks, dst_dev, 0, RAM_BLOCK_SIZE,
                        encrypted ? &crypt : NULL, "Verifying root filesystem", p) < 0)
        return -1;

    if (p && p->on_step)
        p->on_step("Expanding root filesystem", p->ctx);
    const char *grow_error = NULL;
    uint64_t grown_sectors = 0;
    ext2_grow_io_fn io = encrypted ? crypt_io : grow_io;
    void *io_ctx = encrypted ? (void *)&crypt : (void *)dst_dev;
    if (ext2_grow(io, io_ctx, usable_blocks,
                  &grown_sectors, &grow_error) < 0) {
        report_err(p, grow_error ? grow_error : "root filesystem expansion failed");
        return -1;
    }
    if (!grown_sectors || grown_sectors > usable_blocks) {
        report_err(p, "invalid root filesystem size after expansion");
        return -1;
    }
    if (p && p->on_progress) p->on_progress(100, p->ctx);
    return 0;
}
