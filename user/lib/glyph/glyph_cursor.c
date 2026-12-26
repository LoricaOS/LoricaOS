/* glyph_cursor.c — shared save-under arrow cursor (see glyph_cursor.h).
 *
 * Renders a procedurally-built arrow sprite (white fill, black outline, soft
 * drop shadow) into a caller-supplied surface, saving the pixels underneath so
 * they can be restored before the caller repaints. Singleton state — one cursor
 * per process, which is all a compositor or a greeter needs. */
#include "glyph_cursor.h"
#include <string.h>

#define CW GLYPH_CURSOR_W
#define CH GLYPH_CURSOR_H

/* Pre-rendered ARGB cursor sprite (A=0 transparent, A=FF opaque). */
static uint32_t s_sprite[CW * CH];
static int s_sprite_ready;

static void
build_sprite(void)
{
    memset(s_sprite, 0, sizeof(s_sprite));

    /* Arrow shape: each row defines how many pixels wide the arrow is.
     * Row 0 = tip (1px), widening 1px/row to row 11 (12px) — a clean 45°
     * right edge — then a 4px notch and a straight 45° tail narrowing back
     * to a 1px point at the base. Both diagonal edges are exact 45° lines so
     * the silhouette is symmetric with no single-pixel jags. */
    static const int widths[CH] = {
        1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 8, 7, 6, 5, 4, 3, 2, 1
    };

    /* Pass 1: draw shadow (offset 1,1, dark translucent) */
    for (int r = 0; r < CH; r++) {
        int w = widths[r];
        for (int c = 0; c < w && c + 1 < CW; c++) {
            int idx = (r + 1 < CH ? r + 1 : r) * CW + (c + 1);
            if (idx < CW * CH && s_sprite[idx] == 0)
                s_sprite[idx] = 0x40000000; /* shadow: alpha=0x40 */
        }
    }

    /* Pass 2: draw outline (black, fully opaque) */
    for (int r = 0; r < CH; r++) {
        int w = widths[r];
        for (int c = 0; c < w; c++) {
            /* Outline = first pixel, last pixel of each row, and
             * first row and last row of each column */
            int is_border = (c == 0 || c == w - 1 || r == 0 ||
                             (r < CH - 1 && c >= widths[r + 1]) ||
                             (r > 0 && c >= widths[r - 1]));
            if (is_border)
                s_sprite[r * CW + c] = 0xFF000000;
        }
    }

    /* Pass 3: fill interior (white, fully opaque) */
    for (int r = 1; r < CH; r++) {
        int w = widths[r];
        for (int c = 1; c < w - 1; c++) {
            if (s_sprite[r * CW + c] == 0 ||
                (s_sprite[r * CW + c] & 0xFF000000) != 0xFF000000)
                s_sprite[r * CW + c] = 0xFFFFFFFF;
        }
    }

    s_sprite_ready = 1;
}

static surface_t *s_fb;
static uint32_t s_save[CW * CH];
static int s_x, s_y;
static int s_visible;

void glyph_cursor_init(surface_t *fb)
{
    s_fb = fb;
    s_visible = 0;
    if (!s_sprite_ready)
        build_sprite();
}

void glyph_cursor_hide(void)
{
    if (!s_visible || !s_fb)
        return;

    /* Clamp restore region to screen bounds */
    int x0 = s_x < 0 ? 0 : s_x;
    int y0 = s_y < 0 ? 0 : s_y;
    int x1 = s_x + CW > s_fb->w ? s_fb->w : s_x + CW;
    int y1 = s_y + CH > s_fb->h ? s_fb->h : s_y + CH;

    for (int py = y0; py < y1; py++) {
        int sr = py - s_y;
        uint32_t *fb_row = &s_fb->buf[py * s_fb->pitch];
        uint32_t *sv_row = &s_save[sr * CW];
        int sc0 = x0 - s_x;
        memcpy(&fb_row[x0], &sv_row[sc0], (unsigned)(x1 - x0) * sizeof(uint32_t));
    }
    s_visible = 0;
}

void glyph_cursor_show(int x, int y)
{
    glyph_cursor_show_from(x,y,NULL);
}

void glyph_cursor_show_from(int x, int y, const surface_t *scene)
{
    if (!s_fb)
        return;
    if (!scene || !scene->buf || scene->w != s_fb->w || scene->h != s_fb->h ||
        scene->pitch < scene->w)
        scene = s_fb;
    if (x >= s_fb->w || y >= s_fb->h || x <= -CW || y <= -CH) return;
    s_x = x;
    s_y = y;

    /* Clamp to screen bounds */
    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = x + CW > s_fb->w ? s_fb->w : x + CW;
    int y1 = y + CH > s_fb->h ? s_fb->h : y + CH;

    /* Save pixels under cursor, including the background for the shadow. */
    for (int py = y0; py < y1; py++) {
        int sr = py - y;
        const uint32_t *fb_row = &scene->buf[py * scene->pitch];
        uint32_t *sv_row = &s_save[sr * CW];
        int sc0 = x0 - x;
        memcpy(&sv_row[sc0], &fb_row[x0], (unsigned)(x1 - x0) * sizeof(uint32_t));
    }

    /* Draw cursor sprite with alpha blending */
    for (int py = y0; py < y1; py++) {
        int sr = py - y;
        uint32_t *fb_row = &s_fb->buf[py * s_fb->pitch];
        uint32_t *sp_row = &s_sprite[sr * CW];
        for (int px = x0; px < x1; px++) {
            int sc = px - x;
            uint32_t sp = sp_row[sc];
            uint32_t a = (sp >> 24) & 0xFF;
            if (a == 0) continue;
            if (a == 0xFF) {
                fb_row[px] = sp & 0x00FFFFFF;
            } else {
                uint32_t bg = s_save[sr * CW + sc];
                uint32_t inv = 255 - a;
                uint32_t r = (((sp >> 16) & 0xFF) * a + ((bg >> 16) & 0xFF) * inv) / 255;
                uint32_t g = (((sp >> 8) & 0xFF) * a + ((bg >> 8) & 0xFF) * inv) / 255;
                uint32_t b = ((sp & 0xFF) * a + (bg & 0xFF) * inv) / 255;
                fb_row[px] = (r << 16) | (g << 8) | b;
            }
        }
    }
    s_visible = 1;
}

void glyph_cursor_move(int x, int y)
{
    if (!s_fb)
        return;
    glyph_cursor_hide();
    glyph_cursor_show(x, y);
}
