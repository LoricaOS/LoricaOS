/* Run the actual wizard with no disk, socket, login process or host credentials. */
#define _GNU_SOURCE
#include <assert.h>
#include <setjmp.h>
#include <unistd.h>
#include <string.h>
#include <stdio.h>
#include <lumen_client.h>
#include "libinstall.h"
#include "admin_targets.h"

static int ready, queried, entered, destroyed, closed, exited, reexec, commits;
static jmp_buf escape;
int install_admin_ready(const char *path)
{ assert(!strcmp(path, ADMIN_GUI_INSTALLER_TARGET)); ++queried; return ready; }
int install_admin_enter(const char *path, int *argc, char ***argv, const char *pw)
{
    assert(queried && destroyed == 1 && closed == 1);
    assert(!strcmp(path, ADMIN_GUI_INSTALLER_TARGET));
    assert(*argc == 1 && !strcmp((*argv)[0], "gui-installer"));
    assert(!strcmp(pw, "secret")); ++entered;
    if (reexec) longjmp(escape, 2);
    return -1;
}
void lumen_window_destroy(lumen_window_t *win) { (void)win; ++destroyed; }
static int test_close(int fd) { (void)fd; ++closed; return 0; }
static void test_exit(int code) { assert(code == 1); ++exited; longjmp(escape, 1); }

#define close test_close
#define _exit test_exit
#define main wizard_main
#include "../../bin/gui-installer/main.c"
#undef main

int lumen_connect_retry(void) { return -1; }
lumen_window_t *lumen_window_create_ex(int fd, const char *title, int w, int h, unsigned flags)
{ (void)fd; (void)title; (void)w; (void)h; (void)flags; return NULL; }
void lumen_window_present(lumen_window_t *w) { (void)w; }
int lumen_wait_event(int fd, lumen_event_t *e, int ms)
{ (void)fd; (void)e; (void)ms; return 0; }
int lumen_poll_event(int fd, lumen_event_t *e) { (void)fd; (void)e; return 0; }
int lumen_invoke(int fd, const char *s) { (void)fd; (void)s; assert(0); return -1; }
void glyph_icon_draw(surface_t *s, const char *id, const char *label, int x, int y, int size)
{ (void)s; (void)id; (void)label; (void)x; (void)y; (void)size; }
void install_size(char *s, size_t cap, uint64_t n) { (void)n; (void)cap; s[0] = 0; }
int install_targets(install_target_t out[INSTALL_MAX_DEVICES], const char **error)
{
    *error = NULL;
    strcpy(out[0].disk.name, "nvme0");
    strcpy(out[1].disk.name, "sata0");
    out[1].unavailable = "Too small";
    strcpy(out[2].disk.name, "vblk0");
    return 3;
}
int install_username_valid(const char *name)
{ return name && name[0] >= 'a' && name[0] <= 'z'; }
const char *install_validate_account(const install_account_t *a)
{
    if (!install_username_valid(a->username)) return "Invalid username";
    if (!a->password[0]) return "Password required";
    return strcmp(a->password, a->confirm) ? "Passwords differ" : NULL;
}
int install_confirmed(const install_target_t *t, const char *v)
{ return !strcmp(t->disk.name, v); }
int install_run_all(const install_target_t *t, const char *v, install_account_t *a,
                    install_progress_t *p)
{
    assert(install_confirmed(t, v) && a->encrypted && a->journaled && a->password[0]);
    ++commits;
    install_wipe(a, sizeof(*a));
    p->on_error("Mock failure", p->ctx);
    return -1;
}

static void reset(int authority)
{
    static uint32_t pixels[WIDTH * HEIGHT];
    memset(&ui, 0, sizeof(ui));
    ui.surface = (surface_t){ pixels, WIDTH, HEIGHT, WIDTH };
    ui.page = DISK;
    strcpy(ui.live_password, "secret");
    ready = authority;
    queried = entered = destroyed = closed = exited = reexec = 0;
}

int main(void)
{
    reset(1);
    back();
    assert(ui.page == WELCOME);
    key('\r');
    assert(ui.page == DISK && ui.dirty && !ui.live_password[0]);
    assert(queried == 1 && !entered && !destroyed && !closed && !exited);
    render();
    key(DOWN);
    assert(ui.selected == 2);
    key(UP);
    assert(ui.selected == 0);
    key('\t');
    assert(ui.form.focus == DISK_ROW + 2 && ui.selected == 2);
    key('\r');
    assert(ui.page == ACCOUNT);
    back();
    assert(ui.page == DISK && ui.selected == 0);
    key('\r');
    ui.account.encrypted = 1;
    render();
    advance();
    assert(ui.invalid == USERNAME && ui.form.focus == USERNAME);
    for (int i = 0; i < 32; ++i) key('a');
    assert(ui.overflow == USERNAME);
    key('\t');
    assert(ui.form.focus == USERNAME);
    key(8);
    assert(!ui.overflow && !ui.invalid);
    strcpy(ui.account.password, "secret");
    advance();
    assert(ui.page == ACCOUNT && ui.invalid == CONFIRM && ui.form.focus == CONFIRM);
    strcpy(ui.account.confirm, "secret");
    advance();
    assert(ui.page == SECURITY);
    assert(!ui.account.journaled);
    activate(JOURNAL);
    assert(ui.account.journaled && ui.account.encrypted);
    key('\r');
    assert(ui.page == REVIEW && ui.account.encrypted);
    key(RIGHT);
    key('\r');
    assert(!commits && ui.page == REVIEW);
    strcpy(ui.erase, "nvme0");
    key('\r');
    render();
    assert(!commits && ui.form.focus == NEXT);
    key('\r');
    render();
    assert(commits == 1 && ui.page == FAILURE && !ui.account.password[0]);
    activate(NEXT);
    assert(ui.page == DISK && !ui.erase[0] && !ui.account.password[0] && !ui.account.journaled);

    reset(0); back(); reexec = 1;
    if (setjmp(escape) == 0) { authorize(); assert(0); }
    assert(queried == 1 && entered == 1 && destroyed == 1 && closed == 1 && !exited);
    reset(0); back();
    if (!setjmp(escape)) authorize();
    assert(entered == 1 && exited == 1 && !ui.live_password[0]);
    reset(-1); back(); authorize();
    assert(queried == 1 && !entered && !destroyed && !closed);
    assert(ui.page == WELCOME && ui.message[0] && !ui.live_password[0]);
    puts("GUI: authorization, selection, confirmation and failure reset passed");
}
