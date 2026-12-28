/* Exercise real Setup views with the shipped font and no disk or window. */
#define _GNU_SOURCE
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <controls.h>
#include <font.h>

static char labels[4096];
static void capture(glyph_ui_t *u, glyph_rect_t r, int size, enum glyph_align align,
                    const char *label, uint32_t ink)
{
    (void)align; (void)ink;
    glyph_rect_t pixels = glyph_pixels(u, r);
    int width = font_text_width(g_font_ui, glyph_px(u, size), label);
    if (width > pixels.w)
        fprintf(stderr, "Truncated label (%d > %d): %s\n", width, pixels.w, label);
    assert(width <= pixels.w);
    assert(pixels.x >= 0 && pixels.x + pixels.w <= u->surface->w);
    assert(pixels.y >= 0 && pixels.y + pixels.h <= u->surface->h);
    assert(strlen(labels) + strlen(label) + 2 <= sizeof(labels));
    strcat(labels, label);
    strcat(labels, " ");
}

#define glyph_ui_text capture
#define main setup_main
#include "../user/bin/gui-installer/main.c"
#include "../user/bin/gui-installer/scene.c"
#include "../user/bin/gui-installer/hardware.c"
#undef main
#undef glyph_ui_text

int installer_music_state(void) { return 0; }

static void live_checks(void)
{
    glyph_ui_t *u=&ui.form;
    assert(physical_drive("usb0") && physical_drive("nvme0") && physical_drive("vblk0"));
    assert(!physical_drive("ramdisk0") && !physical_drive("cryptroot"));
    assert(!physical_drive("usb0d2") && !physical_drive("nvme0p1") && !physical_drive("usb0d128"));
    memset(&hw,0,sizeof(hw));
    strcpy(hw.value[DISPLAY_ROW],"1280 × 800   ·   virtio");
    strcpy(hw.value[GPU_ROW],"Software desktop   ·   GPU copy unconfirmed");
    strcpy(hw.value[NETWORK_ROW],"Wireless   ·   Link unknown   ·   No address");
    strcpy(hw.value[STORAGE_ROW],"2 drives   ·   No writes performed");
    strcpy(hw.value[POWER_ROW],"No battery reading");
    strcpy(hw.value[SOUND_ROW],"Headphones   ·   Plug in headphones, then Refresh");
    strcpy(hw.status,"Saved /tmp/hardware-1800000000-00.txt   ·   Copy it before restart");
    hw.level[SOUND_ROW]=READY;
    lumen_event_t key={.type=LUMEN_EV_KEY};
    key.key.keycode='~';
    hardware_input(u,&key,0,0);
    lumen_event_t mouse={.type=LUMEN_EV_MOUSE};
    mouse.mouse.evtype=LUMEN_MOUSE_MOVE;
    mouse.mouse.x=u->surface->w/2+12;
    mouse.mouse.y=u->surface->h/2+10;
    hardware_input(u,&mouse,12,10);
    mouse.mouse.evtype=LUMEN_MOUSE_DOWN;
    hardware_input(u,&mouse,12,10);
    mouse.mouse.evtype=LUMEN_MOUSE_WHEEL;
    hardware_input(u,&mouse,12,10);
    assert(hw.px==380 && hw.py>=217 && hw.py<=218);
    labels[0]=0;
    hardware_view(u);
    assert(strstr(labels,"Pointer   380") && strstr(labels,"Scroll") && strstr(labels,"~"));
    FILE *out=tmpfile();
    assert(out);
    report(out);
    rewind(out);
    char text[1024]={0};
    size_t n=fread(text,1,sizeof(text)-1,out);
    assert(n && n<sizeof(text)-1 && !ferror(out));
    assert(!fclose(out));
    assert(strstr(text,"Keyboard   1 key events") && !strchr(text,'~'));
    assert(strstr(text,"Moved   1 clicks   Scrolled") && strstr(text,"Headphones"));
}

static void views(int scale)
{
    static uint32_t pixels[1600*1200];
    surface_t s = {pixels,WIDTH*scale/4,HEIGHT*scale/4,1600};
    glyph_ui_begin(&ui.form, &s, WIDTH);
    live_checks();
    glyph_ui_begin(&ui.form, &s, WIDTH);
    ui.selected = -1;
    ui.ndisks = -1;
    message("Boot the current LoricaOS installation ISO.");
    labels[0] = 0;
    storage();
    assert(strstr(labels, "Disk scan failed") && strstr(labels, ui.message));
    assert(!strstr(labels, "Check the connection"));
    ui.ndisks = 0;
    message("No supported disks found. Connect a disk and rescan.");
    labels[0] = 0;
    storage();
    assert(strstr(labels, "Connect a disk and rescan."));
    ui.ndisks = 1;
    strcpy(ui.disks[0].disk.name, "nvme0");
    ui.disks[0].disk.block_size = 512;
    ui.disks[0].disk.block_count = 192 * 2048;
    ui.disks[0].unavailable = "Too small for LoricaOS";
    message(NULL);
    labels[0] = 0;
    storage();
    assert(strstr(labels, "Too small") && strstr(labels, "No eligible disk"));
    ui.disks[0].unavailable = NULL;
    ui.selected = 0;
    strcpy(ui.erase, "nvme0");
    for (int ready = 0; ready < 2; ++ready) {
        labels[0] = 0;
        ui.form.focus = ready ? NEXT : ERASE;
        review();
        assert(strstr(labels, ready ? "Press Enter to erase" : "Name matches."));
    }
    labels[0] = 0;
    strcpy(ui.erase, "nvme");
    review();
    assert(!strstr(labels, "Press Enter to erase") && !strstr(labels, "Name matches."));
    strcpy(ui.phase, "Checking media and preparing your account");
    const char *reason = "Could not lock Setup. Check for another install or reboot live media.";
    message(reason);
    for (int writes = 0; writes < 2; ++writes) {
        labels[0] = 0;
        ui.progress.writes_started = writes;
        failure();
        assert(strstr(labels, "nvme0") && strstr(labels, reason));
        assert(strstr(labels, writes ? "Do not boot" : "No disk was changed."));
        assert(strstr(labels, "Start over"));
    }
    s.w = 800*scale/4;
    s.h = 600*scale/4;
    glyph_ui_begin(&ui.form, &s, s.w*800/s.h);
    for (int encrypted = 0; encrypted < 2; ++encrypted) {
        labels[0] = 0;
        scene_welcome(&ui.form, "STRIDE   /   2.0.0-alpha.1");
        scene_complete(&ui.form, "nvme0", "182 MiB", encrypted, "river");
        assert(strstr(labels, "UEFI mode") && strstr(labels, "Sign in as river"));
        assert(!!strstr(labels, "original account password") == encrypted);
    }
}

int main(void)
{
    g_font_ui = font_load("assets/LoricaSans-Regular.ttf");
    assert(g_font_ui);
    for (int scale = 4; scale <= 8; ++scale) views(scale);
    puts("Setup hardware, report, disk discovery, review hints, error and first-login guidance PASS");
    return 0;
}
