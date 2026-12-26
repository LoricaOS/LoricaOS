/* IPv4 preferences for a selected interface. Only the fixed-target child
 * can write the saved profile. The editor has neither INSTALL nor NET_ADMIN. */
#define _GNU_SOURCE
#include "admin_targets.h"
#include "install_elevate.h"
#include "../../lib/netcfg.h"
#include "../../lib/network_profile.h"
#include <controls.h>
#include <font.h>
#include <lumen_client.h>
#include <arpa/inet.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>

enum { WIDTH=684, HEIGHT=432, PAD=26, BODY=WIDTH-2*PAD };
enum { AUTO=1, MANUAL, OFF, ADDRESS, PREFIX, GATEWAY, DNS, RESET, APPLY,
       PASSWORD, CANCEL, CONFIRM, RETRY, NEXT_ADAPTER };
static const char *const modes[]={"Automatic", "Manual", "Off"};
static struct {
    lumen_window_t *window;
    surface_t surface;
    glyph_ui_t ui;
    netcfg_info_t live;
    unsigned index, count;
    int wireless;
    network_profile_t saved;
    int available, mode, confirming, overflow, error;
    char address[16], prefix[3], gateway[16], dns[16], password[127];
    const char *message;
    pid_t writer;
} app;

static void notice(const char *s,int error)
{
    app.message=s;
    app.error=error;
}

static void wipe(void)
{
    volatile char *p=app.password;
    for (size_t i=0;i<sizeof app.password;i++) p[i]=0;
    app.overflow=0;
}

static void ipv4(char out[16],uint32_t value)
{
    if (!value || !inet_ntop(AF_INET,&value,out,16)) out[0]=0;
}

static int read_adapter(netcfg_info_t *info)
{
    netcfg_adapter_t row;
    if (netcfg_adapter(app.index,&row)) return 0;
    if (!app.index) app.index=row.index ? row.index : 1;
    app.wireless=row.wireless;
    *info=row.info;
    return memcmp(info->mac,(uint8_t[6]){0},6) &&
           !(info->mac[0]&1);
}

/* Leave drafts alone when the daemon applies a change. Never retarget
 * an open review to a different adapter. */
static int update_live(void)
{
    netcfg_info_t now;
    if (!app.available) return 0;
    if (!read_adapter(&now) || memcmp(now.mac,app.live.mac,6)) {
        wipe();
        app.confirming=app.available=0;
        app.ui.focus=RETRY;
        app.ui.pressed=0;
        notice("Adapter changed. Reload before editing.",1);
        return 1;
    }
    if (now.ip==app.live.ip && now.link==app.live.link) return 0;
    app.live=now;
    return 1;
}

static void load(void)
{
    app.available=read_adapter(&app.live);
    app.ui.focus=RETRY;
    if (!app.available) {
        notice("Check the adapter or join Wi-Fi, then try again.",1);
        return;
    }
    netcfg_adapter_t other;
    app.count=1;
    while (app.count<NETCFG_MAX && !netcfg_adapter(app.count+1,&other)) ++app.count;
    int failed=network_profile_load_for(app.live.mac,app.wireless,&app.saved);
    if (failed) app.saved=(network_profile_t){.mode=PROFILE_DHCP};
    app.mode=app.saved.mode;
    app.ui.focus=AUTO+app.mode;
    ipv4(app.address,app.saved.ip);
    ipv4(app.gateway,app.saved.gateway);
    ipv4(app.dns,app.saved.dns);
    if (app.saved.mask)
        snprintf(app.prefix,sizeof app.prefix,"%d",__builtin_popcount(app.saved.mask));
    else strcpy(app.prefix,"24");
    notice(failed ? "Cannot read saved settings. Saving will replace them." : NULL,failed);
    dprintf(2,"[IPCONFIG] loaded mode=%d\n",failed ? -1 : app.mode);
}

static int parse(network_profile_t *p)
{
    int manual=app.mode==PROFILE_STATIC;
    return network_profile_parse(app.mode,manual ? app.address : NULL,
                                 manual ? app.prefix : NULL,manual ? app.gateway : NULL,
                                 app.mode==PROFILE_OFF ? NULL : app.dns,p);
}

static void confirm(int on)
{
    wipe();
    app.confirming=on;
    app.ui.focus=on ? PASSWORD : APPLY;
    app.ui.hover=app.ui.pressed=0;
    notice(NULL,0);
}

static void save(void)
{
    if (!*app.password || app.overflow) {
        notice("Enter a complete administrator password.",1);
        return;
    }
    /* The password goes only to the login pipe, never argv, disk or logs.
     * login drops the inherited GUI descriptors before starting the writer. */
    char mac[13];
    uint8_t *m=app.live.mac;
    snprintf(mac,sizeof mac,"%02x%02x%02x%02x%02x%02x",m[0],m[1],m[2],m[3],m[4],m[5]);
    char *args[11]={"netprofile","dev",(char *)netcfg_name(app.index),"--adapter",mac};
    int count=5;
    if (app.mode==PROFILE_STATIC) {
        args[count++]="manual";
        args[count++]=app.address;
        args[count++]=app.prefix;
        args[count++]=*app.gateway ? app.gateway : "-";
    } else args[count++]=app.mode==PROFILE_OFF ? "off" : "dhcp";
    if (*app.dns && app.mode!=PROFILE_OFF) args[count++]=app.dns;
    args[count]=NULL;
    pid_t pid=install_admin_spawn(ADMIN_NETWORK_TARGET,count,args,app.password);
    confirm(0);
    if (pid<0) notice("Could not start authorization.",1);
    else {
        app.writer=pid;
        notice("Authorizing changes…",0);
    }
}

static int poll_writer(void)
{
    int status;
    pid_t pid=waitpid(app.writer,&status,WNOHANG);
    if (!pid || (pid<0 && errno==EINTR)) return 0;
    app.writer=0;
    int ok=pid>0 && WIFEXITED(status) && !WEXITSTATUS(status);
    network_profile_t result, wanted;
    if (ok && !parse(&wanted) && !network_profile_load_for(app.live.mac,app.wireless,&result) &&
        result.mode==wanted.mode && result.ip==wanted.ip && result.mask==wanted.mask &&
        result.gateway==wanted.gateway && result.dns==wanted.dns) {
        if (update_live() && !app.available) return 1;
        load();
        notice("Saved. The network service will apply these settings.",0);
        dprintf(2,"[IPCONFIG] saved mode=%d\n",result.mode);
    } else {
        notice("Could not save. Check authorization and the adapter.",1);
        dprintf(2,"[IPCONFIG] save failed (status=%d)\n",pid<0 ? -errno : status);
    }
    return 1;
}

static void activate(int id)
{
    if (app.writer) return;
    app.ui.focus=id;
    if (app.confirming) {
        if (id==CANCEL) confirm(0);
        else if (id==CONFIRM) save();
        return;
    }
    if (id==RESET || id==RETRY) { load(); return; }
    if (!app.available) return;
    if (id==NEXT_ADAPTER && app.count>1) {
        network_profile_t draft;
        if (parse(&draft) || draft.mode!=app.saved.mode || draft.ip!=app.saved.ip ||
            draft.mask!=app.saved.mask || draft.gateway!=app.saved.gateway || draft.dns!=app.saved.dns) {
            notice("Save changes or use Reload before switching adapters.",1);
            return;
        }
        app.index=app.index%app.count+1;
        load();
        return;
    }
    notice(NULL,0);
    if (id>=AUTO && id<=OFF) {
        app.mode=id-AUTO;
        if (id==MANUAL) app.ui.focus=ADDRESS;
    } else if (id==APPLY) {
        network_profile_t p;
        if (parse(&p))
            notice("Check the address, prefix, local gateway and DNS.",1);
        else confirm(1);
    }
}

static int key(unsigned k)
{
    if (app.writer) return 1;
    int focus=app.ui.focus;
    if (k==27) {
        if (!app.confirming) return 0;
        confirm(0);
    } else if (k=='\t' || (k>=0xf1 && k<=0xf4)) {
        glyph_ui_cycle(&app.ui,k==0xf1 || k==0xf4 ? -1 : 1);
    } else if (k=='\r' || k=='\n') {
        if (focus==PASSWORD) save();
        else if (focus>=ADDRESS && focus<=DNS) activate(APPLY);
        else activate(focus);
    } else if (!app.confirming && app.available && (k=='a' || k=='m' || k=='o')) {
        activate(k=='a' ? AUTO : k=='m' ? MANUAL : OFF);
    } else if (!app.confirming && app.available && k==19) {
        activate(APPLY); /* Ctrl+S opens review, never writes. */
    } else if (!app.confirming && app.count>1 && k=='n') {
        activate(NEXT_ADAPTER);
    } else if (k==' ' && focus!=PASSWORD) activate(focus);
    else {
        char *s;
        size_t cap;
        switch (focus) {
        case PASSWORD: s=app.password; cap=sizeof app.password; break;
        case ADDRESS: s=app.address; cap=sizeof app.address; break;
        case PREFIX: s=app.prefix; cap=sizeof app.prefix; break;
        case GATEWAY: s=app.gateway; cap=sizeof app.gateway; break;
        case DNS: s=app.dns; cap=sizeof app.dns; break;
        default: return 1;
        }
        size_t n=strlen(s);
        if (k==21) {
            if (focus==PASSWORD) wipe();
            else s[0]=0;
        } else if (k==8 || k==127) {
            if (n) s[n-1]=0;
            app.overflow=0;
        } else if (k>=32 && k<127 && (focus==PASSWORD ||
                   (k>='0' && k<='9') || (k=='.' && focus!=PREFIX))) {
            if (n+1<cap) { s[n]=(char)k; s[n+1]=0; }
            else if (focus==PASSWORD) app.overflow=1;
        }
        notice(app.overflow ? "Password too long. Shorten it before saving." : NULL,app.overflow);
    }
    return 1;
}

static void text(int x,int y,int w,int size,const char *s,uint32_t ink)
{
    glyph_ui_text(&app.ui,(glyph_rect_t){x,y,w,size+10},size,GLYPH_LEFT,s,ink);
}

static void button(int id,int x,int y,int w,const char *s,int role)
{
    glyph_ui_button(&app.ui,id,(glyph_rect_t){x,y,w,38},role,app.writer ? GLYPH_DISABLED : 0,
                    s,16,GLYPH_NONE);
}

static void field(int id,int x,int y,int w,const char *label,const char *s,const char *hint)
{
    text(x,y,w,15,label,app.ui.colors.muted);
    int flags=(app.writer ? GLYPH_DISABLED : 0) | (id==PASSWORD ? GLYPH_SECRET : 0);
    glyph_ui_field(&app.ui,id,(glyph_rect_t){x,y+28,w,40},flags,s,hint,
                   id==PASSWORD ? GLYPH_LOCK : GLYPH_NONE);
}

static void render(void)
{
    glyph_ui_t *u=&app.ui;
    glyph_ui_begin_glass(u,&app.surface,WIDTH);
    glyph_colors_t p=u->colors;
    int bottom=u->height-58;
    glyph_ui_box(u,(glyph_rect_t){0,0,WIDTH,u->height},0,p.canvas);
    glyph_ui_box(u,(glyph_rect_t){PAD,23,52,52},16,p.tint);
    glyph_ui_symbol(u,(glyph_rect_t){PAD+12,35,28,28},GLYPH_NETWORK,p.accent);
    text(94,17,BODY-68,26,"IPv4 Preferences",p.ink);
    char line[100]="No primary network adapter available";
    if (app.available) {
        const uint8_t *m=app.live.mac;
        char current[16];
        ipv4(current,app.live.ip);
        const char *status = app.live.link==NET_LINK_DOWN ? "Link down" :
                             !*current ? "No IPv4 address" : current;
        snprintf(line,sizeof line,"%s   ·   %02x:%02x:%02x:%02x:%02x:%02x   ·   %s%s",
                 netcfg_name(app.index),m[0],m[1],m[2],m[3],m[4],m[5],
                 app.live.link==NET_LINK_UP ? "Link up   ·   " : "",status);
    }
    text(95,53,BODY-69-(app.count>1 ? 152 : 0),15,line,p.muted);
    if (app.available && app.count>1 && !app.confirming)
        button(NEXT_ADAPTER,WIDTH-PAD-150,30,150,"Next adapter",GLYPH_SUBTLE);
    if (!app.available) {
        text(PAD,151,BODY,21,"An adapter is needed to save a profile.",p.ink);
        text(PAD,195,BODY,16,"Preferences are stored separately for each adapter.",p.muted);
        button(RETRY,WIDTH-PAD-120,bottom,120,"Retry",GLYPH_PRIMARY);
    } else if (app.confirming) {
        glyph_ui_box(u,(glyph_rect_t){PAD,103,BODY,208},16,p.raised);
        snprintf(line,sizeof line,"Save %s settings for %s?",modes[app.mode],netcfg_name(app.index));
        text(48,120,BODY-44,22,line,p.ink);
        text(48,164,BODY-44,16,app.wireless ? "Applies to this Wi-Fi station on every network, for all users." :
             "This affects all users and may interrupt active connections.",p.muted);
        field(PASSWORD,48,215,BODY-44,"Administrator password",app.password,"Required to save");
        button(CANCEL,WIDTH-PAD-258,bottom,112,"Cancel",GLYPH_NEUTRAL);
        button(CONFIRM,WIDTH-PAD-134,bottom,134,"Save settings",GLYPH_PRIMARY);
    } else {
        for (int i=0;i<3;i++)
            glyph_ui_button(u,AUTO+i,(glyph_rect_t){PAD+214*i,101,204,40},GLYPH_SEGMENT,
                (app.writer ? GLYPH_DISABLED : 0) | (i==app.mode ? GLYPH_SELECTED : 0),
                modes[i],17,GLYPH_NONE);
        glyph_ui_box(u,(glyph_rect_t){PAD,160,BODY,186},16,p.raised);
        if (app.mode==PROFILE_STATIC) {
            field(ADDRESS,46,171,400,"IPv4 address",app.address,"192.168.1.20");
            field(PREFIX,462,171,176,"Prefix length",app.prefix,"1–32");
            field(GATEWAY,46,257,288,"Gateway",app.gateway,"Optional");
            field(DNS,350,257,288,"DNS server",app.dns,"Optional");
        } else if (app.mode==PROFILE_DHCP) {
            text(46,178,BODY-40,19,"Get an address automatically",p.ink);
            text(46,212,BODY-40,16,"DHCP supplies the address, subnet and gateway.",p.muted);
            field(DNS,46,252,BODY-40,"DNS server",app.dns,"Use the network’s DNS");
        } else {
            text(46,197,BODY-40,20,"Stop automatic IPv4 configuration",p.ink);
            text(46,242,BODY-40,16,"Removes the address, default route and managed DNS settings.",p.muted);
            text(46,276,BODY-40,16,"This does not power off the adapter or disconnect Wi-Fi.",p.muted);
        }
        button(RESET,WIDTH-PAD-258,bottom,112,"Reload",GLYPH_NEUTRAL);
        button(APPLY,WIDTH-PAD-134,bottom,134,"Review…",GLYPH_PRIMARY);
    }
    if (app.message) text(PAD,bottom-26,BODY,14,app.message,app.error ? p.error : p.accent);
    else text(PAD,bottom+6,BODY-270,14,"Saved per adapter  ·  Applies to all users",p.muted);
    lumen_window_present(app.window);
}

static long long milliseconds(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC,&ts);
    return ts.tv_sec*1000LL+ts.tv_nsec/1000000;
}

int main(void)
{
    int fd=lumen_connect_retry();
    if (fd<0) return 1;
    app.window=lumen_window_create_ex(fd,"IPv4 Preferences",WIDTH,HEIGHT,
                                      LUMEN_WIN_FLAG_ADAPTIVE|LUMEN_WIN_FLAG_GLASS);
    if (!app.window) { close(fd); return 1; }
    app.surface=(surface_t){app.window->backbuf,app.window->w,app.window->h,app.window->stride};
    font_init();
    load();
    render();
    dprintf(2,"[IPCONFIG] ready adapter=%d\n",app.available);
    long long next=milliseconds()+1000;
    for (;;) {
        lumen_event_t ev;
        long long remaining=next-milliseconds();
        int wait=app.writer ? 100 : !app.available ? -1 : remaining>0 ? (int)remaining : 0;
        int rc=lumen_wait_event(fd,&ev,wait);
        if (rc<0 || (rc && ev.type==LUMEN_EV_CLOSE_REQUEST)) break;
        if (app.writer && poll_writer()) { render(); continue; }
        /* Mouse and keyboard activity must not postpone carrier refresh. */
        if (!app.writer && app.available && milliseconds()>=next) {
            if (update_live()) render();
            next=milliseconds()+1000;
        }
        if (!rc) continue;
        if (ev.type==LUMEN_EV_THEME) glyph_theme_load();
        else if (ev.type==LUMEN_EV_KEY && ev.key.pressed) {
            if (!key(ev.key.keycode)) break;
        } else if (ev.type==LUMEN_EV_MOUSE) {
            int id=glyph_ui_pointer(&app.ui,ev.mouse.x,ev.mouse.y,ev.mouse.evtype,ev.mouse.buttons);
            if (id) activate(id);
        } else continue;
        render();
    }
    wipe();
    lumen_window_destroy(app.window);
    close(fd);
    return 0;
}
