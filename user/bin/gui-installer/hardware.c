/* Optional live tests. All observations are local to Setup. No partition
 * reads, no network traffic, and no record of the user's keystrokes. */
#define _GNU_SOURCE
#include "hardware.h"
#include "music.h"
#include "libinstall.h"
#include "../../lib/netcfg.h"
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

enum { DISPLAY_ROW, GPU_ROW, NETWORK_ROW, STORAGE_ROW, POWER_ROW, SOUND_ROW, ROW_COUNT };
enum { UNKNOWN, LIMITED, READY };
static const char *names[]={"Display","Graphics","Network","Storage","Power","Audio"};
static const char *hw_levels[]={"Unknown","Limited","Detected"};
static struct {
    char value[ROW_COUNT][96], status[92], route[24], key[32];
    int level[ROW_COUNT], enabled, sample, changed;
    int px,py,seen,clicks,keys,scroll;
} hw;

static int property(const char *path,const char *key,char *dst,size_t size)
{
    FILE *f=fopen(path,"r");
    if (!f) return 0;
    int found=0;
    char line[160];
    while (fgets(line,sizeof(line),f)) {
        if (strncmp(line,key,strlen(key)) || line[strlen(key)]!=' ') continue;
        char *p=line+strlen(key)+1;
        p[strcspn(p,"\r\n")]=0;
        snprintf(dst,size,"%s",p);
        found=1;
        break;
    }
    fclose(f);
    return found;
}

/* The block list may expose whole drives and sibling GPT entries. Aegis
 * numbers OS partitions with pN and ordinary data partitions with dN. */
static int physical_drive(const char *name)
{
    if (!*name || !strncmp(name,"ramdisk",7) || !strcmp(name,"cryptroot")) return 0;
    size_t n=strlen(name),i=n;
    while (i && name[i-1]>='0' && name[i-1]<='9') --i;
    return !(i<n && i>=2 && (name[i-1]=='p' || name[i-1]=='d') &&
             name[i-2]>='0' && name[i-2]<='9');
}

static void refresh_hardware(void)
{
    char backend[32]="",width[20]="?",height[20]="?",copy[24]="";
    int ok=property("/proc/display","backend",backend,sizeof(backend)) &&
           property("/proc/display","width",width,sizeof(width)) &&
           property("/proc/display","height",height,sizeof(height));
    hw.level[DISPLAY_ROW]=ok?READY:UNKNOWN;
    snprintf(hw.value[DISPLAY_ROW],96,"%s × %s   ·   %s",width,height,backend);
    int accel=property("/proc/nvidia","copy_engine",copy,sizeof(copy)) && !strcmp(copy,"active");
    hw.level[GPU_ROW]=accel?READY:LIMITED;
    snprintf(hw.value[GPU_ROW],96,"%s",accel?"NVIDIA copy engine active":"Software desktop   ·   GPU copy unconfirmed");
    netcfg_adapter_t a;
    hw.level[NETWORK_ROW]=UNKNOWN;
    strcpy(hw.value[NETWORK_ROW],"No adapter reported");
    if (!netcfg_adapter(0,&a)) {
        hw.level[NETWORK_ROW]=a.info.ip && a.info.link==NET_LINK_UP ? READY : LIMITED;
        snprintf(hw.value[NETWORK_ROW],96,"%s   ·   %s   ·   %s",a.wireless?"Wireless":"Ethernet",
                 a.info.link==NET_LINK_UP?"Link up":a.info.link==NET_LINK_DOWN?"Link down":"Link unknown",
                 a.info.ip?"IPv4 assigned":"No address");
    }
    install_blkdev_t dev[INSTALL_MAX_DEVICES];
    int n=install_list_blkdevs(dev,INSTALL_MAX_DEVICES), drives=0;
    for (int i=0;i<n && i<INSTALL_MAX_DEVICES;i++) {
        dev[i].name[sizeof(dev[i].name)-1]=0;
        drives+=physical_drive(dev[i].name);
    }
    hw.level[STORAGE_ROW]=drives?READY:n<0?UNKNOWN:LIMITED;
    snprintf(hw.value[STORAGE_ROW],96,"%d drive%s   ·   No writes performed",drives,drives==1?"":"s");
    struct { int cpu,max; unsigned char present,percent,charging,ac,pad[4]; } b={0};
    hw.level[POWER_ROW]=UNKNOWN;
    strcpy(hw.value[POWER_ROW],"No battery reading");
    if (!syscall(506,(long)&b,0,0,0) && b.present && b.percent<=100) {
        hw.level[POWER_ROW]=READY;
        snprintf(hw.value[POWER_ROW],96,"Battery %u%%   ·   %s",b.percent,
                 b.charging?"Charging":b.ac?"Plugged in":"Discharging");
    }
    FILE *f=fopen("/proc/hda","r");
    char line[144],route[24]="";
    hw.level[SOUND_ROW]=UNKNOWN;
    strcpy(hw.value[SOUND_ROW],"No HDA playback route");
    if (f && fgets(line,sizeof(line),f) && !strncmp(line,"codec ",6) &&
        fgets(line,sizeof(line),f) && sscanf(line,"%23s",route)==1) {
        if (*hw.route && strcmp(route,hw.route)) hw.changed=1;
        strcpy(hw.route,route);
        int stalled=fgets(line,sizeof(line),f) && !strncmp(line,"stalled",7);
        hw.level[SOUND_ROW]=stalled?LIMITED:READY;
        snprintf(hw.value[SOUND_ROW],96,"%s   ·   %s",route,stalled?"Playback stalled":
                 hw.changed?"Output switch detected":"Plug in headphones, then Refresh");
    }
    if (f) fclose(f);
    dprintf(2,"[HARDWARE] display=%d network=%d drives=%d audio=%d\n",
            hw.level[DISPLAY_ROW],hw.level[NETWORK_ROW],drives,hw.level[SOUND_ROW]);
}

static void report(FILE *f)
{
    fputs("LoricaOS live hardware check\n",f);
    for (int i=0;i<ROW_COUNT;++i)
        fprintf(f,"%s   %s   %s\n",names[i],hw_levels[hw.level[i]],hw.value[i]);
    fprintf(f,"Keyboard   %d key events\nPointer   %s   %d clicks   %s\n",hw.keys,
            hw.seen?"Moved":"Untested",hw.clicks,hw.scroll?"Scrolled":"No scroll events");
    fprintf(f,"Headphone route change   %s\n",hw.changed?"Observed":"Unconfirmed");
    fputs("Detection alone cannot confirm audible sound or internet access.\n",f);
}

static void export_report(void)
{
    char path[48]; /* 14-byte prefix, up to 20 timestamp digits and -NN.txt */
    int fd=-1;
    for (int i=0;i<100 && fd<0;++i) {
        snprintf(path,sizeof(path),"/tmp/hardware-%lu-%02d.txt",(unsigned long)time(NULL),i);
        fd=open(path,O_CREAT|O_EXCL|O_WRONLY|O_CLOEXEC,0644);
        if (fd<0 && errno!=EEXIST) break;
    }
    FILE *f=fd<0?NULL:fdopen(fd,"w");
    if (f) {
        report(f);
        int ok=!ferror(f) && !fflush(f) && !fsync(fd);
        if (!fclose(f) && ok) {
            snprintf(hw.status,sizeof(hw.status),"Saved %s   ·   Copy it before restart",path);
            dprintf(2,"[HARDWARE] saved %s\n",path);
            return;
        }
        unlink(path);
    } else if (fd>=0) { close(fd); unlink(path); }
    strcpy(hw.status,"Could not save report in /tmp");
}

void hardware_enter(void)
{
    memset(&hw,0,sizeof(hw));
    hw.enabled=installer_music_state()>0;
    if (hw.enabled) installer_music_toggle();
    hw.sample=installer_music_test();
    refresh_hardware();
    strcpy(hw.status,"Try a key, move or scroll. Listen for a tone on each side.");
}

void hardware_leave(void)
{
    if (hw.enabled && installer_music_state()==0) installer_music_toggle();
}

int hardware_tick(void)
{
    int test=installer_music_test();
    if (test==hw.sample) return 0;
    hw.sample=test;
    if (test<0) strcpy(hw.status,"Test failed. Check the audio device.");
    else if (test>2) snprintf(hw.status,sizeof(hw.status),"%s tone sent. Check that only that side played.",
                              test==3?"Left":"Right");
    return 1;
}

int hardware_action(int control)
{
    if (control==HW_CLOSE) return 1;
    if (control==HW_REFRESH) {
        refresh_hardware();
        strcpy(hw.status,"Readings refreshed. The display and audio checks are local.");
    } else if (control==HW_EXPORT) export_report();
    else if (control==HW_LEFT || control==HW_RIGHT) {
        int channel=control==HW_LEFT?1:2;
        if (hw.level[SOUND_ROW]==READY && installer_music_channel(channel)) {
            hw.sample=channel;
            strcpy(hw.status,channel==1?"Playing left…":"Playing right…");
            dprintf(2,"[HARDWARE] audio test %d\n",channel);
        } else strcpy(hw.status,"Playback unavailable or another test is running.");
    }
    return 0;
}

void hardware_input(glyph_ui_t *u,const lumen_event_t *ev,int x,int y)
{
    if (ev->type==LUMEN_EV_KEY) {
        hw.keys++;
        unsigned k=(unsigned char)ev->key.keycode;
        if (k>=33 && k<=126) snprintf(hw.key,sizeof(hw.key),"%c",k);
        else snprintf(hw.key,sizeof(hw.key),"Key %u",k);
        return;
    }
    hw.seen|=ev->mouse.evtype==LUMEN_MOUSE_MOVE;
    hw.clicks+=ev->mouse.evtype==LUMEN_MOUSE_DOWN;
    hw.scroll|=ev->mouse.evtype==LUMEN_MOUSE_WHEEL;
    hw.px=(ev->mouse.x-x)*760/u->surface->w;
    hw.py=(ev->mouse.y-y)*436/u->surface->h;
}

void hardware_view(glyph_ui_t *u)
{
    glyph_colors_t p=u->colors;
    glyph_ui_box(u,(glyph_rect_t){0,0,760,436},20,p.canvas);
    glyph_ui_heading(u,(glyph_rect_t){22,12,450,35},25,GLYPH_LEFT,"Hardware check",p.ink);
    glyph_ui_button(u,HW_CLOSE,(glyph_rect_t){606,10,132,35},GLYPH_SUBTLE,0,"Back   Esc",16,GLYPH_BACK);
    for (int i=0;i<ROW_COUNT;++i) {
        int y=53+i*33,level=hw.level[i];
        glyph_ui_box(u,(glyph_rect_t){20,y,720,31},6,i%2?p.canvas:p.raised);
        glyph_ui_text(u,(glyph_rect_t){32,y,103,31},16,GLYPH_LEFT,names[i],p.ink);
        glyph_ui_heading(u,(glyph_rect_t){141,y,102,31},15,GLYPH_LEFT,hw_levels[level],
                         level==READY?p.accent:level==LIMITED?p.ink:p.muted);
        glyph_ui_text(u,(glyph_rect_t){251,y,472,31},15,GLYPH_LEFT,hw.value[i],p.muted);
    }
    glyph_ui_box(u,(glyph_rect_t){20,259,720,60},11,p.raised);
    char input[108];
    snprintf(input,sizeof(input),"Keyboard    %s    ·    %d events",hw.keys?hw.key:"Try a key",hw.keys);
    glyph_ui_text(u,(glyph_rect_t){32,270,306,35},16,GLYPH_LEFT,input,p.ink);
    snprintf(input,sizeof(input),"Pointer   %d, %d   ·   %d clicks%s",hw.px,hw.py,hw.clicks,
             hw.scroll?"   ·   Scroll":"");
    glyph_ui_text(u,(glyph_rect_t){346,270,375,35},16,GLYPH_LEFT,input,p.ink);
    glyph_ui_text(u,(glyph_rect_t){24,323,712,34},16,GLYPH_LEFT,hw.status,p.muted);
    int disabled=hw.level[SOUND_ROW]!=READY || installer_music_state()<0 ||
                 hw.sample==1 || hw.sample==2;
    glyph_ui_button(u,HW_LEFT,(glyph_rect_t){20,372,151,42},GLYPH_NEUTRAL,
                    disabled?GLYPH_DISABLED:0,"Left   L",16,GLYPH_SPEAKER);
    glyph_ui_button(u,HW_RIGHT,(glyph_rect_t){182,372,151,42},GLYPH_NEUTRAL,
                    disabled?GLYPH_DISABLED:0,"Right   R",16,GLYPH_SPEAKER);
    glyph_ui_button(u,HW_REFRESH,(glyph_rect_t){362,372,160,42},GLYPH_NEUTRAL,0,"Refresh   F",16,GLYPH_REFRESH);
    glyph_ui_button(u,HW_EXPORT,(glyph_rect_t){532,372,208,42},GLYPH_PRIMARY,0,"Save report   S",16,GLYPH_DISK);
}
