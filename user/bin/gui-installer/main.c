/* LoricaOS Setup. One Lumen client; disk policy and writes live in libinstall.
 * Drawing only describes controls. Selecting the final action, never painting
 * the progress page or receiving an arrow key, commits the installation. */
#define _GNU_SOURCE
#include "admin_targets.h"
#include "libinstall.h"
#include "music.h"
#include "hardware.h"
#include "scene.h"
#include <controls.h>
#include <font.h>
#include <lumen_client.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

enum page { WELCOME, DISK, ACCOUNT, SECURITY, REVIEW, PROGRESS, SUCCESS, FAILURE };
enum control {
    NONE, USERNAME, PASSWORD, CONFIRM, ADMIN, ADMIN_CONFIRM, ERASE,
    ENCRYPT, JOURNAL, SEPARATE, RESCAN, BACK, NEXT, DISK_ROW
};
enum { WIDTH = 760, HEIGHT = 436, RAIL = 216, X = RAIL + SP_6, BODY = WIDTH - X - SP_6,
       FOOT = HEIGHT - 68, VISIBLE_DISKS = 3, UP = 0xf1, DOWN, RIGHT, LEFT };

static struct {
    int fd;
    lumen_window_t *window;
    surface_t screen, surface;
    int left, top, music, music_pressed, hardware;
    glyph_ui_t form;
    enum page page;
    int dirty;
    char erase[16];
    int overflow, invalid;
    install_target_t disks[INSTALL_MAX_DEVICES];
    int selected, first, ndisks;
    install_account_t account;
    char login[sizeof(((install_account_t *)0)->username)]; /* Display name only after account wipe. */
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

static void rail(void)
{
    static const char *const names[] = { "Welcome", "Storage", "Account",
                                         "Security", "Review", "Installation" };
    glyph_ui_t *u = &ui.form;
    surface_t *s = &ui.surface;
    /* The landscape is already underneath the panel. Keep the foreground
     * controls opaque and let the same view continue through the rail. */
    int r = glyph_px(u, R_LG);
    draw_blend_rounded_rect(s, 0,0,glyph_px(u,RAIL)+r,s->h,r,0x101732,195);
    int current = ui.page < PROGRESS ? ui.page : PROGRESS;
    char count[32];
    snprintf(count,sizeof(count),"Step %d of %d",current+1,PROGRESS+1);
    glyph_ui_heading(u, (glyph_rect_t){29,25,RAIL-38,39}, 24, GLYPH_LEFT, count, 0xffdbb4);
    for (int i = 0; i <= PROGRESS; ++i) {
        int cy = 110 + i * 45;
        int past = i < current;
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
    heading("Choose a disk", "Setup erases the entire disk only after you confirm.");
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
        text(X+64, 139, BODY-64, 21, ui.ndisks < 0 ? "Disk scan failed" : "No supported disks", p.ink);
        text(X, 201, BODY, GLYPH_BODY, ui.message, p.muted);
    }
    glyph_ui_button(u, RESCAN, (glyph_rect_t){X,291,100,36}, GLYPH_NEUTRAL, 0,
                    "Rescan", GLYPH_BODY, GLYPH_NONE);
    if (ui.ndisks > VISIBLE_DISKS) {
        char range[64];
        int last = ui.first + VISIBLE_DISKS;
        snprintf(range, sizeof(range), "%d–%d of %d   /   Scroll for more", ui.first+1,
                 last > ui.ndisks ? ui.ndisks : last, ui.ndisks);
        text(X+120, 299, BODY-120, GLYPH_SMALL, range, p.muted);
    } else if (ui.ndisks > 0 && ui.selected < 0) {
        text(X+120, 299, BODY-120, GLYPH_SMALL, "No eligible disk. Check the reason above.", p.muted);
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
    heading("Review installation", t->bios ? "Check the disk name and size. Boot with UEFI or BIOS."
                                           : "Check the disk name and size. UEFI is required.");
    row(94, "Erase entire disk", disk);
    row(118, "Partition layout", ui.account.journaled ?
        "GPT   /   8 MiB EFI   /   ext3 up to 2 TiB" :
        "GPT   /   8 MiB EFI   /   ext2 up to 2 TiB");
    row(142, "Extra space", "Space beyond 2 TiB stays unused.");
    row(166, "Account", ui.account.username);
    row(190, "Admin password", ui.separate ? "Separate password" : "Same as initial login");
    row(214, "Disk unlock", ui.account.encrypted ? "Original account password" : "Off   /   Not encrypted");
    text(X, 245, BODY, GLYPH_BODY, "All data on this disk will be lost. This cannot be undone.", ui.form.colors.error);
    snprintf(label, sizeof(label), "Type %s to confirm erasure", t->disk.name);
    field(ERASE, X, 274, BODY, label, "");
    if (!ui.message[0] && install_confirmed(t, ui.erase))
        text(X, 343, BODY, GLYPH_SMALL, ui.form.focus == NEXT ?
             "Press Enter to erase this disk and install LoricaOS." :
             "Name matches. Click Erase and install or press Enter to focus it.", ui.form.colors.muted);
}

static void failure(void)
{
    glyph_colors_t p = ui.form.colors;
    heading("Installation stopped", ui.progress.writes_started ?
            "The disk may be incomplete. Do not boot from it." : "No disk was changed.");
    row(110, "Disk", ui.disks[ui.selected].disk.name);
    text(X, 138, BODY, GLYPH_BODY, ui.phase, p.muted);
    /* Keep the full error and its remedy visible, even on small displays. */
    const char *s = ui.message[0] ? ui.message : "Setup could not finish.";
    for (int y = 190; *s && y < 290; y += 25) {
        char line[sizeof(ui.message)];
        const char *end = font_fit(g_font_ui, glyph_px(&ui.form, GLYPH_BODY), s,
                                   glyph_px(&ui.form, BODY), sizeof(line)-1, 0, 0);
        if (*end) {
            const char *word = end;
            while (word > s && *word != ' ') --word;
            if (word > s) end = word;
        }
        snprintf(line, sizeof(line), "%.*s", (int)(end-s), s);
        text(X, y, BODY, GLYPH_BODY, line, p.error);
        s = end + (*end == ' ');
    }
    text(X, 312, BODY, GLYPH_BODY, "Start over to rescan disks and reenter your details.", p.muted);
}

static void render(void)
{
    if (!ui.dirty) return;
    ui.dirty = 0;
    glyph_ui_t *u = &ui.form;
    ui.music = installer_music_state();
    int light = ui.page == SUCCESS ? 100 :
               (ui.page == PROGRESS || ui.page == FAILURE) ? ui.percent : 0;
    scene_paint(&ui.screen,light,ui.hardware && ui.music==0 ? -2 : ui.music);
    if (ui.hardware) {
        ui.left=(ui.screen.w-ui.surface.w)/2;
        ui.top=(ui.screen.h-ui.surface.h)/2;
        glyph_ui_begin(u,&ui.surface,WIDTH);
        hardware_view(u);
        lumen_window_present(ui.window);
        return;
    }
    if (ui.page == WELCOME || ui.page == PROGRESS || ui.page == SUCCESS) {
        ui.left = ui.top = 0;
        glyph_ui_begin(u, &ui.screen, ui.screen.w * 800 / ui.screen.h);
        if (ui.page == PROGRESS) {
            scene_install(u, ui.phase, ui.percent);
        } else {
            if (ui.page == WELCOME) scene_welcome(u, ui.version);
            else {
                char size[32];
                install_size(size, sizeof(size), ui.progress.filesystem_bytes);
                scene_complete(u, ui.disks[ui.selected].disk.name, size, ui.encrypted, ui.login,
                               ui.progress.bios_installed);
            }
            scene_buttons(u, BACK, NEXT, ui.page == SUCCESS);
            if (ui.page==WELCOME)
                glyph_ui_button(u,HW_OPEN,(glyph_rect_t){u->width/12,u->height/2+160,302,43},
                                GLYPH_NEUTRAL,0,"Hardware check    H",18,GLYPH_DISPLAY);
            if (ui.message[0]) text(u->width/12, 648, u->width/2, GLYPH_BODY,
                                    ui.message, 0xffdbb4);
        }
        lumen_window_present(ui.window);
        return;
    }
    /* Keep the regular controls at their original logical size. Pointer
     * events are translated into this centered viewport before hit testing. */
    ui.left = (ui.screen.w - ui.surface.w)/2;
    ui.top = (ui.screen.h - ui.surface.h)/2;
    glyph_ui_begin(u, &ui.surface, WIDTH);
    glyph_colors_t p = u->colors;
    rail();
    glyph_ui_box(u, (glyph_rect_t){RAIL,0,WIDTH-RAIL,HEIGHT}, R_LG, p.canvas);
    glyph_ui_box(u, (glyph_rect_t){RAIL,0,R_LG,HEIGHT}, 0, p.canvas);
    const char *previous = "Back", *next = "Continue";
    int enabled = 1;
    switch (ui.page) {
    case WELCOME: case PROGRESS: case SUCCESS: return;
    case DISK:
        storage();
        enabled = ui.selected >= 0;
        break;
    case ACCOUNT:
        heading("Create your account", "Use this account to sign in after installation.");
        field(USERNAME, X, 102, BODY, "Username", "Start with a lowercase letter or _");
        field(PASSWORD, X, 185, BODY, "Account password", "1 to 63 printable ASCII characters");
        field(CONFIRM, X, 268, BODY, "Confirm password", "Enter it again");
        break;
    case SECURITY:
        heading("Protect your system", "Press Space to change a switch or Enter to review.");
        glyph_ui_switch(u, ENCRYPT, (glyph_rect_t){X,90,BODY,36},
                        "Encrypt the system partition", ui.account.encrypted);
        text(X, 129, BODY, 16, ui.account.encrypted ? "Boot always uses your original account password." :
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
        } else text(X, 266, BODY, GLYPH_BODY, "Admin actions use your initial account password.", p.muted);
        next = "Review";
        break;
    case REVIEW:
        review();
        enabled = !ui.overflow && install_confirmed(&ui.disks[ui.selected], ui.erase);
        next = "Erase and install";
        break;
    case FAILURE:
        failure();
        previous = "Close";
        next = "Start over";
        break;
    }
    if (ui.message[0] && ui.page != FAILURE && ui.page != DISK) {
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

/* During synchronous writes, consume only music controls. A queued Enter or
 * click must never activate a control on the next page. */
static int music_event(const lumen_event_t *ev)
{
    int toggle = 0;
    if (ev->type == LUMEN_EV_KEY && ev->key.pressed &&
        (ev->key.keycode == 'm' || ev->key.keycode == 'M') &&
        (ui.page == WELCOME || ui.page == DISK || ui.page == PROGRESS || ui.page == SUCCESS))
        toggle = 1;
    if (ev->type == LUMEN_EV_MOUSE) {
        int hit = scene_music_hit(ev->mouse.x, ev->mouse.y);
        if (ev->mouse.evtype == LUMEN_MOUSE_DOWN && (ev->mouse.buttons & 1)) {
            ui.music_pressed = hit;
            if (hit) return 1;
        }
        if (ev->mouse.evtype == LUMEN_MOUSE_UP && ui.music_pressed) {
            ui.music_pressed = 0;
            if (!hit) return 1;
            toggle = 1;
        }
    }
    if (toggle) {
        installer_music_toggle();
        ui.dirty = 1;
    }
    return toggle;
}

static void show_progress(void)
{
    lumen_event_t ev;
    for (int i = 0; i < 32 && lumen_poll_event(ui.fd, &ev) > 0; ++i)
        music_event(&ev);
    if (ui.progress.image_bytes) {
        /* Full daylight requires the final sync to succeed. */
        int percent = (int)(ui.progress.verified_bytes * 100 / ui.progress.image_bytes);
        if (percent > 99) percent = 99;
        if (ui.percent != percent) ui.dirty = 1;
        ui.percent = percent;
    }
    if (ui.music != installer_music_state()) ui.dirty = 1;
    if (ui.dirty) {
        dprintf(2, "[INSTALLER] sunrise=%d\n", ui.percent);
        render();
    }
}

static void on_step(const char *label, void *ctx)
{
    (void)ctx;
    snprintf(ui.phase, sizeof(ui.phase), "%s", label);
    dprintf(2, "[INSTALLER] step=%s\n", label);
    ui.next_progress_ms = 0;
    ui.dirty = 1;
    show_progress();
}

static void on_progress(int percent, void *ctx)
{
    (void)ctx;
    struct timespec now;
    if (percent < 100 && clock_gettime(CLOCK_MONOTONIC, &now) == 0) {
        uint64_t ms = (uint64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
        if (ms < ui.next_progress_ms) return;
        ui.next_progress_ms = ms + 50;
    }
    show_progress();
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
    snprintf(ui.login, sizeof(ui.login), "%s", ui.account.username);
    ui.phase[0] = 0;
    ui.progress = (install_progress_t){ .on_step = on_step, .on_progress = on_progress,
                                        .on_error = on_error };
    ui.page = PROGRESS;
    ui.percent = 0;
    ui.form.focus = ui.form.hover = ui.form.pressed = NONE;
    message(NULL);
    int rc = install_run_all(target, ui.erase, &ui.account, &ui.progress);
    ui.erase[0] = 0;
    ui.page = rc ? FAILURE : SUCCESS;
    if (!rc) dprintf(2, "[INSTALLER] sunrise=100\n");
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
    case WELCOME: scan(); break;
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
        ui.login[0] = 0;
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
    if (ui.hardware) {
        if (hardware_action(id)) {
            hardware_leave();
            ui.hardware=0;
            page(WELCOME,NEXT);
        }
        ui.dirty=1;
        return;
    }
    if (id==HW_OPEN && ui.page==WELCOME) {
        ui.hardware=ui.dirty=1;
        ui.form.focus=HW_CLOSE;
        ui.form.pressed=ui.form.hover=0;
        hardware_enter();
        return;
    }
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
    } else if (ui.page==DISK && id>=DISK_ROW && id<DISK_ROW+ui.ndisks) {
        ui.selected = id - DISK_ROW;
        if (ui.selected < ui.first) ui.first = ui.selected;
        if (ui.selected >= ui.first + VISIBLE_DISKS) ui.first = ui.selected - VISIBLE_DISKS + 1;
    }
}

static void cycle(int direction)
{
    int id = glyph_ui_cycle(&ui.form, direction);
    if (ui.page==DISK && id>=DISK_ROW && id<DISK_ROW+ui.ndisks) ui.selected=id-DISK_ROW;
    ui.dirty = 1;
}

static void select_disk(int direction)
{
    for (int i = ui.selected + direction; i >= 0 && i < ui.ndisks; i += direction)
        if (!ui.disks[i].unavailable) { activate(DISK_ROW + i); return; }
}

static void key(unsigned char c)
{
    if (ui.hardware) {
        if (c==27) activate(HW_CLOSE);
        else if (c==UP || c==DOWN || c=='\t') cycle(c==UP?-1:1);
        else if (c=='\n' || c=='\r') activate(ui.form.focus);
        else if (c=='f' || c=='F') activate(HW_REFRESH);
        else if (c=='s' || c=='S') activate(HW_EXPORT);
        else if (c=='l' || c=='L') activate(HW_LEFT);
        else if (c=='r' || c=='R') activate(HW_RIGHT);
        return;
    }
    if (ui.page==WELCOME && (c=='h' || c=='H')) { activate(HW_OPEN); return; }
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
        else if (id == ENCRYPT || id == JOURNAL || id == SEPARATE || (ui.page == DISK && id >= DISK_ROW) ||
                 id == CONFIRM || id == ADMIN_CONFIRM)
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
    int clicked = glyph_ui_pointer(&ui.form, ev->mouse.x - ui.left, ev->mouse.y - ui.top,
                                   ev->mouse.evtype, ev->mouse.buttons);
    if (hover != ui.form.hover || pressed != ui.form.pressed) ui.dirty = 1;
    if (ev->mouse.evtype == LUMEN_MOUSE_WHEEL && ui.page == DISK)
        select_disk(ev->mouse.scroll > 0 ? -1 : 1);
    else if (clicked) activate(clicked);
}

int main(int argc, char **argv)
{
    /* The GUI installer ships only on the live desktop. Use that image's
     * published default through the normal fixed-target login path, before
     * creating the window or starting playback. The re-exec must still
     * satisfy the kernel's administrator and capability checks. */
    if (install_live_boot() != 1 ||
        install_admin_enter(ADMIN_GUI_INSTALLER_TARGET, &argc, &argv, "administrator") ||
        install_admin_ready(ADMIN_GUI_INSTALLER_TARGET) != 1) {
        fputs("Setup requires the original LoricaOS live image.\n", stderr);
        return 1;
    }
    ui.fd = lumen_connect_retry();
    if (ui.fd < 0) return 1;
    ui.window = lumen_window_create_ex(ui.fd, "Install LoricaOS", WIDTH, HEIGHT,
                                       LUMEN_WIN_FLAG_FULLSCREEN | LUMEN_WIN_FLAG_ONTOP);
    if (!ui.window) { close(ui.fd); return 1; }
    ui.screen = (surface_t){ ui.window->backbuf, ui.window->w, ui.window->h, ui.window->stride };
    int scale = ui.screen.h >= 1440 ? 8 : ui.screen.h >= 1200 ? 7 :
                ui.screen.h >= 1080 ? 6 : ui.screen.h >= 900 ? 5 : 4;
    int w = WIDTH*scale/4;
    if (w > ui.screen.w) w = ui.screen.w;
    if (w > ui.screen.h*WIDTH/HEIGHT) w = ui.screen.h*WIDTH/HEIGHT;
    int h = w*HEIGHT/WIDTH;
    ui.surface = (surface_t){ ui.screen.buf + (ui.screen.h-h)/2*ui.screen.pitch +
                              (ui.screen.w-w)/2, w, h, ui.screen.pitch };
    installer_music_start();
    scene_init(&ui.screen);
    font_init();
    FILE *version = fopen("/etc/lorica-version", "r");
    char ver[20] = "";
    if (version) {
        if (fgets(ver, sizeof(ver), version)) ver[strcspn(ver, "\r\n")] = 0;
        fclose(version);
    }
    snprintf(ui.version, sizeof(ui.version), "STRIDE   /   %s", ver);
    signal(SIGTERM, stop);
    ui.account.encrypted = 1;
    page(WELCOME, NEXT);
    render();
    dprintf(2, "[LUMEN] installer ready\n");
    while (!quit) {
        lumen_event_t ev;
        int rc = lumen_wait_event(ui.fd, &ev, 250);
        if (rc < 0) break;
        if (ui.music != installer_music_state()) ui.dirty = 1;
        if (ui.hardware && hardware_tick()) ui.dirty=1;
        if (!rc || (!ui.hardware && music_event(&ev))) { render(); continue; }
        if (ui.hardware && (ev.type==LUMEN_EV_MOUSE || (ev.type==LUMEN_EV_KEY && ev.key.pressed))) {
            hardware_input(&ui.form,&ev,ui.left,ui.top);
            ui.dirty=1;
        }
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
    installer_music_stop();
    scene_free();
    lumen_window_destroy(ui.window);
    close(ui.fd);
    if (ui.page < PROGRESS && !ui.progress.writes_started)
        dprintf(2, "[INSTALLER] cancelled\n");
    return 0;
}
