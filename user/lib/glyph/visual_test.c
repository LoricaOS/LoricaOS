#include "font.h"
#include "glyph_cursor.h"
#include "icons.h"
#include "image_load.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

/* Exercise the built-in artwork independently of any installed app bundles. */
int glyph_pixbuf_load_file(const char *path, glyph_pixbuf_t *out)
{
    (void)path;
    *out = (glyph_pixbuf_t){0};
    return -1;
}

void glyph_pixbuf_free(glyph_pixbuf_t *img) { assert(!img->px); }

static void check_terminal_icon(void)
{
    uint32_t pixels[48 * 48] = {0};
    surface_t s = {pixels, 48, 48, 48};
    for (int light = 0; light <= 1; light++) {
        glyph_theme_set_light(light);
        glyph_icon_draw(&s, "terminal", NULL, 0, 0, 48);
        /* The prompt needs light ink on its permanently dark screen. */
        int bright = 0;
        for (int y = 10; y < 38; y++)
            for (int x = 10; x < 38; x++)
                if (((pixels[y * 48 + x] >> 8) & 255) > 128) bright++;
        assert(bright > 0);
    }
}

static void check_fade(void)
{
    uint32_t pixels[4] = {0};
    surface_t s = {pixels, 4, 1, 4};
    const uint32_t src[] = {0xffffff, 0xff0000};
    draw_blit_scaled_alpha(&s, 0, 0, 4, 1, src, 2, 1, 2, 128, 0xffffffff);
    assert(pixels[0] == 0x808080 && pixels[1] == 0x808080);
    assert(pixels[2] == 0x800000 && pixels[3] == 0x800000);
    /* Explicitly keying white must still skip it. */
    draw_blit_scaled_alpha(&s, 0, 0, 4, 1, src, 2, 1, 2, 255, 0xffffff);
    assert(pixels[0] == 0x808080 && pixels[2] == 0xff0000);
}

static void check_scale(void)
{
    /* A 32px icon scaled to the 48px dock must sample the same columns as
     * rows, even if the left edge falls outside the destination. */
    uint32_t src[32 * 32], pixels[48 * 48];
    for (int i = 0; i < 32 * 32; i++) src[i] = i;
    surface_t s = {pixels, 48, 48, 48};
    for (int clip = 0; clip <= 1; clip++) {
        draw_blit_scaled(&s, -clip, 0, 48, 48, src, 32, 32);
        for (int y = 0; y < 48; y++)
            for (int x = 0; x < 48 - clip; x++)
                assert(pixels[y * 48 + x] == src[(y * 32 / 48) * 32 + (x + clip) * 32 / 48]);
    }
}

static void check_tint(void)
{
    uint32_t pixel = 0xffffff;
    surface_t s = {&pixel, 1, 1, 1};
    draw_blend_rect(&s, 0, 0, 1, 1, 0, 0);
    assert(pixel == 0xffffff);
    draw_blend_rect(&s, 0, 0, 1, 1, 0x80e0ff, 255);
    assert(pixel == 0x80e0ff);
    for (int a = 1; a < 255; a++)
        draw_blend_rect(&s, 0, 0, 1, 1, 0x80e0ff, a);
    assert(pixel == 0x80e0ff);
}

static void check_cursor(void)
{
    uint32_t pixels[40 * 24], original[40 * 24];
    surface_t s = {pixels, 36, 24, 40};
    for (int i = 0; i < 40 * 24; i++) original[i] = 0x406080 + i;
    memcpy(pixels, original, sizeof pixels);
    glyph_cursor_init(&s);
    glyph_cursor_show(1, 1);
    assert(pixels[41] == 0);
    glyph_cursor_show(1, 1);
    glyph_cursor_show(30, 16);
    assert(pixels[41] == original[41] && pixels[16 * 40 + 30] == 0);
    glyph_cursor_move(-3, -5);
    glyph_cursor_move(s.w, 0);
    assert(!memcmp(pixels, original, sizeof pixels));
    glyph_cursor_move(5, 0);
    glyph_cursor_hide();
    assert(!memcmp(pixels, original, sizeof pixels));
    glyph_cursor_init(NULL);
}

int main(int argc, char **argv)
{
    check_scale();
    check_fade();
    check_tint();
    check_cursor();
    check_terminal_icon();
    if (argc > 1) {
        g_font_ui = font_load(argv[1]);
        assert(g_font_ui);
        check_terminal_icon();
    }
    puts("Glyph rendering: PASS");
    return 0;
}
