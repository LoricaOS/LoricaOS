/* Lumen archive browser and streaming job progress. The --list mode and
 * --quiet jobs work on a plain console without a desktop connection. */
#define _GNU_SOURCE
#include "pack.h"
#include <controls.h>
#include <font.h>
#include <glyph_theme.h>
#include <lumen_client.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <time.h>
#include <unistd.h>

enum { WIDTH=570, HEIGHT=414, FIRST=20, BACK=1, NEXT, EXTRACT, CLOSE, ROWS=7 };
typedef struct { char *name; int folder; int64_t size; } row_t;
static struct {
    lumen_window_t *win;
    glyph_ui_t ui;
    const char *path,*source;
    char message[240];
    row_t rows[4096];
    int count,first,selected,held,x,y,browse,job,closing;
    long last;
} a;
static int listing(const char *name,int folder,int64_t size)
{
    if (!a.browse) return printf("%s%s\n",name,folder?"/":"")<0;
    if (a.count==4096) return 1;
    char *owned=strdup(name);
    if (!owned) return 1;
    a.rows[a.count++]=(row_t){owned,folder,size};
    return 0;
}
static void paint(void)
{
    if (!a.win) return;
    surface_t s={a.win->backbuf,a.win->w,a.win->h,a.win->stride};
    glyph_ui_t *u=&a.ui;
    glyph_ui_begin_glass(u,&s,WIDTH);
    glyph_colors_t p=u->colors;
    draw_fill_rect(&s,0,0,s.w,s.h,p.canvas);
    glyph_ui_symbol(u,(glyph_rect_t){21,24,26,26},GLYPH_DISK,p.accent);
    const char *leaf=strrchr(a.path,'/');
    glyph_ui_heading(u,(glyph_rect_t){58,12,486,48},22,GLYPH_LEFT,leaf?leaf+1:a.path,p.ink);
    if (a.job || !a.browse) {
        glyph_ui_box(u,(glyph_rect_t){20,70,530,94},12,p.recessed);
        glyph_ui_text(u,(glyph_rect_t){34,78,501,76},16,GLYPH_LEFT,a.message,a.job?p.ink:p.error);
        glyph_ui_button(u,CLOSE,(glyph_rect_t){416,178,134,42},GLYPH_NEUTRAL,0,
                        a.job?"Cancel":"Close",17,GLYPH_NONE);
    } else {
        for (int j=0; j<ROWS && j+a.first<a.count; ++j) {
            int i=a.first+j;
            row_t *e=a.rows+i;
            int y=64+j*35;
            glyph_ui_button(u,FIRST+j,(glyph_rect_t){20,y,530,33},a.selected==i?GLYPH_TINTED:GLYPH_SUBTLE,
                            0,"",15,GLYPH_NONE);
            char size[48];
            if (e->folder) strcpy(size,"Folder");
            else snprintf(size,sizeof(size),"%lld B",(long long)e->size);
            glyph_ui_text(u,(glyph_rect_t){32,y,392,33},16,GLYPH_LEFT,e->name,p.ink);
            glyph_ui_text(u,(glyph_rect_t){426,y,112,33},15,GLYPH_RIGHT,size,p.muted);
        }
        glyph_ui_text(u,(glyph_rect_t){22,314,526,28},15,GLYPH_LEFT,a.message,p.muted);
        glyph_ui_button(u,BACK,(glyph_rect_t){20,355,48,40},GLYPH_NEUTRAL,a.first?0:GLYPH_DISABLED,"",16,GLYPH_BACK);
        glyph_ui_button(u,NEXT,(glyph_rect_t){76,355,48,40},GLYPH_NEUTRAL,a.first+ROWS<a.count?0:GLYPH_DISABLED,"",16,GLYPH_NEXT);
        char range[64];
        snprintf(range,sizeof(range),"%d of %d",a.count?a.selected+1:0,a.count);
        glyph_ui_text(u,(glyph_rect_t){139,355,118,40},16,GLYPH_LEFT,range,p.muted);
        glyph_ui_button(u,CLOSE,(glyph_rect_t){250,355,94,40},GLYPH_NEUTRAL,0,"Close",16,GLYPH_NONE);
        glyph_ui_button(u,EXTRACT,(glyph_rect_t){354,355,196,40},GLYPH_PRIMARY,
                        !a.count || a.rows[a.selected].folder ? GLYPH_DISABLED:0,"Save to Downloads",16,GLYPH_NEXT);
    }
    lumen_window_present(a.win);
}

static int progress(const char *member,unsigned count,uint64_t bytes)
{
    if (!a.win) return 0;
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC,&t);
    long ms=t.tv_sec*1000+t.tv_nsec/1000000;
    if (ms-a.last<80) return 0;
    a.last=ms;
    lumen_event_t e;
    int r;
    while ((r=lumen_poll_event(a.win->fd,&e))==1) {
        if (e.type==LUMEN_EV_CLOSE_REQUEST ||
            (e.type==LUMEN_EV_KEY && e.key.pressed && e.key.keycode==27) ||
            (e.type==LUMEN_EV_MOUSE &&
             glyph_ui_pointer(&a.ui,e.mouse.x,e.mouse.y,e.mouse.evtype,e.mouse.buttons)==CLOSE))
            return a.closing=1;
    }
    if (r<0) return a.closing=1;
    snprintf(a.message,sizeof(a.message),"%u files   ·   %llu KiB   ·   %.144s",count,(unsigned long long)bytes/1024,member);
    paint();
    return 0;
}

static void select_row(int i)
{
    if (!a.count) return;
    a.selected=i<0?0:i>=a.count?a.count-1:i;
    if (a.selected<a.first) a.first=a.selected;
    if (a.selected>=a.first+ROWS) a.first=a.selected-ROWS+1;
}

static void save_item(void)
{
    if (!a.count || a.rows[a.selected].folder) return;
    const char *home=getenv("HOME");
    char dest[256];
    if (!home || home[0]!='/' || snprintf(dest,sizeof(dest),"%s/Downloads",home)>=(int)sizeof(dest)) {
        strcpy(a.message,"Downloads folder unavailable");
        return;
    }
    pack_t p={.tick=progress};
    a.job=1;
    if (pack_read(&p,a.source,dest,a.rows[a.selected].name,1))
        snprintf(a.message,sizeof(a.message),"%.230s",p.error);
    else strcpy(a.message,"Saved a copy in Downloads");
    a.job=0;
}

static void interact(void)
{
    while (!a.closing) {
        paint();
        lumen_event_t e;
        if (lumen_wait_event(a.win->fd,&e,-1)<0 || e.type==LUMEN_EV_CLOSE_REQUEST) break;
        int id=0;
        if (e.type==LUMEN_EV_THEME) glyph_theme_load();
        if (e.type==LUMEN_EV_KEY && e.key.pressed) {
            unsigned k=e.key.keycode;
            if (k==27) break;
            if (k=='\r'||k=='\n') id=a.browse?EXTRACT:CLOSE;
            if (k==0xf1 || k==0xf2) select_row(a.selected+(k==0xf1?-1:1));
            if (k==0xf3 || k==0xf4) id=k==0xf3?NEXT:BACK;
        }
        if (e.type==LUMEN_EV_MOUSE) {
            int x=e.mouse.x, y=e.mouse.y;
            int type=e.mouse.evtype;
            id=glyph_ui_pointer(&a.ui,x,y,type,e.mouse.buttons);
            if (e.mouse.scroll) select_row(a.selected-e.mouse.scroll);
            if (type==LUMEN_MOUSE_DOWN && (e.mouse.buttons&1)) {
                int hit=glyph_ui_hit(&a.ui,x,y);
                if (hit>=FIRST && hit<FIRST+ROWS && hit-FIRST+a.first<a.count) {
                    select_row(a.first+hit-FIRST);
                    a.held=1; a.x=x; a.y=y;
                }
            }
            if (type==LUMEN_MOUSE_UP) a.held=0;
            if (a.held && type==LUMEN_MOUSE_MOVE && (abs(x-a.x)>5 || abs(y-a.y)>5)) {
                a.held=a.ui.pressed=0;
                row_t *row=a.rows+a.selected;
                char payload[256];
                if (row->folder) strcpy(a.message,"Select a file to drag out of this archive.");
                else if (strchr(a.source,'\n') ||
                         snprintf(payload,sizeof(payload),"%s\n%s",a.source,row->name)>=(int)sizeof(payload))
                    strcpy(a.message,"Long path. Use Save to Downloads.");
                else if (lumen_drag_start(a.win,LUMEN_DND_EXTRACT,row->name,payload))
                    strcpy(a.message,"Could not start drag.");
            }
        }
        if (id==CLOSE) break;
        if (id==EXTRACT) save_item();
        if (id==NEXT || id==BACK) select_row(a.selected+(id==NEXT?ROWS:-ROWS));
        if (id>=FIRST) select_row(a.first+id-FIRST);
    }
}

int main(int argc,char **argv)
{
    int quiet=argc>1 && !strcmp(argv[1],"--quiet");
    if (quiet) { ++argv; --argc; }
    int create=argc>=5 && !strcmp(argv[1],"--create");
    int list=argc==3 && !strcmp(argv[1],"--list");
    int single=argc==5 && !strcmp(argv[1],"--extract-one");
    int unpack=argc==4 && !strcmp(argv[1],"--extract");
    a.browse=argc==3 && !strcmp(argv[1],"--browse");
    if (!create && !list && !single && !unpack && !a.browse) {
        fputs("archive [--quiet] --create zip|tar.gz OUTPUT PATH...\n"
              "archive --list PATH | --browse PATH | --extract PATH DIR | --extract-one PATH DIR MEMBER\n",stderr);
        return 2;
    }
    a.source=argv[2];
    a.path=(create||single||unpack)?argv[3]:argv[2];
    signal(SIGPIPE,SIG_IGN);
    if (!list && !quiet) {
        int fd=lumen_connect_retry();
        if (fd>=0) {
            font_init();
            a.win=lumen_window_create_ex(fd,"Archive",WIDTH,a.browse?HEIGHT:240,
                        LUMEN_WIN_FLAG_ADAPTIVE|LUMEN_WIN_FLAG_GLASS);
        }
        if (!a.win && a.browse) return 1;
    }
    pack_t p={.tick=progress,.item=(list||a.browse)?listing:NULL};
    a.job=1;
    int rc=create ? pack_write(&p,argv[2],a.path,argv+4) :
           pack_read(&p,a.source,(list||a.browse)?NULL:a.path,single?argv[4]:NULL,single);
    a.job=0;
    if (rc) {
        dprintf(2,"[ARCHIVE] error %s\n",p.error);
        snprintf(a.message,sizeof(a.message),"%.232s",p.error);
    } else if (a.browse) {
        dprintf(2,"[ARCHIVE] browsing items=%d path=%s\n",a.count,a.path);
        strcpy(a.message,a.count?"Drag a file to Files or press Enter for Downloads.":"Empty archive");
    } else if (!list) {
        dprintf(2,"[ARCHIVE] complete files=%u bytes=%llu path=%s\n",p.files,(unsigned long long)p.done,a.path);
        if (a.win && a.path[0]=='/') lumen_activity(a.win,LUMEN_FINISHED,a.path,p.files,p.done);
    }
    if (a.win) {
        if (rc || a.browse) interact();
        lumen_window_destroy(a.win);
    }
    for (int i=0;i<a.count;i++) free(a.rows[i].name);
    return rc ? 1 : 0;
}
