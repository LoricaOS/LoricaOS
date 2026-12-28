/* Image-managed disk administration client. Only this window gains disk
 * authority, through the same fixed-target login boundary as Setup. */
#define _GNU_SOURCE
#include "admin_targets.h"
#include "install_elevate.h"
#include "layout.h"
#include <usb_events.h>
#include <controls.h>
#include <font.h>
#include <lumen_client.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

enum { MEDIA=522, LIST=0, EJECT=1, RESCAN=2, PROBE=5, REPLAY=6,
       CLAIM_LAYOUT=7, LAYOUT_IO=8, MAX_DISKS=16 };
enum { PART=1, BUSY=2, REMOVABLE=4, OFFLINE=8, BARRIER=16, CONTAINER=32, SYSTEM=64 };
typedef struct {
    char name[16], drive[16];
    uint64_t generation, blocks, start;
    uint32_t sector, flags;
} device_t;
_Static_assert(sizeof(device_t)==64, "sys_media ABI");
typedef struct {
    device_t device;
    char target[64], type[12], access[12];
    unsigned long long total, free;
} row_t;

enum { WIDTH=768, HEIGHT=504, VISIBLE=6, X=246, BODY=WIDTH-X-26 };
enum { PASSWORD=1, ENTER, REFRESH, SCAN, READ_ONLY, WRITE, DETACH, REMOVE,
       CANCEL, CONFIRM, OVERVIEW, HEALTH, TOOLS, CHECK, RECOVER, CREATE, FORMAT,
       DELETE_PART, VERIFY, ROW=32 };
typedef struct {
    int valid, warning, temperature;
    unsigned spare, used;
    unsigned long long hours, cycles;
} health_t;
static struct {
    lumen_window_t *window;
    surface_t surface;
    glyph_ui_t form;
    int authorized, selected, first, count, confirm, error, overflow;
    unsigned owner;
    int page, pending;
    health_t health;
    char verify[16], request[32];
    char password[127], message[160];
    row_t rows[MAX_DISKS];
} ui;

static void note(const char *s, int error)
{
    snprintf(ui.message,sizeof(ui.message),"%s",s);
    ui.error=error;
}

static void wipe(void)
{
    volatile char *p=ui.password;
    for (size_t i=0;i<sizeof(ui.password);i++) p[i]=0;
}

static int valid_name(const char *name)
{
    if (!*name || !memchr(name,0,16)) return 0;
    for (;*name;name++)
        if (!(*name>='a' && *name<='z') && !(*name>='0' && *name<='9')) return 0;
    return 1;
}

static const device_t *physical(const device_t *d);

static void refresh(void)
{
    const device_t *current=ui.count ? &ui.rows[ui.selected].device : NULL;
    const device_t *parent=current ? physical(current) : NULL;
    uint64_t selected=current ? current->generation : 0;
    uint64_t fallback=parent ? parent->generation : 0;
    ui.count=ui.selected=ui.first=ui.confirm=0;
    ui.page=OVERVIEW;
    ui.pending=0;
    ui.form.focus=REFRESH;
    device_t dev[MAX_DISKS];
    long n=syscall(MEDIA,LIST,dev,sizeof(dev));
    if (n<0 || n>MAX_DISKS) { note("Cannot read disks. Check the kernel version.",1); return; }
    for (long i=0;i<n;i++) {
        device_t *d=&dev[i];
        if (!valid_name(d->name) || !valid_name(d->drive) || !d->generation ||
            !strncmp(d->name,"ramdisk",7) || !strcmp(d->name,"cryptroot")) continue;
        /* A layout change re-registers partitions. Keep the same physical
         * disk selected, never a new partition with a recycled name. */
        if (d->generation==selected || (d->generation==fallback &&
            (!ui.count || ui.rows[ui.selected].device.generation!=selected)))
            ui.selected=ui.count;
        ui.rows[ui.count++]=(row_t){ .device=*d };
    }
    FILE *mounts=fopen("/proc/volumes","r");
    if (!mounts) { ui.count=0; note("Could not read mounted volumes.",1); return; }
    char line[192], name[16];
    while (fgets(line,sizeof(line),mounts)) {
        row_t r={0};
        unsigned long long id;
        if (sscanf(line,"%15s %63s %11s %llu %11s %llu %llu",name,r.target,r.type,
                   &id,r.access,&r.total,&r.free)!=7) continue;
        for (int i=0;i<ui.count;i++) {
            device_t *d=&ui.rows[i].device;
            if (d->generation==id && !strcmp(name,d->name)) {
                r.device=*d;
                ui.rows[i]=r;
            }
        }
    }
    fclose(mounts);
    ui.first=ui.selected/VISIBLE*VISIBLE;
    if (ui.count) ui.form.focus=ROW+ui.selected;
    note("",0);
    dprintf(2,"[DISKS] devices=%d\n",ui.count);
}

static void read_health(const device_t *d)
{
    ui.health=(health_t){0};
    if ((d->flags&OFFLINE) || strcmp(d->drive,"nvme0")) return;
    FILE *fp=fopen("/proc/smart","r");
    if (!fp) return;
    health_t h={0};
    char name[16], state[12];
    if (fscanf(fp,"device: %15s health: %11s temperature: %d spare: %u used: %u "
                  "poweronhours: %llu powercycles: %llu",name,state,&h.temperature,
                  &h.spare,&h.used,&h.hours,&h.cycles)==7 &&
        !strcmp(name,d->drive) && (!strcmp(state,"OK") || !strcmp(state,"WARNING"))) {
        h.valid=1;
        h.warning=strcmp(state,"OK")!=0;
        ui.health=h;
    }
    fclose(fp);
}

static const device_t *physical(const device_t *d)
{
    for (int i=0;i<ui.count;i++) {
        const device_t *p=&ui.rows[i].device;
        if (!(p->flags&PART) && !strcmp(p->name,d->drive)) return p;
    }
    return NULL;
}

static int destructive(int action)
{
    return action==CREATE || action==FORMAT || action==DELETE_PART;
}

static int mounted_children(const device_t *d)
{
    int count=0;
    for (int i=0;i<ui.count;++i) {
        const row_t *r=&ui.rows[i];
        if (strcmp(r->device.drive,d->name)) continue;
        if (r->device.flags & (SYSTEM|OFFLINE)) return -1;
        if (r->target[0]) count++;
    }
    return count;
}

static int allowed(const row_t *r, int action)
{
    unsigned flags=r->device.flags;
    if (action==DETACH) return !!r->target[0];
    if (action==REMOVE) {
        if (!(flags&REMOVABLE) || flags&(OFFLINE|SYSTEM|PART)) return 0;
        int count=mounted_children(&r->device);
        return count>=0 && (!(flags&BUSY) || count>0);
    }
    if (flags & (OFFLINE|BUSY) || r->target[0]) return 0;
    if (action==SCAN) return !(flags & PART);
    if (destructive(action)) {
        const device_t *d=&r->device, *drive=physical(d);
        if (!drive || (drive->flags&(OFFLINE|BUSY|SYSTEM)) ||
            !(drive->flags&REMOVABLE) || !(flags&BARRIER) || (flags&SYSTEM) ||
            drive->sector!=512 || d->sector!=512) return 0;
        if (action==CREATE) return !(flags&(PART|CONTAINER));
        if (!(flags&PART) || (flags&CONTAINER)) return 0;
        for (int i=0;i<ui.count;i++) {
            const device_t *other=&ui.rows[i].device;
            if ((other->flags&PART) && !strcmp(other->drive,d->drive) && other!=d)
                return 0;
        }
        return 1;
    }
    return !(flags & (CONTAINER|SYSTEM)) && r->device.sector==512 &&
           (action==READ_ONLY || action==CHECK ||
            ((action==WRITE || (action==RECOVER && ui.pending)) && (flags&BARRIER)));
}

static int attach(const device_t *d, int write)
{
    char target[64];
    snprintf(target,sizeof(target),"/mnt/%s",d->name);
    if (mkdir("/mnt",0755) && errno!=EEXIST) return -1;
    /* Don't leave a writable fallback directory on the boot disk. */
    if (mkdir(target,0555) && errno!=EEXIST) return -1;
    struct stat st;
    if (lstat(target,&st) || !S_ISDIR(st.st_mode) || st.st_uid || (st.st_mode & 0222)) {
        errno=EACCES;
        return -1;
    }
    struct { uint64_t generation; uint32_t uid, publish; } opt={d->generation,ui.owner,1};
    unsigned long flags=14 | !write;
    /* Probe after claiming the exact device, not via a series of raw reads
     * that could race hotplug. Do not retry a rejected journal as ext2. */
    return syscall(SYS_mount,d->name,target,"auto",flags,&opt);
}

typedef struct { int fd; uint64_t generation; } claim_t;

static int layout_transfer(void *ctx, uint64_t lba, uint32_t count, void *buf, int write)
{
    claim_t *claim=ctx;
    struct { uint64_t generation, lba, buf; uint32_t count, write; } req={
        claim->generation,lba,(uintptr_t)buf,count,count ? write : 1
    };
    return syscall(MEDIA,LAYOUT_IO,&req,claim->fd);
}

static const char *edit_layout(const device_t *selected, int action)
{
    const device_t *drive=physical(selected);
    if (!drive || strcmp(ui.verify,selected->name)) return "Device not confirmed.";
    uint8_t ids[32];
    if (action!=DELETE_PART && getrandom(ids,sizeof(ids),0)!=sizeof(ids))
        return "Could not generate a new disk identifier.";
    claim_t claim={.generation=drive->generation};
    claim.fd=syscall(MEDIA,CLAIM_LAYOUT,selected->name,selected->generation);
    if (claim.fd<0) return "Drive busy or changed. Refresh and try again.";
    layout_disk_t disk={.io=layout_transfer,.ctx=&claim,.sectors=drive->blocks};
    const char *error;
    if (action==CREATE) error=layout_create(&disk,ids);
    else if (action==DELETE_PART) error=layout_delete(&disk,selected->start,selected->blocks);
    else {
        uint32_t serial;
        memcpy(&serial,ids,sizeof(serial));
        error=layout_format(&disk,selected->start,selected->blocks,serial);
    }
    /* A touched drive is rescanned under the claim before close returns. */
    if (close(claim.fd) && !error) error="Close failed. Check the disk before use.";
    return error;
}

static void report_busy(const device_t *d)
{
    char name[32];
    snprintf(name,sizeof(name),"usb-busy:%s",d->name);
    lumen_invoke(ui.window->fd,name);
}

/* Confirmation covers only the selected drive's displayed generations.
 * A new mount racing the final operation is still rejected by the kernel. */
static int eject(const device_t *drive)
{
    int detached=0;
    for (int i=0;i<ui.count;++i) {
        const row_t *r=&ui.rows[i];
        if (!r->target[0] || strcmp(r->device.drive,drive->name)) continue;
        if (syscall(SYS_umount2,r->target,r->device.generation<<8)) {
            int err=errno;
            if (err==EBUSY) report_busy(&r->device);
            char msg[100];
            snprintf(msg,sizeof(msg),"%.15s %s. %d unmounted. Do not unplug.",r->device.name,
                     err==EBUSY?"busy":"failed",detached);
            refresh();
            note(msg,1);
            return -1;
        }
        detached++;
    }
    return 0;
}

static void perform(int action)
{
    row_t *r=&ui.rows[ui.selected];
    if (!ui.count || !allowed(r,action) || install_admin_ready(ADMIN_DISKS_TARGET)!=1) {
        note("Disk access changed. Refresh and try again.",1);
        return;
    }
    device_t d=r->device;
    int offline=d.flags & OFFLINE;
    if (destructive(action)) {
        const char *error=edit_layout(&d,action);
        dprintf(2,"[DISKS] layout=%d device=%s result=%d\n",action,d.name,error?-1:0);
        refresh();
        note(error ? error : action==CREATE ? "Partition created. Select it to format as FAT32." :
             action==FORMAT ? "FAT32 format complete. Select the partition to mount." :
             "Partition deleted. The drive has an empty GPT.",error!=NULL);
        return;
    }
    long rc;
    if (action==CHECK || action==RECOVER) {
        static const char *types[]={"ext2","FAT32","ext3","ext4","exFAT"};
        ui.pending=0;
        ui.page=TOOLS;
        rc=syscall(MEDIA,action==CHECK ? PROBE : REPLAY,d.name,d.generation);
        if (rc>=0 && action==RECOVER) rc=syscall(MEDIA,PROBE,d.name,d.generation);
        int err=errno;
        dprintf(2,"[DISKS] check=%s device=%s result=%ld error=%d\n",
                action==CHECK?"probe":"replay",d.name,rc,rc<0?err:0);
        if (rc>=0 && (size_t)rc<sizeof(types)/sizeof(*types)) {
            char line[120];
            snprintf(line,sizeof(line),"%s%s metadata check passed. Still unmounted.",
                     action==RECOVER?"Journal replayed. ":"",types[rc]);
            note(line,0);
        } else if (rc<0 && err==EUCLEAN && action==CHECK) {
            ui.pending=1;
            ui.form.focus=RECOVER;
            note("Pending journal. Back up the disk before replay.",1);
        } else if (rc<0 && err==EBUSY) note("Disk busy or changed. Refresh devices.",1);
        else note("Check failed or unsupported layout. Inspect a copy offline.",1);
        return;
    } else if (action==DETACH)
        rc=syscall(SYS_umount2,r->target,(d.generation<<8) | (offline ? 128 : 0));
    else if (action==SCAN || action==REMOVE) {
        if (action==REMOVE && eject(&d)) return;
        rc=syscall(MEDIA,action==SCAN ? RESCAN : EJECT,d.name,d.generation);
    }
    else rc=attach(&d,action==WRITE);
    int err=errno;
    dprintf(2,"[DISKS] action=%d device=%s result=%ld error=%d\n",action,d.name,rc,rc<0?err:0);
    refresh();
    if (rc<0) {
        if (err==EBUSY) {
            note("In use. Close open files and players, then retry.",1);
            if (action==DETACH) report_busy(&d);
        }
        else if (err==EUCLEAN) note("Pending journal. Open Tools to check and recover.",1);
        else if (err==EIO) note("I/O or filesystem error. Do not unplug. Check offline.",1);
        else if (err==EROFS) note("Writes unavailable. Try a read-only mount.",1);
        else if (err==ENODEV || err==EINVAL || err==EOPNOTSUPP)
            note("Unsupported features or changed media. Check offline.",1);
        else note("Operation denied. Refresh and check permissions.",1);
    } else if (action==REMOVE) note("Ejected. You can disconnect this drive.",0);
    else if (action==SCAN) note(rc ? "Partition list updated." : "No supported GPT partitions.",0);
    else if (action==DETACH) note(offline ? "Forgot disconnected volume. Check it before reuse." :
                                            "Unmounted. Eject removable drives before unplugging.",0);
    else note("Mounted. Choose Volumes in Files to browse.",0);
}

static void activate(int id)
{
    if (!ui.authorized) {
        if (id!=ENTER && id!=PASSWORD) return;
        if (!ui.password[0] || ui.overflow) { note("Enter a complete administrator password.",1); return; }
        int fd=ui.window->fd;
        lumen_window_destroy(ui.window);
        close(fd);
        char *args[]={"disk-utility",ui.request[0]?ui.request:NULL,NULL}, **av=args;
        int argc=ui.request[0]?2:1;
        install_admin_enter(ADMIN_DISKS_TARGET,&argc,&av,ui.password);
        wipe();
        _exit(1);
    }
    if (ui.confirm) {
        int action=ui.confirm;
        if (id==VERIFY || (id==CONFIRM && destructive(action) &&
            strcmp(ui.verify,ui.rows[ui.selected].device.name))) return;
        ui.confirm=0;
        ui.form.focus=ui.page;
        if (id==CONFIRM) perform(action);
        ui.verify[0]=0;
        return;
    }
    if (id==REFRESH) { refresh(); return; }
    if (id>=ROW && id<ROW+ui.count) {
        ui.form.focus=id;
        ui.selected=id-ROW;
        ui.first=ui.selected/VISIBLE*VISIBLE;
        ui.page=OVERVIEW;
        ui.pending=0;
        note("",0);
        return;
    }
    if (ui.count && (id==OVERVIEW || id==HEALTH || id==TOOLS)) {
        ui.page=ui.form.focus=id;
        note("",0);
        if (id==HEALTH) {
            read_health(&ui.rows[ui.selected].device);
            dprintf(2,"[DISKS] health=%d device=%s\n",ui.health.valid,ui.rows[ui.selected].device.name);
        }
        return;
    }
    if (!ui.count || !allowed(&ui.rows[ui.selected],id)) return;
    if (id==WRITE || id==REMOVE || id==RECOVER || destructive(id) ||
        (id==DETACH && (ui.rows[ui.selected].device.flags&OFFLINE))) {
        ui.confirm=id;
        ui.verify[0]=0;
        ui.form.focus=destructive(id)?VERIFY:CANCEL;
        note("",0);
    } else perform(id);
}

static void text(int x,int y,int w,int size,const char *s,uint32_t color)
{
    glyph_ui_text(&ui.form,(glyph_rect_t){x,y,w,size+10},size,GLYPH_LEFT,s,color);
}

static void button(int id,int x,int y,int w,const char *s,int role,int enabled)
{
    glyph_ui_button(&ui.form,id,(glyph_rect_t){x,y,w,38},role,enabled?0:GLYPH_DISABLED,
                    s,16,GLYPH_NONE);
}

static void capacity(char *out,size_t cap,uint64_t kb)
{
    const char *units[]={"KiB","MiB","GiB","TiB","PiB"};
    unsigned i=0, decimal=0;
    while (kb>=1024 && i<4) { decimal=kb%1024*10/1024; kb/=1024; i++; }
    snprintf(out,cap,"%llu.%u %s",(unsigned long long)kb,decimal,units[i]);
}

static void health_panel(const device_t *d, int y)
{
    glyph_ui_t *u=&ui.form;
    glyph_colors_t p=u->colors;
    health_t h=ui.health;
    char line[100];
    glyph_ui_box(u,(glyph_rect_t){X,y,BODY,248},14,p.raised);
    glyph_ui_symbol(u,(glyph_rect_t){X+20,y+19,28,28},
                    !h.valid?GLYPH_INFO:h.warning?GLYPH_WARNING:GLYPH_CHECK,
                    h.warning?p.error:p.accent);
    text(X+60,y+16,BODY-80,21,!h.valid?"Health data unavailable":
         h.warning?"NVMe warning":"No NVMe warning",h.warning?p.error:p.ink);
    if (!h.valid) {
        text(X+20,y+78,BODY-40,16,"This drive has no supported SMART report.",p.muted);
        text(X+20,y+112,BODY-40,16,"Missing telemetry does not mean a drive is healthy.",p.muted);
        return;
    }
    snprintf(line,sizeof(line),"%s   ·   %d °C   ·   %u%% spare",d->drive,h.temperature,h.spare);
    text(X+20,y+59,BODY-40,17,line,p.ink);
    snprintf(line,sizeof(line),"Estimated endurance used   %u%%",h.used);
    text(X+20,y+105,BODY-40,16,line,p.muted);
    glyph_ui_progress(u,(glyph_rect_t){X+20,y+140,BODY-40,8},h.used>100?100:(int)h.used);
    snprintf(line,sizeof(line),"%llu hours powered on   ·   %llu power cycles",h.hours,h.cycles);
    text(X+20,y+175,BODY-40,16,line,p.ink);
    text(X+20,y+209,BODY-40,14,"Controller report, not a filesystem check.",p.muted);
}

static void tools_panel(const row_t *r, int y)
{
    glyph_ui_t *u=&ui.form;
    glyph_colors_t p=u->colors;
    unsigned flags=r->device.flags;
    glyph_ui_box(u,(glyph_rect_t){X,y,BODY,120},14,p.raised);
    text(X+16,y+9,BODY-32,18,"Filesystem metadata",p.ink);
    text(X+16,y+36,BODY-32,15,r->target[0]?"Unmount before checking or recovering.":
         "Checks mount metadata, not every file. Does not mount.",p.muted);
    button(CHECK,X+16,y+70,220,"Check volume",GLYPH_NEUTRAL,allowed(r,CHECK));
    button(RECOVER,X+248,y+70,BODY-264,"Replay journal…",GLYPH_NEUTRAL,allowed(r,RECOVER));
    y+=134;
    glyph_ui_box(u,(glyph_rect_t){X,y,BODY,130},14,p.raised);
    text(X+16,y+11,BODY-32,18,"Removable storage",p.ink);
    text(X+16,y+41,BODY-32,15,!(flags&REMOVABLE)?"Fixed disks cannot be repartitioned here.":
         flags&PART?"For single-partition drives created here. Not a secure erase.":
         "One partition on a blank drive (34 MiB to 2 TiB).",p.muted);
    if (flags&PART) {
        button(FORMAT,X+16,y+78,220,"Format as FAT32…",GLYPH_NEUTRAL,allowed(r,FORMAT));
        button(DELETE_PART,X+248,y+78,BODY-264,"Delete partition…",GLYPH_NEUTRAL,allowed(r,DELETE_PART));
    } else button(CREATE,X+16,y+78,BODY-32,"Create data partition…",GLYPH_NEUTRAL,allowed(r,CREATE));
}

static void confirmation(const device_t *d)
{
    glyph_ui_t *u=&ui.form;
    glyph_colors_t p=u->colors;
    int a=ui.confirm, erase=destructive(a);
    const char *label=a==CREATE?"Create partition":a==FORMAT?"Format as FAT32":
                      a==DELETE_PART?"Delete partition":a==DETACH?"Forget volume":
                      a==WRITE?"Mount writable":a==RECOVER?"Replay journal":"Eject drive";
    char line[120];
    snprintf(line,sizeof(line),"%s?",label);
    glyph_ui_symbol(u,(glyph_rect_t){X,120,27,30},GLYPH_WARNING,erase?p.error:p.accent);
    text(X+38,117,BODY-38,23,line,p.ink);
    text(X,169,BODY,16,a==CREATE?"Writes a new partition map on this drive.":
         a==FORMAT?"All files on this partition will be lost.":
         a==DELETE_PART?"Files on this partition will no longer be accessible.":
         a==DETACH?"Unflushed changes will be lost. Check the disk offline.":
         a==WRITE?"Files and Editor can modify files your account owns.":
         a==RECOVER?"Applies pending ext3 or ext4 changes to disk.":
         "Wait for confirmation before disconnecting.",p.ink);
    if (erase) {
        text(X,200,BODY,16,"Back up your data first. This cannot be undone.",p.error);
        snprintf(line,sizeof(line),"Type %s to confirm",d->name);
        text(X,251,BODY,17,line,p.ink);
        glyph_ui_field(u,VERIFY,(glyph_rect_t){X,286,BODY,44},0,ui.verify,
                       "Device name",GLYPH_DISK);
    } else if (a==REMOVE && mounted_children(d)>0) {
        int count=mounted_children(d);
        snprintf(line,sizeof(line),"Disk Utility will unmount %d volume%s on %s.",count,count==1?"":"s",d->name);
        text(X,208,BODY,16,line,p.ink);
        text(X,244,BODY,16,"If a volume is busy, stop and leave the drive connected.",p.muted);
    } else if (a==WRITE || a==RECOVER)
        text(X,208,BODY,16,a==WRITE?"Mounting can replay a pending ext3 or ext4 journal.":
             "Back up the disk first. The volume will stay unmounted.",p.muted);
    int y=u->height<HEIGHT ? 350 : 371;
    button(CANCEL,X,y,136,"Cancel",GLYPH_NEUTRAL,1);
    button(CONFIRM,X+BODY-207,y,207,label,erase||a==DETACH?GLYPH_DANGER:GLYPH_PRIMARY,
           !erase || !strcmp(ui.verify,d->name));
}

static void render(void)
{
    glyph_ui_t *u=&ui.form;
    glyph_ui_begin_glass(u,&ui.surface,WIDTH);
    glyph_colors_t p=u->colors;
    glyph_ui_box(u,(glyph_rect_t){0,0,WIDTH,u->height},0,p.canvas);
    glyph_ui_box(u,(glyph_rect_t){0,0,218,u->height},0,p.rail);
    glyph_ui_symbol(u,(glyph_rect_t){20,22,26,30},GLYPH_DISK,p.accent);
    text(55,20,154,23,"Disk Utility",p.ink);
    if (!ui.authorized) {
        glyph_ui_symbol(u,(glyph_rect_t){64,164,90,90},GLYPH_LOCK,p.accent);
        text(X,68,BODY,30,"Manage storage",p.ink);
        text(X,119,BODY,17,"Authorize disk checks, mounts and USB formatting.",p.muted);
        text(X,154,BODY,16,"Files receives no raw disk access.",p.muted);
        text(X,211,BODY,16,"Administrator password",p.ink);
        glyph_ui_field(u,PASSWORD,(glyph_rect_t){X,245,BODY,44},
                       GLYPH_SECRET|(ui.error?GLYPH_INVALID:0),
                       ui.password,"Enter password",GLYPH_LOCK);
        text(X,294,BODY,15,ui.message,p.error);
        button(ENTER,X+BODY-144,334,144,"Authorize",GLYPH_PRIMARY,1);
    } else {
        /* At 800×600 the compositor leaves 438 logical rows. Keep the six
         * device slots, refresh control and status line inside the client. */
        int compact=u->height<HEIGHT;
        int step=compact?46:53;
        int top=compact?136:164;
        char line[120], size[32], available[32];
        snprintf(line,sizeof(line),"Devices  %d / %d",ui.count?ui.selected+1:0,ui.count);
        text(20,66,178,15,line,p.muted);
        for (int i=ui.first;i<ui.count && i<ui.first+VISIBLE;i++) {
            device_t *d=&ui.rows[i].device;
            int y=98+step*(i-ui.first), indent=(d->flags&PART)?14:0;
            capacity(size,sizeof(size),d->blocks*d->sector/1024);
            snprintf(line,sizeof(line),"%s  %s",d->name,size);
            glyph_ui_button(u,ROW+i,(glyph_rect_t){12+indent,y,194-indent,step-8},
                            i==ui.selected?GLYPH_TINTED:GLYPH_SUBTLE,
                            ui.confirm?GLYPH_DISABLED:0,line,15,GLYPH_NONE);
        }
        button(REFRESH,16,u->height-(compact?56:62),184,"Refresh devices",GLYPH_NEUTRAL,!ui.confirm);
        if (!ui.count) {
            text(X,120,BODY,28,"No data disks",p.ink);
            text(X,172,BODY,16,"Connect a drive, then refresh devices.",p.muted);
        } else {
            row_t *r=&ui.rows[ui.selected];
            device_t *d=&r->device;
            text(X,compact?8:24,BODY,30,d->name,p.ink);
            capacity(size,sizeof(size),d->blocks*d->sector/1024);
            snprintf(line,sizeof(line),"%s  ·  %s  ·  %u B sectors  ·  ID %llu",size,
                     d->flags&REMOVABLE?"Removable":"Fixed",d->sector,
                     (unsigned long long)d->generation);
            text(X,compact?46:70,BODY,16,line,p.muted);
            if (ui.confirm) confirmation(d);
            else {
                const char *labels[]={"Overview","Health","Tools"};
                for (int i=0;i<3;i++)
                    button(OVERVIEW+i,X+168*i,top-58,160,labels[i],
                           ui.page==OVERVIEW+i?GLYPH_TINTED:GLYPH_SUBTLE,1);
            }
            if (!ui.confirm && ui.page==HEALTH) health_panel(d,top);
            if (!ui.confirm && ui.page==TOOLS) tools_panel(r,top);
            if (!ui.confirm && ui.page==OVERVIEW) {
                glyph_ui_box(u,(glyph_rect_t){X,top,BODY,142},14,p.raised);
                if (r->target[0]) {
                    const char *access=d->flags&OFFLINE?"Disconnected":
                                       !strcmp(r->access,"rw")?"Read and write":"Read only";
                    const char *type=!strcmp(r->type,"fat32")?"FAT32":
                                     !strcmp(r->type,"exfat")?"exFAT":r->type;
                    snprintf(line,sizeof(line),"%s   ·   %s",type,access);
                    text(X+18,top+11,BODY-36,20,line,p.ink);
                    text(X+18,top+46,BODY-36,17,r->target,p.accent);
                    capacity(available,sizeof(available),r->free);
                    snprintf(line,sizeof(line),"%s available  ·  Account %u",available,ui.owner);
                    text(X+18,top+78,BODY-36,16,line,p.muted);
                    if (r->total && r->free<=r->total)
                        glyph_ui_progress(u,(glyph_rect_t){X+18,top+116,BODY-36,7},
                                          (int)((r->total-r->free)*100/r->total));
                } else {
                    const char *state=d->flags&OFFLINE?"Offline":d->flags&SYSTEM?"System partition":
                        d->flags&BUSY?"In use":
                        d->flags&CONTAINER?"Partitioned drive":d->flags&PART?"Data partition":"Not mounted";
                    text(X+18,top+18,BODY-36,22,state,p.ink);
                    text(X+18,top+57,BODY-36,16,d->flags&OFFLINE?"Reconnect and refresh to find new media.":
                         d->flags&SYSTEM?"System partitions are not shared with apps.":
                         d->flags&CONTAINER?"Select a partition to manage its files.":
                         "Mount ext2, ext3, ext4, FAT32 or exFAT data.",p.muted);
                    snprintf(line,sizeof(line),"Drive: %s   ·   %s",d->drive,
                             d->flags&BARRIER?"Cache flush available":"Read-only mounting");
                    text(X+18,top+93,BODY-36,15,line,p.muted);
                }
                if (r->target[0])
                    button(DETACH,X,top+165,BODY,d->flags&OFFLINE?"Forget disconnected volume":"Unmount",
                           GLYPH_PRIMARY,1);
                else {
                    button(READ_ONLY,X,top+165,242,"Mount read-only",GLYPH_PRIMARY,allowed(r,READ_ONLY));
                    button(WRITE,X+254,top+165,BODY-254,"Mount writable…",GLYPH_NEUTRAL,allowed(r,WRITE));
                }
                button(SCAN,X,top+217,242,"Scan partitions",GLYPH_NEUTRAL,allowed(r,SCAN));
                button(REMOVE,X+254,top+217,BODY-254,"Eject…",GLYPH_NEUTRAL,allowed(r,REMOVE));
            }
        }
        text(X,u->height-(compact?34:55),BODY,15,ui.message,ui.error?p.error:p.accent);
    }
    lumen_window_present(ui.window);
}

/* An incoming request selects a drive and a default. It never authorizes
 * an operation or bypasses the normal confirmation controls. */
static int parse_request(const char *arg)
{
    if (strncmp(arg,"usb-eject:usb",13) && strncmp(arg,"usb-mount:usb",13)) return 0;
    if (arg[13]<'0'||arg[13]>'7'||arg[14]!=':'||!arg[15] ||
        strlen(arg)>=sizeof(ui.request)) return 0;
    char *end;
    unsigned long token=strtoul(arg+15,&end,10);
    if (*end || token>UINT32_MAX || !(token&1)) return 0;
    snprintf(ui.request,sizeof(ui.request),"%.14s:%lu",arg,token);
    return !strcmp(ui.request,arg);
}

static void select_usb(void)
{
    if (!ui.request[0]) return;
    unsigned slots[8], slot=ui.request[13]-'0';
    int remove=!strncmp(ui.request,"usb-eject:",10);
    int selected=-1;
    if (!glyph_usb_events(slots) && slots[slot]==strtoul(ui.request+15,NULL,10)) {
        for (int i=0;i<ui.count;i++) {
            const device_t *d=&ui.rows[i].device;
            if (!(d->flags&REMOVABLE) || (d->flags&(OFFLINE|SYSTEM)) ||
                    strlen(d->drive)!=4 || strncmp(d->drive,ui.request+10,4)) continue;
            if (!(d->flags&PART)) selected=i;
            else if (!remove && allowed(&ui.rows[i],READ_ONLY)) { selected=i; break; }
        }
    }
    if (selected<0) { note("USB drive changed. Select it again.",1); return; }
    activate(ROW+selected);
    row_t *r=&ui.rows[selected];
    if (remove) {
        if (allowed(r,REMOVE)) activate(REMOVE);
        else note("Drive in use. Close files, then refresh.",1);
    } else if (allowed(r,READ_ONLY)) {
        ui.form.focus=READ_ONLY;
        note("Choose a mount mode. Scan for partitions if needed.",0);
    } else note("Select a data volume or refresh devices.",0);
    dprintf(2,"[DISKS] USB request %s selected %s\n",remove?"eject":"mount",r->device.name);
}

int main(int argc, char **argv)
{
    int ready=install_admin_ready(ADMIN_DISKS_TARGET);
    int marked=argc>1 && !strcmp(argv[1],ADMIN_READY_MARKER);
    int first=1+marked;
    if (ready<0 || (marked && !ready) || argc>first+1 ||
        (argc==first+1 && !parse_request(argv[first]))) return 1;
    if (ready) {
        char *s=getenv("VOLUME_OWNER"), *end;
        unsigned long id=s ? strtoul(s,&end,10) : 65536;
        if (!s || id>65535 || !*s || *end) return 1;
        ui.owner=id;
    }
    int fd=lumen_connect_retry();
    if (fd<0) return 1;
    ui.window=lumen_window_create_ex(fd,"Disk Utility",WIDTH,HEIGHT,
                                    LUMEN_WIN_FLAG_ADAPTIVE|LUMEN_WIN_FLAG_GLASS);
    if (!ui.window) return 1;
    ui.surface=(surface_t){ui.window->backbuf,ui.window->w,ui.window->h,ui.window->stride};
    font_init();
    ui.authorized=ready;
    ui.form.focus=PASSWORD;
    if (ready) { lumen_window_set_admin(ui.window,1); refresh(); select_usb(); }
    render();
    dprintf(2,"[DISKS] ready=%d\n",ready);
    for (;;) {
        lumen_event_t ev;
        int rc=lumen_wait_event(fd,&ev,-1);
        if (rc<0 || (rc && ev.type==LUMEN_EV_CLOSE_REQUEST)) break;
        if (!rc) continue;
        if (ev.type==LUMEN_EV_THEME) glyph_theme_load();
        else if (ev.type==LUMEN_EV_MOUSE) {
            int id=glyph_ui_pointer(&ui.form,ev.mouse.x,ev.mouse.y,ev.mouse.evtype,ev.mouse.buttons);
            if (id==PASSWORD || id==VERIFY) ui.form.focus=id;
            else if (id) activate(id);
            if (ev.mouse.evtype==LUMEN_MOUSE_WHEEL && !ui.confirm && ui.count) {
                int i=ui.selected+(ev.mouse.scroll>0?-1:1);
                if (i>=0 && i<ui.count) activate(ROW+i);
            }
        } else if (ev.type==LUMEN_EV_KEY && ev.key.pressed) {
            unsigned c=(unsigned char)ev.key.keycode;
            if (c==27) { if (!ui.confirm) break; activate(CANCEL); }
            else if (c=='\t') glyph_ui_cycle(&ui.form,1);
            else if (c=='\r' || c=='\n') activate(ui.form.focus);
            else if (!ready && ui.form.focus==PASSWORD) {
                size_t n=strlen(ui.password);
                if (c==8 || c==127) { if (n) ui.password[n-1]=0; ui.overflow=0; }
                else if (c>=32 && c<127) {
                    if (n+1<sizeof(ui.password)) ui.password[n]=c;
                    else ui.overflow=1;
                }
                note(ui.overflow?"Password too long. Press Backspace to shorten it.":"",ui.overflow);
            } else if (ready && destructive(ui.confirm) && ui.form.focus==VERIFY) {
                size_t n=strlen(ui.verify);
                if (c==8 || c==127) { if (n) ui.verify[n-1]=0; }
                else if (c>=32 && c<127 && n+1<sizeof(ui.verify)) {
                    ui.verify[n]=c;
                    ui.verify[n+1]=0;
                }
            } else if (ready && !ui.confirm) {
                if (c==0xf1 && ui.selected>0) activate(ROW+ui.selected-1);
                if (c==0xf2 && ui.selected+1<ui.count) activate(ROW+ui.selected+1);
                if (c=='r') activate(REFRESH);
                if (c=='m') activate(READ_ONLY);
                if (c=='w') activate(WRITE);
                if (c=='u') activate(DETACH);
                if (c=='e') activate(REMOVE);
                if (c=='s') activate(SCAN);
                if (c=='o') activate(OVERVIEW);
                if (c=='h') activate(HEALTH);
                if (c=='t') activate(TOOLS);
                if (ui.page==TOOLS) {
                    if (c=='c') activate(CHECK);
                    if (c=='j') activate(RECOVER);
                    if (c=='n') activate(CREATE);
                    if (c=='f') activate(FORMAT);
                    if (c=='d') activate(DELETE_PART);
                }
            }
        } else continue;
        render();
    }
    wipe();
    lumen_window_destroy(ui.window);
    close(fd);
    return 0;
}
