/* Run the actual wizard with no disk, socket, login process or host credentials. */
#define _GNU_SOURCE
#include <assert.h>
#include <unistd.h>
#include <string.h>
#include <stdio.h>
#include <fcntl.h>
#include <lumen_client.h>
#include "libinstall.h"
#include "admin_targets.h"

static int live, ready, entered, queried, connected, closed, destroyed, commits;
static int music = -1, starts, stops;
int install_live_boot(void) { return live; }
int install_admin_ready(const char *path)
{ assert(!strcmp(path, ADMIN_GUI_INSTALLER_TARGET)); ++queried; return ready; }
int install_admin_enter(const char *path, int *argc, char ***argv, const char *pw)
{
    assert(!connected && !starts && live == 1);
    assert(!strcmp(path, ADMIN_GUI_INSTALLER_TARGET));
    assert(*argc == 1 && !strcmp((*argv)[0], "gui-installer"));
    assert(!strcmp(pw, "administrator"));
    ++entered;
    return ready < 0 ? -1 : 0;
}
void installer_music_start(void) { ++starts; music = 1; }
void installer_music_stop(void) { ++stops; music = -1; }
void installer_music_toggle(void) { music = !music; }
int installer_music_state(void) { return music; }
int installer_music_channel(int channel) { (void)channel; return 0; }
int installer_music_test(void) { return 0; }
void lumen_window_destroy(lumen_window_t *win) { assert(win && stops); ++destroyed; }
static int test_close(int fd) { assert(fd == 42); ++closed; return 0; }

#define close test_close
#define main wizard_main
#include "../../bin/gui-installer/main.c"
#undef main
#undef close

/* Render the real hardware panel without probing host devices or /proc. */
static int inventories;
int install_list_blkdevs(install_blkdev_t *dev, int max)
{
    assert(max >= 2);
    ++inventories;
    dev[0] = (install_blkdev_t){ .name = "vblk0" };
    dev[1] = (install_blkdev_t){ .name = "vblk0p1" };
    return 2;
}
static long no_hardware(long number, ...) { (void)number; return -1; }
static FILE *no_property(const char *path, const char *mode)
{ assert(!strncmp(path, "/proc/", 6) && !strcmp(mode, "r")); return NULL; }
#define syscall no_hardware
#define fopen no_property
#define open(...) (-1)
#include "../../bin/gui-installer/hardware.c"
#undef open
#undef fopen
#undef syscall

int lumen_connect_retry(void) { assert(entered && queried && ready == 1); ++connected; return 42; }
lumen_window_t *lumen_window_create_ex(int fd, const char *title, int w, int h, unsigned flags)
{
    static uint32_t pixels[1280 * 800];
    static lumen_window_t window = { .w=1280, .h=800, .stride=1280, .backbuf=pixels };
    assert(fd == 42 && title && w && h && !starts);
    assert((flags & LUMEN_WIN_FLAG_FULLSCREEN) && (flags & LUMEN_WIN_FLAG_ONTOP));
    return &window;
}
void lumen_window_present(lumen_window_t *w) { (void)w; }
int lumen_wait_event(int fd, lumen_event_t *e, int ms)
{
    (void)ms;
    assert(fd == 42 && ui.page == WELCOME && ui.form.focus == NEXT);
    assert(music == 1 && starts == 1 && !stops && !commits);
    e->type = LUMEN_EV_CLOSE_REQUEST;
    return 1;
}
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
    p->image_bytes = 400;
    p->verified_bytes = 100;
    p->on_progress(100, p->ctx);
    assert(ui.percent == 25);  /* A completed phase is only part of the image. */
    p->verified_bytes = 400;
    p->on_progress(100, p->ctx);
    assert(ui.percent == 99);  /* Full progress must wait for success. */
    install_wipe(a, sizeof(*a));
    p->on_error("Mock failure", p->ctx);
    return -1;
}

int main(void)
{
    char *av[] = {"gui-installer", NULL};
    for (live = -1; live <= 0; ++live)
        assert(wizard_main(1, av) == 1 && !entered && !queried && !connected && !starts);
    ready = -1;
    assert(wizard_main(1, av) == 1 && entered == 1 && !queried && !connected && !starts);
    ready = 0;
    assert(wizard_main(1, av) == 1 && entered == 2 && queried == 1 && !connected && !starts);
    ready = 1;
    assert(wizard_main(1, av) == 0 && entered == 3 && queried == 2 && connected == 1);
    assert(starts == 1 && stops == 1 && destroyed == 1 && closed == 1);

    /* The fake window survives exit, but the wizard freed its scene. */
    scene_init(&ui.screen);
    ui.page = DISK;
    back();
    assert(ui.page == WELCOME);
    music = 1;
    key('h');
    assert(ui.hardware && ui.form.focus == HW_CLOSE && !music && inventories == 1);
    render();
    key('f');
    assert(inventories == 2 && !commits);
    key(27);
    assert(!ui.hardware && ui.page == WELCOME && music && ui.form.focus == NEXT);
    key('\r');
    assert(ui.page == DISK && ui.dirty && entered == 3);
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
    assert(commits == 1 && ui.page == FAILURE && ui.percent == 99 && !ui.account.password[0]);
    activate(NEXT);
    assert(ui.page == DISK && !ui.erase[0] && !ui.account.password[0] && !ui.account.journaled);

    scene_free();
    puts("GUI: authorization, selection, confirmation and failure reset passed");
}
