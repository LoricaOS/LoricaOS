/* LoricaOS Setup. One Lumen client; disk policy and writes live in libinstall.
 * Drawing only describes controls. Selecting the final action, never painting
 * the progress page or receiving an arrow key, commits the installation. */
#define _GNU_SOURCE
#include "admin_targets.h"
#include "libinstall.h"
#include <brand.h>
#include <controls.h>
#include <font.h>
#include <icons.h>
#include <image_load.h>
#include <lumen_client.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

enum page { WELCOME, DISK, ACCOUNT, SECURITY, REVIEW, PROGRESS, SUCCESS, FAILURE };
enum control {
    NONE, LIVE_PASSWORD, USERNAME, PASSWORD, CONFIRM, ADMIN, ADMIN_CONFIRM, ERASE,
    ENCRYPT, JOURNAL, SEPARATE, RESCAN, BACK, NEXT, DISK_ROW
};
enum { WIDTH = 760, HEIGHT = 436, RAIL = 216, X = RAIL + SP_6, BODY = WIDTH - X - SP_6,
       FOOT = HEIGHT - 68, VISIBLE_DISKS = 3, UP = 0xf1, DOWN, RIGHT, LEFT };

static struct {
    int fd;
    lumen_window_t *window;
    surface_t surface;
    glyph_ui_t form;
    enum page page;
    int dirty, authorized;
    char live_password[INSTALL_PASSWORD_MAX + 1], erase[16];
    int overflow, invalid;
    install_target_t disks[INSTALL_MAX_DEVICES];
    int selected, first, ndisks;
    install_account_t account;
    int separate, encrypted;
    install_progress_t progress;
    int percent;
    uint64_t next_progress_ms;
    char message[160], phase[96], version[32];
} ui;
static volatile sig_atomic_t quit;
static void stop(int sig) { (void)sig; quit = 1; }

static char *field_value(int id, size_t *capacity)
{
#define FIELD(key, member) case key: *capacity = sizeof(ui.member); return ui.member
    switch (id) {
    FIELD(LIVE_PASSWORD, live_password);
    FIELD(USERNAME, account.username);
    FIELD(PASSWORD, account.password);
    FIELD(CONFIRM, account.confirm);
    FIELD(ADMIN, account.admin);
    FIELD(ADMIN_CONFIRM, account.admin_confirm);
    FIELD(ERASE, erase);
    default: return NULL;
    }
#undef FIELD
}

static void message(const char *s)
{
    snprintf(ui.message, sizeof(ui.message), "%s", s ? s : "");
    if (!s) ui.invalid = NONE;
    ui.dirty = 1;
}

static void invalid(int id, const char *text)
{
    ui.form.focus = ui.invalid = id;
    message(text);
}

static void page(enum page next, int focus)
{
    ui.page = next;
    ui.form.focus = focus;
    ui.form.hover = ui.form.pressed = NONE;
    ui.erase[0] = 0;
    ui.overflow = NONE;
    message(NULL);
    dprintf(2, "[INSTALLER] screen=%d\n", next + 1);
}

static void scan(void)
{
    const char *error;
    page(DISK, RESCAN);
    ui.selected = -1;
    ui.first = 0;
    ui.ndisks = install_targets(ui.disks, &error);
    if (error) message(error);
    for (int i = 0; i < ui.ndisks; ++i) {
        if (!ui.disks[i].unavailable) {
            ui.selected = i;
            ui.form.focus = DISK_ROW + i;
            ui.first = i / VISIBLE_DISKS * VISIBLE_DISKS;
            break;
        }
    }
}

static void authorize(void)
{
    /* A trip back from disk selection does not revoke authority. Never
     * trust the navigation state or argv as proof of authorization. */
    int ready = install_admin_ready(ADMIN_GUI_INSTALLER_TARGET);
    if (ready < 0) {
        install_wipe(ui.live_password, sizeof(ui.live_password));
        message("Cannot verify disk access. Close Setup and try again.");
        return;
    }
    if (ready) {
        install_wipe(ui.live_password, sizeof(ui.live_password));
        ui.authorized = 1;
        scan();
        return;
    }
    ui.authorized = 0;
    if (!ui.live_password[0]) {
        invalid(LIVE_PASSWORD, "Enter the live administrator password.");
        return;
    }
    /* Trusted login consumes the secret over a private FD. On success it
     * reexecs this program with a clean environment, in the same process. */
    lumen_window_destroy(ui.window);
    close(ui.fd);
    char *args[] = { "gui-installer", NULL }, **argv = args;
    int argc = 1;
    install_admin_enter(ADMIN_GUI_INSTALLER_TARGET, &argc, &argv, ui.live_password);
    install_wipe(ui.live_password, sizeof(ui.live_password));
    _exit(1);
}

static void back(void)
{
    switch (ui.page) {
    case WELCOME: case SUCCESS: case FAILURE: quit = 1; break;
    case DISK: page(WELCOME, NEXT); break;
    case ACCOUNT:
        install_wipe(&ui.account, sizeof(ui.account));
        ui.account.encrypted = 1;
        ui.separate = 0;
        scan();
        break;
    case SECURITY:
        install_wipe(ui.account.admin, sizeof(ui.account.admin));
        install_wipe(ui.account.admin_confirm, sizeof(ui.account.admin_confirm));
        page(ACCOUNT, USERNAME);
        break;
    case REVIEW: page(SECURITY, NEXT); break;
    case PROGRESS: break;
    }
}

static void text(int x, int y, int w, int size, const char *s, uint32_t ink)
{
    glyph_ui_text(&ui.form, (glyph_rect_t){x,y,w,size+4}, size, GLYPH_LEFT, s, ink);
}

/* Cache only the visible wallpaper strip, at the actual display scale. */
static void rail(void)
{
    static const char *const names[] = { "Welcome", "Storage", "Account",
                                         "Security", "Review", "Installation" };
    glyph_ui_t *u = &ui.form;
    surface_t *s = &ui.surface;
    int width = glyph_px(u, RAIL);
    static surface_t tile;
    static int branded, light;
    if (tile.w != width || tile.h != s->h || light != glyph_theme_light()) {
        free(tile.buf);
        light = glyph_theme_light();
        branded = 0;
        tile = (surface_t){malloc((size_t)width * s->h * 4), width, s->h, width};
        if (tile.buf) {
            draw_gradient_v(&tile, 0, 0, width, tile.h, 0x303567, 0x0c1426);
            glyph_pixbuf_t picture;
            if (!glyph_pixbuf_load_file(glyph_theme_wallpaper_path(0, light), &picture)) {
                int64_t w = (int64_t)picture.w * tile.h / picture.h;
                if (w >= width && w <= 8192)
                    draw_blit_scaled(&tile, -(w-width)*3/4, 0, w, tile.h,
                                     picture.px, picture.w, picture.h);
                glyph_pixbuf_free(&picture);
            }
            draw_blend_rect(&tile, 0, 0, width, tile.h, 0x0a1230, light ? 177 : 133);
            branded = glyph_draw_wordmark(&tile, "/usr/share/logo.raw", glyph_px(u, 23),
                                          glyph_px(u, 30), glyph_px(u, 160));
        }
    }
    if (tile.buf) draw_blit(s, 0, 0, tile.buf, tile.w, tile.h);
    else draw_fill_rect(s, 0, 0, width, s->h, 0x171932);
    if (!branded) {
        glyph_icon_draw(s, "LoricaOS", "LoricaOS", glyph_px(u, 23), glyph_px(u, 25), glyph_px(u, 40));
        text(72, 30, 136, 25, "LoricaOS", 0xffffff);
    }
    int current = ui.page < PROGRESS ? ui.page : PROGRESS;
    for (int i = 0; i <= PROGRESS; ++i) {
        int cy = 110 + i * 45;
        int past = i < current || ui.page == SUCCESS;
        int active = i == current;
        if (active) {
            glyph_rect_t a = glyph_pixels(u, (glyph_rect_t){14,cy-19,RAIL-28,38});
            draw_blend_rounded_rect(s, a.x,a.y,a.w,a.h,glyph_px(u,R_MD),0xffffff,44);
        }
        if (i != PROGRESS)
            glyph_ui_box(u, (glyph_rect_t){41,cy+14,1,17}, 0, past ? 0x86e5d6 : 0x8a8eaa);
        glyph_rect_t dot = {30,cy-11,22,22};
        if (past || active) glyph_ui_box(u, dot, 11, past ? 0x97f1de : 0xffffff);
        else glyph_ui_outline(u, dot, 11, 1, 0xc0c5df);
        if (past) glyph_ui_symbol(u, (glyph_rect_t){33,cy-8,16,16}, GLYPH_CHECK, 0x123846);
        else {
            char number[] = { '1' + i, 0 };
            glyph_ui_text(u, dot, GLYPH_SMALL, GLYPH_CENTER, number, active ? 0x151934 : 0xffffff);
        }
        text(65, cy-11, 132, 18, names[i], active ? 0xffffff : 0xe1e4ff);
    }
    text(29, HEIGHT-43, RAIL-45, GLYPH_SMALL, ui.version, 0xc5cbe6);
}

static void heading(const char *title, const char *subtitle)
{
    text(X, 21, BODY, GLYPH_HEADING, title, ui.form.colors.ink);
    text(X, 65, BODY, GLYPH_BODY, subtitle, ui.form.colors.muted);
}

static void field(int id, int x, int y, int width, const char *label, const char *hint)
{
    size_t cap;
    int flags = (id == USERNAME || id == ERASE) ? 0 : GLYPH_SECRET;
    if (ui.invalid == id) flags |= GLYPH_INVALID;
    text(x, y, width, GLYPH_BODY, label, ui.form.colors.ink);
    glyph_ui_field(&ui.form, id, (glyph_rect_t){x,y+26,width,40}, flags, field_value(id,&cap), hint,
                   id == USERNAME ? GLYPH_USER : id == ERASE ? GLYPH_DISK : GLYPH_LOCK);
}

static void storage(void)
{
    glyph_ui_t *u = &ui.form;
    glyph_colors_t p = u->colors;
    heading("Choose a disk", "Setup uses the entire disk. Nothing is written until you confirm.");
    for (int i = ui.first; i < ui.ndisks && i < ui.first + VISIBLE_DISKS; ++i) {
        int y = 104 + 60 * (i - ui.first);
        const install_target_t *t = &ui.disks[i];
        int selected = i == ui.selected;
        glyph_rect_t row = {X,y,BODY,52};
        glyph_widget_state_t state = glyph_ui_add(u, DISK_ROW+i, row, t->unavailable ? GLYPH_DISABLED : 0);
        glyph_ui_box(u, row, R_MD, selected ? p.tint : state == GLYPH_WS_HOVER ? THEME_HOVER : p.raised);
        if (selected) glyph_ui_outline(u, row, R_MD, u->focus == DISK_ROW+i ? 2 : 1, p.accent);
        glyph_ui_symbol(u, (glyph_rect_t){X+14,y,26,52}, GLYPH_DISK, selected ? p.accent : p.muted);
        text(X+54, y+4, BODY-170, GLYPH_BODY, t->disk.name, p.ink);
        text(X+54, y+26, BODY-148, GLYPH_SMALL, t->unavailable ? t->unavailable :
             t->existing ? "Existing LoricaOS installation" :
             t->disk.block_size == 4096 ? "4 KiB sectors" : "512-byte sectors",
             t->unavailable || t->existing ? THEME_WARN : p.muted);
        char size[32];
        install_size(size, sizeof(size), t->disk.block_count * t->disk.block_size);
        glyph_ui_text(u, (glyph_rect_t){X+BODY-116,y,100,52}, GLYPH_BODY, GLYPH_RIGHT, size, p.ink);
    }
    if (ui.ndisks <= 0) {
        glyph_ui_symbol(u, (glyph_rect_t){X,140,48,48}, GLYPH_DISK, p.muted);
        text(X+64, 139, BODY-64, 21, "No disk available", p.ink);
        text(X+64, 169, BODY-64, GLYPH_BODY, "Check the connection and rescan.", p.muted);
    }
    glyph_ui_button(u, RESCAN, (glyph_rect_t){X,291,100,36}, GLYPH_NEUTRAL, 0,
                    "Rescan", GLYPH_BODY, GLYPH_NONE);
    if (ui.ndisks > VISIBLE_DISKS) {
        char range[64];
        int last = ui.first + VISIBLE_DISKS;
        snprintf(range, sizeof(range), "%d–%d of %d   /   Scroll for more", ui.first+1,
                 last > ui.ndisks ? ui.ndisks : last, ui.ndisks);
        text(X+120, 299, BODY-120, GLYPH_SMALL, range, p.muted);
    }
}

static void row(int y, const char *label, const char *value)
{
    text(X, y, 146, 16, label, ui.form.colors.muted);
    text(X+148, y, BODY-148, 16, value, ui.form.colors.ink);
}

static void review(void)
{
    const install_target_t *t = &ui.disks[ui.selected];
    char size[32], disk[96], label[96];
    install_size(size, sizeof(size), t->disk.block_count * t->disk.block_size);
    snprintf(disk, sizeof(disk), "%s  /  %s%s", t->disk.name, size,
             t->existing ? "  /  Existing LoricaOS" : "");
    heading("Review installation", "Check the destination carefully. Installed systems require UEFI.");
    row(94, "Erase entire disk", disk);
    row(118, "Partition layout", ui.account.journaled ?
        "GPT   /   8 MiB EFI   /   ext3 up to 2 TiB" :
        "GPT   /   8 MiB EFI   /   ext2 up to 2 TiB");
    row(142, "Extra space", "Space beyond the filesystem limit is unused.");
    row(166, "Account", ui.account.username);
    row(190, "Admin password", ui.separate ? "Separate password" : "Same as initial login");
    row(214, "Disk unlock", ui.account.encrypted ? "Keep the original account password." : "Off   /   Not encrypted");
    text(X, 245, BODY, GLYPH_BODY, "All data on this disk will be lost. This cannot be undone.", ui.form.colors.error);
    snprintf(label, sizeof(label), "Type %s to confirm erasure", t->disk.name);
    field(ERASE, X, 274, BODY, label, "");
}

static void render(void)
{
    if (!ui.dirty) return;
    ui.dirty = 0;
    glyph_ui_t *u = &ui.form;
    glyph_ui_begin_glass(u, &ui.surface, WIDTH);
    glyph_colors_t p = u->colors;
    glyph_ui_box(u, (glyph_rect_t){0,0,WIDTH,HEIGHT}, 0, p.canvas);
    rail();
    const char *previous = "Back", *next = "Continue";
    int enabled = 1;
    switch (ui.page) {
    case WELCOME:
        heading("Install LoricaOS", "Set up a new system on a UEFI computer.");
        glyph_ui_box(u, (glyph_rect_t){X,112,BODY,80}, R_LG, p.tint);
        glyph_ui_symbol(u, (glyph_rect_t){X+18,112,34,80}, GLYPH_LOCK, p.accent);
        text(X+70, 127, BODY-80, 20, "Administrator access", p.ink);
        text(X+70, 156, BODY-80, 16, "Required to list disks and install the system.", p.muted);
        if (ui.authorized) text(X, 220, BODY, GLYPH_BODY, "Disk access authorized.", p.ink);
        else {
            field(LIVE_PASSWORD, X, 218, BODY, "Live administrator password", "Enter password");
            text(X, 295, BODY, 16, "The default live ISO password is administrator.", p.muted);
            next = "Authorize";
        }
        previous = "Cancel";
        break;
    case DISK:
        storage();
        enabled = ui.selected >= 0;
        break;
    case ACCOUNT:
        heading("Create your account", "Use this account to sign in after installation.");
        field(USERNAME, X, 102, BODY, "Username", "Lowercase letters, numbers, _ or -");
        field(PASSWORD, X, 185, BODY, "Account password", "Choose a password");
        field(CONFIRM, X, 268, BODY, "Confirm password", "Enter it again");
        break;
    case SECURITY:
        heading("Protect your system", "Choose how to unlock the disk and approve admin actions.");
        glyph_ui_switch(u, ENCRYPT, (glyph_rect_t){X,90,BODY,36},
                        "Encrypt the system partition", ui.account.encrypted);
        text(X, 129, BODY, 16, ui.account.encrypted ? "Keep your original login password to unlock at boot." :
             "Files on this disk will not be encrypted.", ui.account.encrypted ? p.muted : THEME_WARN);
        glyph_ui_switch(u, JOURNAL, (glyph_rect_t){X,157,BODY,36},
                        "Use an ext3 journal (experimental)",ui.account.journaled);
        text(X,196,BODY,16,ui.account.journaled ?
             "Recover interrupted writes at boot. Uses 4 MiB." :
             "Default: ext2, without a journal.",p.muted);
        glyph_ui_switch(u, SEPARATE, (glyph_rect_t){X,226,BODY,36},
                        "Use a separate admin password", ui.separate);
        if (ui.separate) {
            field(ADMIN, X, 267, BODY/2-8, "Admin password", "");
            field(ADMIN_CONFIRM, X+BODY/2+8, 267, BODY/2-8, "Confirm admin password", "");
        } else text(X, 266, BODY, GLYPH_BODY, "Your account password will also authorize admin actions.", p.muted);
        next = "Review";
        break;
    case REVIEW:
        review();
        enabled = !ui.overflow && install_confirmed(&ui.disks[ui.selected], ui.erase);
        next = "Erase and install";
        break;
    case PROGRESS: {
        heading("Installing LoricaOS", "Keep this computer powered on until Setup finishes.");
        char pct[12];
        snprintf(pct, sizeof(pct), "%d%%", ui.percent);
        text(X, 190, BODY-60, GLYPH_LABEL, ui.phase, p.ink);
        glyph_ui_text(u, (glyph_rect_t){X+BODY-60,190,60,23}, GLYPH_BODY, GLYPH_RIGHT, pct, p.ink);
        glyph_ui_progress(u, (glyph_rect_t){X,231,BODY,8}, ui.percent);
        text(X, 253, BODY, 16, "Progress for this step", p.muted);
        next = previous = NULL;
        break;
    }
    case SUCCESS: {
        char size[32];
        install_size(size, sizeof(size), ui.progress.filesystem_bytes);
        heading("Installation complete", "Your system files and UEFI boot files have been verified.");
        glyph_ui_symbol(u, (glyph_rect_t){X,115,52,52}, GLYPH_CHECK, THEME_OK);
        row(195, "Installed on", ui.disks[ui.selected].disk.name);
        row(225, "Filesystem size", size);
        text(X, 274, BODY, GLYPH_BODY, "Remove the live media and start from the installed disk.", p.ink);
        if (ui.encrypted)
            text(X, 304, BODY, 16, "Use your original account password to unlock the disk at boot.", p.muted);
        previous = "Close";
        next = "Restart";
        break;
    }
    case FAILURE:
        heading("Installation stopped", ui.progress.writes_started ?
                "The disk may be incomplete. Do not boot from it." : "No disk was changed.");
        text(X, 142, BODY, GLYPH_LABEL, ui.phase, p.ink);
        text(X, 195, BODY, GLYPH_BODY, "Check the disk and media, then start over to retry.", p.muted);
        previous = "Close";
        next = "Start over";
        break;
    }
    if (ui.message[0]) {
        glyph_ui_symbol(u, (glyph_rect_t){X,343,17,20}, GLYPH_WARNING, p.error);
        text(X+24, 343, BODY-24, GLYPH_SMALL, ui.message, p.error);
    }
    glyph_ui_box(u, (glyph_rect_t){RAIL,FOOT,WIDTH-RAIL,1}, 0, p.line);
    if (previous) glyph_ui_button(u, BACK, (glyph_rect_t){X,FOOT+14,102,40}, GLYPH_NEUTRAL,
                                  0, previous, GLYPH_BODY, ui.page > WELCOME && ui.page < PROGRESS ?
                                  GLYPH_BACK : GLYPH_NONE);
    if (next) glyph_ui_button(u, NEXT, (glyph_rect_t){X+BODY-164,FOOT+14,164,40},
                              ui.page == REVIEW ? GLYPH_DANGER : GLYPH_PRIMARY,
                              enabled ? 0 : GLYPH_DISABLED, next, GLYPH_BODY,
                              ui.page == REVIEW ? GLYPH_WARNING : GLYPH_NONE);
    lumen_window_present(ui.window);
}

static void on_step(const char *label, void *ctx)
{
    (void)ctx;
    snprintf(ui.phase, sizeof(ui.phase), "%s", label);
    dprintf(2, "[INSTALLER] step=%s\n", label);
    ui.percent = 0;
    ui.next_progress_ms = 0;
    ui.dirty = 1;
    render();
}

static void on_progress(int percent, void *ctx)
{
    (void)ctx;
    if (percent == ui.percent) return;
    /* Rendering the whole wizard for every percentage point can cost
     * more than the copy. Never defer a phase change or its completion. */
    struct timespec now;
    if (percent < 100 && clock_gettime(CLOCK_MONOTONIC, &now) == 0) {
        uint64_t ms = (uint64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
        if (ms < ui.next_progress_ms) return;
        ui.next_progress_ms = ms + 50;
    }
    ui.percent = percent;
    ui.dirty = 1;
    render();
}

static void on_error(const char *reason, void *ctx)
{
    (void)ctx;
    message(reason);
    dprintf(2, "[INSTALLER] error=%s\n", reason);
}

static void commit(void)
{
    if (ui.page != REVIEW || ui.selected < 0 || ui.selected >= ui.ndisks) return;
    const install_target_t *target = &ui.disks[ui.selected];
    if (!install_confirmed(target, ui.erase)) {
        invalid(ERASE, "Enter the exact disk name shown above.");
        return;
    }
    ui.encrypted = ui.account.encrypted;
    ui.progress = (install_progress_t){ .on_step = on_step, .on_progress = on_progress,
                                        .on_error = on_error };
    ui.page = PROGRESS;
    ui.form.focus = ui.form.hover = ui.form.pressed = NONE;
    message(NULL);
    int rc = install_run_all(target, ui.erase, &ui.account, &ui.progress);
    ui.erase[0] = 0;
    ui.page = rc ? FAILURE : SUCCESS;
    ui.form.focus = BACK; /* buffered Enter must never restart the machine */
    ui.dirty = 1;
    dprintf(2, "[INSTALLER] %s\n", rc ? "failed" : "done");
    /* The copy is synchronous. Discard input queued while controls were
     * absent, including the release of the confirmation click. */
    lumen_event_t ev;
    while (lumen_poll_event(ui.fd, &ev) > 0) {}
}

static void advance(void)
{
    const char *error;
    if (ui.overflow) {
        invalid(ui.overflow, "Input too long. Press Backspace to shorten the highlighted field.");
        return;
    }
    switch (ui.page) {
    case WELCOME: authorize(); break;
    case DISK:
        if (ui.selected >= 0 && ui.selected < ui.ndisks)
            page(ACCOUNT, USERNAME);
        break;
    case ACCOUNT: case SECURITY:
        if (ui.page == SECURITY && ui.separate && !ui.account.admin[0]) {
            invalid(ADMIN, "Enter an admin password or turn off the separate password.");
            break;
        }
        error = install_validate_account(&ui.account);
        if (error) {
            int id = ui.page == SECURITY ? ADMIN_CONFIRM :
                     !install_username_valid(ui.account.username) || !strcmp(ui.account.username, "wheel") ?
                     USERNAME : !ui.account.password[0] ? PASSWORD : CONFIRM;
            invalid(id, error);
        } else if (ui.page == ACCOUNT) page(SECURITY, ENCRYPT);
        else {
            page(REVIEW, ERASE);
            dprintf(2, "[INSTALLER] review disk=%s encrypted=%d journal=%d\n",
                    ui.disks[ui.selected].disk.name, ui.account.encrypted,ui.account.journaled);
        }
        break;
    case REVIEW: commit(); break;
    case FAILURE:
        ui.account.encrypted = 1;
        ui.separate = 0;
        scan();
        break;
    case SUCCESS:
        if (lumen_invoke(ui.fd, "reboot") == 0) quit = 1;
        else message("Restart failed. Use the desktop menu to restart.");
        break;
    case PROGRESS: break;
    }
}

static void activate(int id)
{
    if (!id) return;
    if (ui.overflow && id != BACK && id != ui.overflow) {
        invalid(ui.overflow, "Input too long. Press Backspace to shorten the highlighted field.");
        return;
    }
    ui.form.focus = id;
    ui.dirty = 1;
    if (id == NEXT) advance();
    else if (id == BACK) back();
    else if (id == RESCAN) scan();
    else if (id == ENCRYPT) ui.account.encrypted ^= 1;
    else if (id == JOURNAL) ui.account.journaled ^= 1;
    else if (id == SEPARATE) {
        ui.separate ^= 1;
        install_wipe(ui.account.admin, sizeof(ui.account.admin));
        install_wipe(ui.account.admin_confirm, sizeof(ui.account.admin_confirm));
        message(NULL);
        if (ui.separate) ui.form.focus = ADMIN;
    } else if (id >= DISK_ROW) {
        ui.selected = id - DISK_ROW;
        if (ui.selected < ui.first) ui.first = ui.selected;
        if (ui.selected >= ui.first + VISIBLE_DISKS) ui.first = ui.selected - VISIBLE_DISKS + 1;
    }
}

static void cycle(int direction)
{
    int id = glyph_ui_cycle(&ui.form, direction);
    if (id >= DISK_ROW) ui.selected = id - DISK_ROW;
    ui.dirty = 1;
}

static void select_disk(int direction)
{
    for (int i = ui.selected + direction; i >= 0 && i < ui.ndisks; i += direction)
        if (!ui.disks[i].unavailable) { activate(DISK_ROW + i); return; }
}

static void key(unsigned char c)
{
    if (c == 27 || c == LEFT) { back(); return; }
    if (ui.overflow && c != 8 && c != 127) return;
    if (c == RIGHT) {
        if (ui.page == DISK || ui.page == ACCOUNT || ui.page == SECURITY) advance();
        return;
    }
    if (c == UP || c == DOWN) {
        int direction = c == UP ? -1 : 1;
        if (ui.page == DISK) select_disk(direction);
        else cycle(direction);
        return;
    }
    if (c == '\t') { cycle(1); return; }
    size_t cap = 0;
    int id = ui.form.focus;
    char *value = field_value(id, &cap);
    if (c == '\n' || c == '\r') {
        if (id == USERNAME || id == PASSWORD || id == ADMIN) cycle(1);
        else if (id == ENCRYPT || id == JOURNAL || id == SEPARATE || id >= DISK_ROW ||
                 id == CONFIRM || id == ADMIN_CONFIRM || id == LIVE_PASSWORD)
            advance();
        else if (id == ERASE) {
            if (install_confirmed(&ui.disks[ui.selected], ui.erase)) ui.form.focus = NEXT;
            else invalid(ERASE, "Enter the exact disk name shown above.");
        } else activate(id);
        ui.dirty = 1;
        return;
    }
    if (!value) {
        if (c == ' ' && id != NEXT) activate(id);
        return;
    }
    size_t len = strlen(value);
    if (c == 8 || c == 127) {
        if (len) value[len - 1] = 0;
        ui.overflow = NONE;
    } else if (c >= 32 && c < 127) {
        if (len + 1 >= cap) {
            ui.overflow = id;
            invalid(id, "Input too long. Press Backspace to shorten it.");
            return;
        }
        value[len] = (char)c;
        value[len + 1] = 0;
    } else return;
    message(NULL);
}

static void mouse(const lumen_event_t *ev)
{
    int hover = ui.form.hover, pressed = ui.form.pressed;
    int clicked = glyph_ui_pointer(&ui.form, ev->mouse.x, ev->mouse.y,
                                   ev->mouse.evtype, ev->mouse.buttons);
    if (hover != ui.form.hover || pressed != ui.form.pressed) ui.dirty = 1;
    if (ev->mouse.evtype == LUMEN_MOUSE_WHEEL && ui.page == DISK)
        select_disk(ev->mouse.scroll > 0 ? -1 : 1);
    else if (clicked) activate(clicked);
}

int main(int argc, char **argv)
{
    int ready = install_admin_ready(ADMIN_GUI_INSTALLER_TARGET);
    if (ready < 0) return 1;
    if (argc > 1 && !strcmp(argv[1], ADMIN_READY_MARKER) &&
        install_admin_enter(ADMIN_GUI_INSTALLER_TARGET, &argc, &argv, NULL)) return 1;
    ui.fd = lumen_connect_retry();
    if (ui.fd < 0) return 1;
    ui.window = lumen_window_create_ex(ui.fd, "Install LoricaOS", WIDTH, HEIGHT,
                                       LUMEN_WIN_FLAG_ADAPTIVE | LUMEN_WIN_FLAG_GLASS);
    if (!ui.window) { close(ui.fd); return 1; }
    ui.surface = (surface_t){ ui.window->backbuf, ui.window->w, ui.window->h, ui.window->stride };
    font_init();
    FILE *version = fopen("/etc/lorica-version", "r");
    char ver[20] = "";
    if (version) {
        if (fgets(ver, sizeof(ver), version)) ver[strcspn(ver, "\r\n")] = 0;
        fclose(version);
    }
    snprintf(ui.version, sizeof(ui.version), "LoricaOS  %s", ver);
    signal(SIGTERM, stop);
    ui.authorized = ready;
    ui.account.encrypted = 1;
    if (ready) scan();
    else page(WELCOME, LIVE_PASSWORD);
    render();
    dprintf(2, "[LUMEN] installer ready\n");
    while (!quit) {
        lumen_event_t ev;
        int rc = lumen_wait_event(ui.fd, &ev, 250);
        if (rc < 0) break;
        if (!rc) continue;
        if (ev.type == LUMEN_EV_CLOSE_REQUEST) break;
        if (ev.type == LUMEN_EV_THEME) {
            glyph_theme_load();
            ui.dirty = 1;
        }
        if (ev.type == LUMEN_EV_KEY && ev.key.pressed) key((unsigned char)ev.key.keycode);
        if (ev.type == LUMEN_EV_MOUSE) mouse(&ev);
        render();
    }
    install_wipe(&ui.account, sizeof(ui.account));
    install_wipe(ui.live_password, sizeof(ui.live_password));
    lumen_window_destroy(ui.window);
    close(ui.fd);
    if (ui.page < PROGRESS && !ui.progress.writes_started)
        dprintf(2, "[INSTALLER] cancelled\n");
    return 0;
}
