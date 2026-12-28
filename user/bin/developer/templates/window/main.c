#include <controls.h>
#include <font.h>
#include <glyph_theme.h>
#include <lumen_client.h>
#include <stdio.h>
#include <unistd.h>

int main(void)
{
    int fd = lumen_connect_retry();
    if (fd < 0) return 1;
    lumen_window_t *w = lumen_window_create_ex(fd, "First light", 416, 218,
        LUMEN_WIN_FLAG_ADAPTIVE | LUMEN_WIN_FLAG_GLASS);
    if (!w) return 1;

    font_init();
    glyph_ui_t ui = {0};
    surface_t s = {w->backbuf, w->w, w->h, w->stride};
    int count = 0;
    for (;;) {
        char status[64];
        snprintf(status, sizeof(status), "Button presses   %d", count);
        glyph_ui_begin_glass(&ui, &s, 416);
        draw_fill_rect(&s, 0, 0, s.w, s.h, ui.colors.canvas);
        glyph_ui_text(&ui, (glyph_rect_t){26, 22, 364, 46}, 26, GLYPH_LEFT,
                      "Hello from LoricaOS!", ui.colors.ink);
        glyph_ui_text(&ui, (glyph_rect_t){26, 72, 364, 32}, 17, GLYPH_LEFT,
                      status, ui.colors.muted);
        glyph_ui_button(&ui, 1, (glyph_rect_t){26, 138, 364, 48}, GLYPH_PRIMARY,
                        0, "Press me", 17, GLYPH_NONE);
        lumen_window_present(w);

        lumen_event_t e;
        if (lumen_wait_event(fd, &e, -1) < 0 || e.type == LUMEN_EV_CLOSE_REQUEST)
            break;
        if (e.type == LUMEN_EV_KEY && e.key.pressed && e.key.keycode == 27) break;
        if (e.type == LUMEN_EV_THEME) glyph_theme_load();
        if ((e.type == LUMEN_EV_MOUSE &&
             glyph_ui_pointer(&ui, e.mouse.x, e.mouse.y, e.mouse.evtype, e.mouse.buttons) == 1) ||
            (e.type == LUMEN_EV_KEY && e.key.pressed && e.key.keycode == ' ')) {
            count++;
            printf("Button presses   %d\n", count);
            fflush(stdout);
        }
    }
    lumen_window_destroy(w);
    close(fd);
    return 0;
}
