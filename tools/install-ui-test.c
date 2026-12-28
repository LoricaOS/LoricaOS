/* Run both installer front ends with fake disk, authorization and Lumen
 * services. Neither installer links any system-changing implementation. */
#define _GNU_SOURCE
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <glyph.h>
#include <lumen_client.h>
#include "font.h"

static int fake_close(int fd) { assert(fd == 42); return 0; }
#define close fake_close
#define execl(...) (abort())
#define main gui_main
#include "../user/bin/gui-installer/main.c"
#undef main
#undef execl
#undef close
#define main text_main
#include "../user/bin/installer/main.c"
#undef main

static int calls, disks = 1, fail_once, hash_fail, encrypted = 1;
static int select_4kn, listed_4kn, confirmed_4kn;
static uint64_t image_sectors = 131072;
static const char *events;
static lumen_window_t window = { .w = 800, .h = 600 };
font_t *g_font_ui;

int install_admin_ready(const char *path)
{ assert(!strcmp(path, ADMIN_GUI_INSTALLER_TARGET)); return 1; }
int install_admin_enter(const char *path, int *ac, char ***av, const char *pw)
{ assert(!strcmp(path, "/bin/installer") && ac && av && !pw); return 0; }
/* Use the real disk picker with a synthetic live image and disk registry. */
int install_list_blkdevs(install_blkdev_t *out, int max)
{
    if (disks < 0) return -1;
    assert(disks + 2 <= max);
    out[0] = (install_blkdev_t){"ramdisk0", image_sectors, 512, 0};
    out[1] = (install_blkdev_t){"ramdisk1", 16384, 512, 0};
    if (disks) out[2] = (install_blkdev_t){"nvme0", 1048576, 512, 0};
    if (disks > 1) out[3] = (install_blkdev_t){"scsi0", 65536, 4096, 0};
    for (int i = 2; i < disks; i++) {
        out[2 + i] = out[2];
        snprintf(out[2 + i].name, sizeof(out[2 + i].name), "nvme%d", i);
    }
    return disks + 2;
}
int install_username_valid(const char *s) { return !strcmp(s, "user"); }
int install_hash_password(const char *s, char *out, int size)
{
    assert(s[0] && size > 10);
    if (hash_fail) { hash_fail = 0; return -1; }
    snprintf(out, size, "hash-%s", s);
    return 0;
}
int install_run_all(const char *disk, uint64_t blocks, uint32_t size,
                    const char *user, const char *hash, const char *admin,
                    const char *pw, install_progress_t *p)
{
    if (select_4kn)
        assert(!strcmp(disk, "scsi0") && blocks == 65536 && size == 4096);
    else
        assert(!strcmp(disk, "nvme0") && blocks == 1048576 && size == 512);
    assert(!strcmp(user, "user") && !strcmp(hash, "hash-pw"));
    assert(!strcmp(admin, "hash-admin"));
    assert(encrypted ? pw && !strcmp(pw, "pw") : !pw || !*pw);
    calls++;
    if (fail_once) {
        fail_once = 0;
        p->on_error("test failure", p->ctx);
        return -1;
    }
    return 0;
}

int lumen_connect_retry(void) { return 42; }
lumen_window_t *lumen_window_create(int fd, const char *name, int w, int h)
{ assert(fd == 42 && name && w == window.w && h == window.h); return &window; }
void lumen_window_destroy(lumen_window_t *w) { assert(w == &window); }
void lumen_window_present(lumen_window_t *w) { assert(w == &window); }
void font_init(void) {}
void font_draw_text(surface_t *s, font_t *f, int sz, int x, int y, const char *v, uint32_t c)
{ (void)s; (void)f; (void)sz; (void)x; (void)y; (void)v; (void)c; }
void draw_text_t(surface_t *s, int x, int y, const char *v, uint32_t c)
{
    (void)s; (void)x; (void)y; (void)c;
    if (strstr(v, "scsi0") && strstr(v, "256 MiB")) {
        if (g_st.screen == SCREEN_DISK) listed_4kn = 1;
        if (g_st.screen == SCREEN_CONFIRM && strstr(v, "4096")) confirmed_4kn = 1;
    }
}
void draw_fill_rect(surface_t *s, int x, int y, int w, int h, uint32_t c)
{ (void)s; (void)x; (void)y; (void)w; (void)h; (void)c; }
void draw_rect(surface_t *s, int x, int y, int w, int h, uint32_t c)
{ draw_fill_rect(s, x, y, w, h, c); }

int lumen_wait_event(int fd, lumen_event_t *ev, int ms)
{
    assert(fd == 42 && ms > 0);
    if (!*events) {
        ev->type = LUMEN_EV_CLOSE_REQUEST;
        return 1;
    }
    char c = *events++;
    if (c == '!') return -1;
    if (strchr("@#^<>=:", c)) {
        ev->type = LUMEN_EV_MOUSE;
        ev->mouse.evtype = LUMEN_MOUSE_DOWN;
        ev->mouse.buttons = 1;
        if (c == ':') {
            /* :0 through :4 click the account fields, top to bottom. */
            int field = *events++ - '0';
            assert(field >= 0 && field < USER_NFIELDS);
            ev->mouse.x = 400;
            ev->mouse.y = 138 + field * 60;
        } else if (strchr("@#^", c)) {
            ev->mouse.x = c == '#' ? 150 : 400;
            ev->mouse.y = c == '^' ? 460 : 220;
        } else {
            ev->mouse.y = 500;
            ev->mouse.x = c == '<' ? 290 : c == '>' ? 510 : 400;
        }
    } else {
        ev->type = LUMEN_EV_KEY;
        ev->key.pressed = 1;
        ev->key.keycode = c;
    }
    return 1;
}

static void gui(const char *input, int status, int attempts, screen_id_t screen)
{
    memset(&g_st, 0, sizeof(g_st));
    s_term_requested = s_install_started = s_user_focus = calls = 0;
    events = input;
    char *av[] = {"gui-installer", NULL};
    assert(gui_main(1, av) == status);
    assert(!*events && calls == attempts && g_st.screen == screen);
    assert(!g_st.user_pw[0] && !g_st.admin_new_pw[0]);
}

#define PASSWORDS "pw\npw\nadmin\nadmin\n"
#define CONFIRM "\nuser\n" PASSWORDS "\t\n"
#define INSTALL CONFIRM "\n"

int main(int argc, char **argv)
{
    if (argc == 3 || argc == 4) {
        disks = atoi(argv[1]);
        int expected = atoi(argv[2]);
        if (argc == 4) image_sectors = strtoull(argv[3], NULL, 10);
        select_4kn = expected == 3;
        encrypted = expected != 2;
        fail_once = expected < 0;
        int rc = text_main(1, argv);
        assert(rc == (expected > 0 ? 0 : 1) && calls == (expected != 0));
        return 0;
    }
    gui("", 1, 0, SCREEN_DISK);
    gui("!", 1, 0, SCREEN_DISK);
    gui(CONFIRM "=", 1, 0, SCREEN_CONFIRM); /* no invisible Install button */
    gui(INSTALL, 0, 1, SCREEN_PROGRESS);
    fail_once = 1;
    gui(INSTALL ">", 1, 1, SCREEN_PROGRESS); /* Abort */
    assert(s_term_requested && g_st.install_failed);
    fail_once = 1;
    gui(INSTALL "\x1b", 1, 1, SCREEN_PROGRESS);
    assert(s_term_requested && g_st.install_failed);
    fail_once = 1;
    gui(INSTALL "<>>", 1, 1, SCREEN_USER); /* Retry + empty form */
    assert(g_st.validation_error[0] && !g_st.install_failed);
    fail_once = 1;
    gui(INSTALL "<" PASSWORDS ">>", 0, 2, SCREEN_PROGRESS);
    hash_fail = 1;
    gui(INSTALL "\n" PASSWORDS "\t\n\n", 0, 1, SCREEN_PROGRESS);
    disks = 2;
    select_4kn = 1;
    gui("\xf2" INSTALL, 0, 1, SCREEN_PROGRESS);
    assert(listed_4kn && confirmed_4kn);
    /* A row click selects the clicked disk without advancing the wizard. */
    confirmed_4kn = 0;
    gui("@", 1, 0, SCREEN_DISK);
    assert(g_st.selected_disk == 1);
    gui("@>user\n" PASSWORDS ">>", 0, 1, SCREEN_PROGRESS);
    assert(confirmed_4kn);
    /* Click through the form, including a correction to the username. */
    gui("@>use:1pw:2pw:3admin:4admin:0r>>", 0, 1, SCREEN_PROGRESS);
    /* Next on an empty form must leave the fields editable by mouse. */
    gui("@>>:0user:1pw:2pw:3admin:4admin>>", 0, 1, SCREEN_PROGRESS);
    gui("@>:4@", 1, 0, SCREEN_USER); /* gap between fields preserves focus */
    assert(s_user_focus == 4);
    gui("#^", 1, 0, SCREEN_DISK); /* beside list and below last row */
    assert(g_st.selected_disk == 0);
    disks = 12;
    gui("^", 1, 0, SCREEN_DISK); /* shorter rows for a long list */
    assert(g_st.selected_disk == 11);

    /* 4Kn root capacity = (65536 - 2304 - 5) * 8 sectors. */
    disks = 2;
    image_sectors = 505817;
    gui("\xf2", 1, 0, SCREEN_DISK);
    assert(g_st.ndisks == 1 && g_st.selected_disk == 0);
    image_sectors--;
    gui("\xf2" CONFIRM, 1, 0, SCREEN_USER);
    assert(strstr(g_st.validation_error, "Not enough space"));
    encrypted = 0;
    gui("\xf2\nuser\n" PASSWORDS " \t\n\n", 0, 1, SCREEN_PROGRESS);
    image_sectors -= 8;
    encrypted = 1;
    gui("\xf2" INSTALL, 0, 1, SCREEN_PROGRESS);
    image_sectors = 1030112;
    gui(">", 1, 0, SCREEN_DISK);
    assert(!g_st.ndisks && g_st.selected_disk < 0);
    image_sectors = 0;
    gui("@>", 1, 0, SCREEN_DISK);
    assert(g_st.ndisks < 0 && g_st.selected_disk < 0);
    puts("Installer UI and retry tests passed");
    return 0;
}
