#include "glyph.h"
#include <assert.h>
#include <limits.h>
#include <stdio.h>

static void check_surface(glyph_window_t *win, int w, int h)
{
    int sw = w + 2 * GLYPH_BORDER_WIDTH + GLYPH_SHADOW_OFFSET;
    int sh = h + GLYPH_TITLEBAR_HEIGHT + 2 * GLYPH_BORDER_WIDTH + GLYPH_SHADOW_OFFSET;
    assert(win && win->surface.buf && win->surface.pitch == sw);
    assert(win->client_w == w && win->client_h == h);
    assert(win->surface.w == sw && win->surface.h == sh);
    glyph_rect_t dirty;
    assert(glyph_window_get_dirty_rect(win, &dirty));
    assert(dirty.x == 0 && dirty.y == 0 && dirty.w == sw && dirty.h == sh);
    glyph_window_render(win);
    assert(!glyph_window_get_dirty_rect(win, NULL));
}

int main(void)
{
    glyph_window_t *win = glyph_window_create("window", 120, 80);
    check_surface(win, 120, 80);

    glyph_rect_t box = { 0, 0, 10, 10 }, empty = { 4, 4, 0, 3 };
    assert(!glyph_rect_intersects(box, empty));
    assert(!glyph_rect_intersects(empty, box));
    assert(!glyph_rect_intersects(box, (glyph_rect_t){ 10, 1, 2, 2 }));
    assert(glyph_rect_intersects(box, (glyph_rect_t){ 9, 1, INT_MAX, 2 }));
    glyph_window_mark_dirty_rect(win, empty);
    assert(!glyph_window_get_dirty_rect(win, NULL));

    uint32_t *pixels = win->surface.buf;
    const int bad[][2] = { { 0, 8 }, { 8, -1 }, { INT_MAX, 1 }, { 65536, 65536 } };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        assert(!glyph_window_create(NULL, bad[i][0], bad[i][1]));
        assert(!glyph_window_resize(win, bad[i][0], bad[i][1]));
        assert(win->surface.buf == pixels && win->client_w == 120 && win->client_h == 80);
        assert(!glyph_window_get_dirty_rect(win, NULL));
    }

    assert(glyph_window_resize(win, 160, 100));
    check_surface(win, 160, 100);
    glyph_window_destroy(win);
    puts("Glyph window bounds: PASS");
    return 0;
}
