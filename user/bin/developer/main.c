/* Native C project wizard and build output for the optional desktop SDK. */
#define _GNU_SOURCE
#include <controls.h>
#include <font.h>
#include <glyph_theme.h>
#include <lumen_client.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

enum { NAME=1, WINDOW, CONSOLE, CREATE, CLOSE, JUMP, AGAIN };
enum { NEW, BUILDING, RUNNING, FINISHED, FAILED };
enum { WIDTH=560, HEIGHT=376, LOG_ROWS=8 };
static struct {
    lumen_window_t *win;
    glyph_ui_t ui;
    char folder[256], name[48], status[180], file[256], at[28];
    char text[LOG_ROWS][120];
    int n, len, stage, console, fd, found_error;
    const char *return_source;
    pid_t child;
} app={.fd=-1};
static void paint(void)
{
    lumen_window_t *w=app.win;
    surface_t s={w->backbuf,w->w,w->h,w->stride};
    glyph_ui_t *u=&app.ui;
    glyph_ui_begin_glass(u,&s,WIDTH);
    glyph_colors_t p=u->colors;
    draw_fill_rect(&s,0,0,s.w,s.h,p.canvas);
    glyph_ui_symbol(u,(glyph_rect_t){26,25,28,28},GLYPH_TERMINAL,p.accent);
    const char *titles[]={"Start a project","Building…","Running","Build complete","Build stopped"};
    glyph_ui_heading(u,(glyph_rect_t){67,14,468,50},27,GLYPH_LEFT,titles[app.stage],p.ink);
    if (app.stage==NEW) {
        glyph_ui_text(u,(glyph_rect_t){26,79,510,22},16,GLYPH_LEFT,"Project name",p.muted);
        glyph_ui_field(u,NAME,(glyph_rect_t){26,108,508,44},0,app.name,"Name your project",GLYPH_NONE);
        glyph_ui_text(u,(glyph_rect_t){26,158,510,22},15,GLYPH_LEFT,"Saved in your Projects folder",p.muted);
        glyph_ui_button(u,WINDOW,(glyph_rect_t){26,202,245,50},
            app.console?GLYPH_NEUTRAL:GLYPH_TINTED,0,"Glyph window",17,GLYPH_WINDOW);
        glyph_ui_button(u,CONSOLE,(glyph_rect_t){289,202,245,50},
            app.console?GLYPH_TINTED:GLYPH_NEUTRAL,0,"Console app",17,GLYPH_TERMINAL);
        glyph_ui_text(u,(glyph_rect_t){26,263,508,32},16,GLYPH_LEFT,
            *app.status?app.status:app.console?"A C program that prints to the console.":"A native window with an interactive button.",
            *app.status?p.error:p.muted);
        glyph_ui_button(u,CLOSE,(glyph_rect_t){238,312,108,42},GLYPH_NEUTRAL,0,"Cancel",16,GLYPH_NONE);
        glyph_ui_button(u,CREATE,(glyph_rect_t){358,312,176,42},GLYPH_PRIMARY,
                       !app.name[0]?GLYPH_DISABLED:0,"Create & open",17,GLYPH_NEXT);
    } else {
        glyph_ui_text(u,(glyph_rect_t){26,60,502,28},16,GLYPH_LEFT,app.folder,p.muted);
        glyph_ui_box(u,(glyph_rect_t){25,97,510,168},10,p.recessed);
        for (int i=0;i<=app.n;++i)
            glyph_ui_text(u,(glyph_rect_t){35,102+19*i,490,20},15,GLYPH_LEFT,app.text[i],
                          strstr(app.text[i],"error:")?p.error:p.ink);
        glyph_ui_text(u,(glyph_rect_t){26,271,506,32},16,GLYPH_LEFT,app.status,app.stage==FAILED?p.error:p.muted);
        if (*app.file) {
            char label[96];
            const char *base=strrchr(app.file,'/');
            snprintf(label,sizeof(label),"Open %.42s   %s",base?base+1:app.file,app.at);
            glyph_ui_button(u,JUMP,(glyph_rect_t){26,312,243,42},GLYPH_TINTED,0,label,16,GLYPH_NEXT);
        }
        glyph_ui_button(u,CLOSE,(glyph_rect_t){280,312,100,42},GLYPH_NEUTRAL,0,"Close",16,GLYPH_NONE);
        glyph_ui_button(u,AGAIN,(glyph_rect_t){390,312,144,42},GLYPH_PRIMARY,
                        app.child?GLYPH_DISABLED:0,"Run again",16,GLYPH_REFRESH);
    }
    lumen_window_present(w);
}

/* Jump to the first error. Keep the first warning as a fallback. */
static void diagnostic(const char *s)
{
    int error=strstr(s,"error:")!=NULL;
    if (app.stage!=BUILDING || (*app.file && (!error || app.found_error))) return;
    const char *colon=strchr(s,':');
    if (!colon || colon==s || !isdigit((unsigned char)colon[1])) return;
    char *end;
    long line=strtol(colon+1,&end,10);
    if (line<1 || line>10000000 || *end!=':') return;
    char path[256];
    int n=snprintf(path,sizeof(path),"%s%s%.*s",s[0]=='/'?"":app.folder,s[0]=='/'?"":"/",(int)(colon-s),s);
    struct stat st;
    if (n<=0 || n>=(int)sizeof(path) || stat(path,&st) || !S_ISREG(st.st_mode)) return;
    snprintf(app.at,sizeof(app.at),"+%ld",line);
    app.found_error=error;
    strcpy(app.file,path);
    dprintf(2,"[DEV] diagnostic %s %s\n",app.at,app.file);
}

static void output(const char *s,size_t n)
{
    while (n--) {
        unsigned char c=*s++;
        if (c=='\r') continue;
        if (c=='\n' || app.len==(int)sizeof(app.text[0])-1) {
            diagnostic(app.text[app.n]);
            if (app.n==LOG_ROWS-1) memmove(app.text,app.text+1,sizeof(app.text)-sizeof(app.text[0]));
            else ++app.n;
            app.text[app.n][0]=0;
            app.len=0;
            if (c=='\n') continue;
        }
        app.text[app.n][app.len++]=c<32?' ':c;
        app.text[app.n][app.len]=0;
    }
}

static int open_editor(const char *path,const char *at)
{
    /* When Editor started this build, it owns the live document. Return
     * its line number before closing so the original tab keeps its undo
     * history. A closed parent or another source uses the normal opener. */
    if (at && app.return_source && !strcmp(path,app.return_source)) {
        uint32_t line=(uint32_t)strtoul(at+1,NULL,10);
        ssize_t n;
        do n=write(STDOUT_FILENO,&line,sizeof(line)); while (n<0 && errno==EINTR);
        if (n==sizeof(line)) {
            dprintf(2,"[DEV] return %s %s\n",path,at);
            return 1;
        }
    }
    char *args[]={"/apps/editor/editor",(char *)(at?at:path),at?(char *)path:NULL,NULL};
    if (syscall(514,args[0],args,environ,2,0)<0) {
        strcpy(app.status,"Could not open Editor.");
        return 0;
    }
    dprintf(2,"[DEV] open %s %s\n",path,at?at:"");
    return 1;
}

static int template(const char *leaf)
{
    char src[128],dest[320];
    snprintf(src,sizeof(src),"/usr/share/developer/%s/%s",app.console?"console":"window",leaf);
    snprintf(dest,sizeof(dest),"%s/%s",app.folder,leaf);
    FILE *in=fopen(src,"rb");
    if (!in) return 0;
    FILE *out=fopen(dest,"wbx");
    if (!out) { fclose(in); return 0; }
    unsigned char bytes[2048];
    int ok=1;
    size_t n;
    while ((n=fread(bytes,1,sizeof(bytes),in)))
        if (fwrite(bytes,1,n,out)!=n) { ok=0; break; }
    if (ferror(in) || fflush(out) || fsync(fileno(out))) ok=0;
    fclose(in);
    if (fclose(out)) ok=0;
    if (!ok) unlink(dest);
    return ok;
}

static int create(void)
{
    const char *home=getenv("HOME");
    if (!*app.name || app.name[0]=='.' || strchr(app.name,'/') || !app.name[strspn(app.name," ")]) {
        strcpy(app.status,"Choose a visible folder name without a slash.");
        return 0;
    }
    char base[256],path[300];
    if (!home || *home!='/' || snprintf(base,sizeof(base),"%s/Projects",home)>=(int)sizeof(base) ||
        snprintf(app.folder,sizeof(app.folder),"%s/%s",base,app.name)>=(int)sizeof(app.folder)-8 ||
        (mkdir(base,0755) && errno!=EEXIST)) {
        strcpy(app.status,"Cannot create the Projects folder.");
        return 0;
    }
    if (mkdir(app.folder,0755)) {
        strcpy(app.status,errno==EEXIST?"That project already exists. Choose a different name.":"Cannot create this project.");
        return 0;
    }
    snprintf(path,sizeof(path),"%s/main.c",app.folder);
    int made=template("main.c");
    if (!made || !template("Makefile")) {
        if (made) unlink(path);
        rmdir(app.folder);
        strcpy(app.status,"Could not write the template files.");
        return 0;
    }
    dprintf(2,"[DEV] created %s template=%s\n",app.folder,app.console?"console":"window");
    return open_editor(path,NULL);
}

static void launch(int build)
{
    if (app.child) return;
    if (build) {
        app.n=app.len=app.found_error=0;
        app.file[0]=app.text[0][0]=0;
    }
    int pipefd[2];
    if (pipe(pipefd)) goto fail;
    if (fcntl(pipefd[0],F_SETFL,O_NONBLOCK)<0) goto close_pipe;
    pid_t pid=fork();
    if (pid<0) goto close_pipe;
    if (!pid) {
        close(app.win->fd);
        close(app.win->memfd);
        close(pipefd[0]);
        if (dup2(pipefd[1],1)<0 || dup2(pipefd[1],2)<0) _exit(126);
        if (pipefd[1]>2) close(pipefd[1]);
        if (chdir(app.folder)) _exit(125);
        if (build) execl("/bin/make","make","-B","app",(char *)NULL);
        else execl("./app","./app",(char *)NULL);
        dprintf(2,"%s: %s\n",build?"make":"./app",strerror(errno));
        _exit(126);
    }
    close(pipefd[1]);
    app.fd=pipefd[0]; app.child=pid;
    app.stage=build?BUILDING:RUNNING;
    strcpy(app.status,build?"Compiling and linking with TinyCC…":"Application is running");
    dprintf(2,"[DEV] %s pid=%d cwd=%s\n",build?"build":"run",pid,app.folder);
    return;
close_pipe:
    close(pipefd[0]); close(pipefd[1]);
fail:
    app.stage=FAILED;
    strcpy(app.status,"Could not start the build or application.");
}

static int drain(void)
{
    if (!app.child) return 0;
    char b[512];
    int changed=0,status;
    for (int i=0;i<32;++i) {
        ssize_t n=read(app.fd,b,sizeof(b));
        if (n<=0) break;
        output(b,(size_t)n);
        changed=1;
        if (i==31) return 1;
    }
    pid_t r=waitpid(app.child,&status,WNOHANG);
    if (!r || (r<0 && errno==EINTR)) return changed;
    ssize_t n;
    while ((n=read(app.fd,b,sizeof(b)))>0) output(b,(size_t)n);
    close(app.fd); app.fd=-1; app.child=0;
    diagnostic(app.text[app.n]);
    int ok=r>0 && WIFEXITED(status) && !WEXITSTATUS(status);
    dprintf(2,"[DEV] %s %s\n",app.stage==BUILDING?"build":"program",ok?"complete":"failed");
    if (!ok) {
        strcpy(app.status,app.stage==BUILDING?"Build failed. No program was launched.":"The program exited with an error.");
        app.stage=FAILED;
    } else if (app.stage==BUILDING) launch(0);
    else { app.stage=FINISHED; strcpy(app.status,"Program exited successfully."); }
    return 1;
}

int main(int argc,char **argv)
{
    int reply=argc==4 && !strcmp(argv[3],"--return-line");
    int run=(argc==3 || reply) && !strcmp(argv[1],"--run");
    if (argc>1 && !run && !(argc==2 && !strcmp(argv[1],"--new"))) return 2;
    if (run) {
        if (*argv[2]!='/' || strlen(argv[2])>=sizeof(app.folder)) return 2;
        if (reply) app.return_source=argv[2];
        strcpy(app.folder,argv[2]);
        char *slash=strrchr(app.folder,'/');
        if (slash==app.folder) ++slash;
        *slash=0;
    }
    signal(SIGPIPE,SIG_IGN);
    int fd=lumen_connect_retry();
    if (fd<0) return 1;
    font_init();
    app.win=lumen_window_create_ex(fd,run?"Build & Run":"New Project",WIDTH,HEIGHT,LUMEN_WIN_FLAG_ADAPTIVE|LUMEN_WIN_FLAG_GLASS);
    if (!app.win) return 1;
    app.ui.focus=NAME;
    if (run) launch(1);
    paint();
    dprintf(2,"[DEV] ready\n");
    for (;;) {
        lumen_event_t e;
        int r=lumen_wait_event(fd,&e,app.child?45:-1);
        if (r<0 || (r && e.type==LUMEN_EV_CLOSE_REQUEST)) break;
        int id=0;
        if (r && e.type==LUMEN_EV_THEME) glyph_theme_load();
        if (r && e.type==LUMEN_EV_MOUSE)
            id=glyph_ui_pointer(&app.ui,e.mouse.x,e.mouse.y,e.mouse.evtype,e.mouse.buttons);
        if (r && e.type==LUMEN_EV_KEY && e.key.pressed) {
            unsigned k=e.key.keycode;
            size_t n=strlen(app.name);
            if (k==27) break;
            if (k=='\t') glyph_ui_cycle(&app.ui,1);
            else if (k=='\r'||k=='\n') {
                if (app.stage==NEW) id=app.ui.focus==NAME?CREATE:app.ui.focus;
                else if (app.ui.focus==CLOSE || app.ui.focus==AGAIN) id=app.ui.focus;
                else id=*app.file?JUMP:AGAIN;
            } else if (app.stage==NEW) {
                if (k==0xf3 || k==0xf4) id=k==0xf3?CONSOLE:WINDOW;
                else if (k==21) app.name[0]=0;
                else if ((k==8 || k==127) && n) app.name[n-1]=0;
                else if (k>=32 && k<127 && n<sizeof(app.name)-1) {
                    app.name[n]=k;
                    app.name[n+1]=0;
                }
                app.status[0]=0;
            }
        }
        if (id==CLOSE) break;
        if (id==WINDOW || id==CONSOLE) { app.console=id==CONSOLE; app.ui.focus=NAME; }
        if (id==CREATE && create()) break;
        if (id==JUMP && *app.file && open_editor(app.file,app.at)) break;
        if (id==AGAIN && !app.child) launch(1);
        if (drain() || r) paint();
    }
    if (app.fd>=0) close(app.fd);
    lumen_window_destroy(app.win);
    close(fd);
    return 0;
}
