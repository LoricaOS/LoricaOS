/* draw.c — Framebuffer drawing primitives for Lumen compositor
 *
 * All functions take a surface_t pointer and perform bounds-checked
 * pixel writes. Font rendering uses the Terminus 10x20 bitmap font.
 */
#include "draw.h"
#include "font.h"
#include "terminus20.h"
#include "text_internal.h"
#include <stdlib.h>
#include <string.h>

/* ---- TTF-aware text measurement helpers ---- */

/* UI font size used by Glyph widgets */
#define UI_FONT_SIZE 14

static int bitmap_text_width(const char *text)
{
    int len = 0;
    while (*text) {
        next_text_char(&text);
        len++;
    }
    return len * FONT_W;
}

int glyph_text_width(const char *text)
{
    if (g_font_ui)
        return font_text_width(g_font_ui, UI_FONT_SIZE, text);
    return bitmap_text_width(text);
}

int glyph_text_height(void)
{
    if (g_font_ui)
        return font_height(g_font_ui, UI_FONT_SIZE);
    return FONT_H;
}

int glyph_char_width(void)
{
    if (g_font_ui)
        return font_text_width(g_font_ui, UI_FONT_SIZE, "M");
    return FONT_W;
}

/* Draw text using TTF if available, bitmap fallback. Transparent bg. */
void
draw_text_ui(surface_t *s, int x, int y, const char *str, uint32_t fg)
{
    if (g_font_ui)
        font_draw_text(s, g_font_ui, UI_FONT_SIZE, x, y, str, fg);
    else
        draw_text_t(s, x, y, str, fg);
}

void draw_px(surface_t *s, int x, int y, uint32_t c)
{
    if (x >= 0 && x < s->w && y >= 0 && y < s->h)
        s->buf[y * s->pitch + x] = c;
}

void draw_fill_rect(surface_t *s, int x, int y, int w, int h, uint32_t c)
{
    /* Clamp to surface bounds once — no per-pixel checks needed */
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > s->w) w = s->w - x;
    if (y + h > s->h) h = s->h - y;
    if (w <= 0 || h <= 0) return;

    for (int j = y; j < y + h; j++) {
        uint32_t *row = &s->buf[j * s->pitch + x];
        for (int i = 0; i < w; i++)
            row[i] = c;
    }
}

void draw_rect(surface_t *s, int x, int y, int w, int h, uint32_t c)
{
    /* Top and bottom edges */
    if (y >= 0 && y < s->h) {
        int x0 = x < 0 ? 0 : x, x1 = x + w > s->w ? s->w : x + w;
        for (int i = x0; i < x1; i++) s->buf[y * s->pitch + i] = c;
    }
    if (y + h - 1 >= 0 && y + h - 1 < s->h) {
        int x0 = x < 0 ? 0 : x, x1 = x + w > s->w ? s->w : x + w;
        for (int i = x0; i < x1; i++) s->buf[(y + h - 1) * s->pitch + i] = c;
    }
    /* Left and right edges */
    int y0 = y < 0 ? 0 : y, y1 = y + h > s->h ? s->h : y + h;
    if (x >= 0 && x < s->w)
        for (int i = y0; i < y1; i++) s->buf[i * s->pitch + x] = c;
    if (x + w - 1 >= 0 && x + w - 1 < s->w)
        for (int i = y0; i < y1; i++) s->buf[i * s->pitch + x + w - 1] = c;
}

void draw_gradient_v(surface_t *s, int x, int y, int w, int h,
                     uint32_t c1, uint32_t c2)
{
    int i, j;
    for (j = 0; j < h; j++) {
        int t = j * 255 / (h > 1 ? h - 1 : 1);
        uint32_t r = ((c1 >> 16 & 0xFF) * (255 - t) + (c2 >> 16 & 0xFF) * t) / 255;
        uint32_t g = ((c1 >> 8 & 0xFF) * (255 - t) + (c2 >> 8 & 0xFF) * t) / 255;
        uint32_t b = ((c1 & 0xFF) * (255 - t) + (c2 & 0xFF) * t) / 255;
        uint32_t c = (r << 16) | (g << 8) | b;
        for (i = 0; i < w; i++)
            draw_px(s, x + i, y + j, c);
    }
}

static void draw_bitmap_char(surface_t *s, int x, int y, int ch,
                             uint32_t fg, uint32_t bg, int transparent)
{
    /* Match the hyphen and period rows of the 10x20 fallback font. */
    static const uint8_t dash[FONT_H * 2] = { [2 * 9] = 0xff, [2 * 9 + 1] = 0xc0 };
    static const uint8_t dots[FONT_H * 2] = { [2 * 14] = 0x49, [2 * 15] = 0x49 };
    const uint8_t *glyph = ch == 0x2014 ? dash : ch == 0x2026 ? dots :
                           &font_terminus[ch * FONT_H * 2];
    int row, col;
    for (row = 0; row < FONT_H; row++) {
        uint16_t bits = ((uint16_t)glyph[row * 2] << 8) | glyph[row * 2 + 1];
        for (col = 0; col < FONT_W; col++) {
            if (bits & (0x8000 >> col))
                draw_px(s, x + col, y + row, fg);
            else if (!transparent)
                draw_px(s, x + col, y + row, bg);
        }
    }
}

void draw_char(surface_t *s, int x, int y, char ch, uint32_t fg, uint32_t bg)
{
    draw_bitmap_char(s, x, y, (unsigned char)ch, fg, bg, 0);
}

void draw_text(surface_t *s, int x, int y, const char *str,
               uint32_t fg, uint32_t bg)
{
    while (*str) {
        draw_bitmap_char(s, x, y, next_text_char(&str), fg, bg, 0);
        x += FONT_W;
    }
}

void draw_text_t(surface_t *s, int x, int y, const char *str, uint32_t fg)
{
    while (*str) {
        draw_bitmap_char(s, x, y, next_text_char(&str), fg, 0, 1);
        x += FONT_W;
    }
}

void draw_blit(surface_t *dst, int dx, int dy,
               const uint32_t *src, int sw, int sh)
{
    /* Clamp source region to destination bounds.
     * src_stride is the original image width (row pitch in pixels). */
    int src_stride = sw;
    int sx0 = 0, sy0 = 0;
    if (dx < 0) { sx0 = -dx; sw += dx; dx = 0; }
    if (dy < 0) { sy0 = -dy; sh += dy; dy = 0; }
    if (dx + sw > dst->w) sw = dst->w - dx;
    if (dy + sh > dst->h) sh = dst->h - dy;
    if (sw <= 0 || sh <= 0) return;

    for (int y = 0; y < sh; y++)
        __builtin_memcpy(&dst->buf[(dy + y) * dst->pitch + dx],
                         &src[(sy0 + y) * src_stride + sx0],
                         (unsigned long)sw * 4);
}

void draw_line(surface_t *s, int x0, int y0, int x1, int y1, uint32_t color)
{
    int dx = x1 - x0;
    int dy = y1 - y0;
    int sx = dx >= 0 ? 1 : -1;
    int sy = dy >= 0 ? 1 : -1;
    if (dx < 0) dx = -dx;
    if (dy < 0) dy = -dy;
    int err = dx - dy;

    for (;;) {
        draw_px(s, x0, y0, color);
        if (x0 == x1 && y0 == y1)
            break;
        int e2 = 2 * err;
        if (e2 > -dy) {
            err -= dy;
            x0 += sx;
        }
        if (e2 < dx) {
            err += dx;
            y0 += sy;
        }
    }
}

/* Alpha-blend a single pixel (alpha 0-255). */
static void blend_px(surface_t *s, int x, int y, uint32_t color, int alpha)
{
    if (x < 0 || x >= s->w || y < 0 || y >= s->h || alpha <= 0)
        return;
    if (alpha >= 255) {
        s->buf[y * s->pitch + x] = color;
        return;
    }
    uint32_t bg = s->buf[y * s->pitch + x];
    int inv = 255 - alpha;
    uint32_t r = (((color >> 16) & 0xFF) * (unsigned)alpha + ((bg >> 16) & 0xFF) * (unsigned)inv) / 255;
    uint32_t g = (((color >> 8) & 0xFF) * (unsigned)alpha + ((bg >> 8) & 0xFF) * (unsigned)inv) / 255;
    uint32_t b = ((color & 0xFF) * (unsigned)alpha + (bg & 0xFF) * (unsigned)inv) / 255;
    s->buf[y * s->pitch + x] = (r << 16) | (g << 8) | b;
}

/* One anti-aliased rounded corner: fill the r×r block at (sx,sy) with
 * per-pixel arc coverage (×alpha), blended over existing content. left/top
 * select which corner the arc opens toward. Coverage compares 2×-scaled
 * squared distance against (2r∓1)² — a 1px smooth rim, no sqrt. */
static void aa_corner(surface_t *s, int sx, int sy, int r, int left, int top,
                      uint32_t color, int alpha)
{
    int in2  = (2 * r - 1) * (2 * r - 1);
    int out2 = (2 * r + 1) * (2 * r + 1);
    for (int j = 0; j < r; j++)
        for (int i = 0; i < r; i++) {
            int dx = left ? 2 * (i - r) + 1 : 2 * i + 1;
            int dy = top  ? 2 * (j - r) + 1 : 2 * j + 1;
            int d2 = dx * dx + dy * dy;
            if (d2 >= out2)
                continue;
            int a = d2 <= in2 ? alpha
                              : alpha * (out2 - d2) / (out2 - in2);
            blend_px(s, sx + i, sy + j, color, a);
        }
}

void draw_circle(surface_t *s, int cx, int cy, int r, uint32_t color)
{
    int x = r, y = 0;
    int d = 1 - r;

    while (x >= y) {
        draw_px(s, cx + x, cy + y, color);
        draw_px(s, cx - x, cy + y, color);
        draw_px(s, cx + x, cy - y, color);
        draw_px(s, cx - x, cy - y, color);
        draw_px(s, cx + y, cy + x, color);
        draw_px(s, cx - y, cy + x, color);
        draw_px(s, cx + y, cy - x, color);
        draw_px(s, cx - y, cy - x, color);
        y++;
        if (d <= 0) {
            d += 2 * y + 1;
        } else {
            x--;
            d += 2 * (y - x) + 1;
        }
    }
}

/* Anti-aliased filled circle: full-coverage interior, ~1px blended rim.
 * Same squared-distance coverage trick as aa_corner (no sqrt). */
void draw_circle_filled(surface_t *s, int cx, int cy, int r, uint32_t color)
{
    if (r <= 0) {
        draw_px(s, cx, cy, color);
        return;
    }
    int in2  = (2 * r - 1) * (2 * r - 1);
    int out2 = (2 * r + 1) * (2 * r + 1);
    for (int dy = -r; dy <= r; dy++)
        for (int dx = -r; dx <= r; dx++) {
            int d2 = 4 * (dx * dx + dy * dy);
            if (d2 >= out2)
                continue;
            if (d2 <= in2)
                draw_px(s, cx + dx, cy + dy, color);
            else
                blend_px(s, cx + dx, cy + dy, color,
                         255 * (out2 - d2) / (out2 - in2));
        }
}

/* Traffic-light window button: AA fill, a subtly darker rim, and an
 * engraved symbol when sym != 0 (1 = close ×, 2 = minimize −, 3 = maximize
 * zoom-triangles). Rim/symbol tones derive from `color`, so the dimmed
 * unfocused grey works too. */
void draw_traffic_light(surface_t *s, int cx, int cy, int r, uint32_t color,
                        int sym)
{
    uint32_t rim = ((((color >> 16) & 0xFF) * 3 / 5) << 16) |
                   ((((color >> 8)  & 0xFF) * 3 / 5) << 8)  |
                    (((color        & 0xFF) * 3 / 5));
    uint32_t ink = ((((color >> 16) & 0xFF) * 2 / 5) << 16) |
                   ((((color >> 8)  & 0xFF) * 2 / 5) << 8)  |
                    (((color        & 0xFF) * 2 / 5));
    draw_circle_filled(s, cx, cy, r, color);
    /* 1px AA rim: re-cover the edge band in the darker tone. */
    {
        int in2  = (2 * r - 2) * (2 * r - 2);
        int mid2 = (2 * r - 1) * (2 * r - 1);
        int out2 = (2 * r + 1) * (2 * r + 1);
        for (int dy = -r; dy <= r; dy++)
            for (int dx = -r; dx <= r; dx++) {
                int d2 = 4 * (dx * dx + dy * dy);
                if (d2 <= in2 || d2 >= out2)
                    continue;
                int a = d2 <= mid2
                        ? 255 * (d2 - in2) / (mid2 - in2)
                        : 255 * (out2 - d2) / (out2 - mid2);
                blend_px(s, cx + dx, cy + dy, rim, a);
            }
    }
    switch (sym) {
    case 1:                                   /* close: × */
        draw_line(s, cx - 3, cy - 3, cx + 3, cy + 3, ink);
        draw_line(s, cx - 3, cy + 3, cx + 3, cy - 3, ink);
        break;
    case 2:                                   /* minimize: − */
        draw_fill_rect(s, cx - 3, cy, 7, 1, ink);
        break;
    case 3:                                   /* maximize: outward zoom triangles */
        for (int j = 0; j < 3; j++) {
            draw_fill_rect(s, cx - 3, cy - 3 + j, 3 - j, 1, ink);
            draw_fill_rect(s, cx + 3 - j, cy + 1 + j, j + 1, 1, ink);
        }
        break;
    }
}

void draw_rounded_rect(surface_t *s, int x, int y, int w, int h,
                       int r, uint32_t color)
{
    if (r < 0) r = 0;
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;

    /* Center rectangle */
    draw_fill_rect(s, x + r, y, w - 2 * r, h, color);
    /* Left strip */
    draw_fill_rect(s, x, y + r, r, h - 2 * r, color);
    /* Right strip */
    draw_fill_rect(s, x + w - r, y + r, r, h - 2 * r, color);

    /* Four anti-aliased corner quarter-circles */
    aa_corner(s, x,         y,         r, 1, 1, color, 255);
    aa_corner(s, x + w - r, y,         r, 0, 1, color, 255);
    aa_corner(s, x,         y + h - r, r, 1, 0, color, 255);
    aa_corner(s, x + w - r, y + h - r, r, 0, 0, color, 255);
}

void draw_blend_rounded_rect(surface_t *s, int x, int y, int w, int h,
                             int r, uint32_t color, int alpha)
{
    if (alpha <= 0 || w <= 0 || h <= 0) return;
    if (alpha > 255) alpha = 255;
    if (r < 0) r = 0;
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;

    /* Interior: three non-overlapping strips so no pixel is double-blended.
     * Top strip of corners is [y, y+r), middle is [y+r, y+h-r), bottom is [y+h-r, y+h). */
    /* Center column — full width minus corners, full height */
    draw_blend_rect(s, x + r, y, w - 2 * r, h, color, alpha);
    /* Left strip — only the middle vertical range (corners handled below) */
    draw_blend_rect(s, x, y + r, r, h - 2 * r, color, alpha);
    /* Right strip */
    draw_blend_rect(s, x + w - r, y + r, r, h - 2 * r, color, alpha);

    /* Anti-aliased corner blocks (arc coverage scales the fill alpha). */
    aa_corner(s, x,         y,         r, 1, 1, color, alpha);
    aa_corner(s, x + w - r, y,         r, 0, 1, color, alpha);
    aa_corner(s, x,         y + h - r, r, 1, 0, color, alpha);
    aa_corner(s, x + w - r, y + h - r, r, 0, 0, color, alpha);
}

void draw_blit_scaled(surface_t *dst, int dx, int dy, int dw, int dh,
                      const uint32_t *src, int sw, int sh)
{
    int y;
    if (dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0)
        return;

    /* Clamp destination to surface bounds for row-level skip */
    int y0 = 0, y1 = dh;
    if (dy < 0) y0 = -dy;
    if (dy + dh > dst->h) y1 = dst->h - dy;
    int x0 = 0, x1 = dw;
    if (dx < 0) x0 = -dx;
    if (dx + dw > dst->w) x1 = dst->w - dx;
    if (x0 >= x1 || y0 >= y1) return;

    /* Keep the remainder so column x samples exactly x * sw / dw without
     * dividing per pixel. A truncated step skews icons at e.g. 32 -> 48. */
    int step = sw / dw;
    unsigned rem = sw % dw;
    int sx0 = (int64_t)x0 * sw / dw;
    unsigned err0 = (int64_t)x0 * sw % dw;

    for (y = y0; y < y1; y++) {
        int src_y = y * sh / dh;
        const uint32_t *src_row = src + src_y * sw;
        uint32_t *dst_row = dst->buf + (dy + y) * dst->pitch + (dx + x0);
        int sx = sx0;
        unsigned err = err0;
        for (int x = x0; x < x1; x++) {
            *dst_row++ = src_row[sx];
            sx += step;
            err += rem;
            if (err >= (unsigned)dw) {
                err -= dw;
                sx++;
            }
        }
    }
}

void draw_text_center(surface_t *s, int x, int y, int w, const char *str,
                      uint32_t fg, uint32_t bg)
{
    int text_w = bitmap_text_width(str);
    int offset = (w - text_w) / 2;
    if (offset < 0) offset = 0;
    draw_text(s, x + offset, y, str, fg, bg);
}

const char *glyph_text_elide(const char *src, int max_w, char *out, int outsz)
{
    if (!out || outsz <= 0) return out;
    if (!src) { out[0] = '\0'; return out; }

    /* Fits in pixels: copy only complete UTF-8 characters within the buffer. */
    if (glyph_text_width(src) <= max_w) {
        int i = 0;
        while (src[i] && i < outsz - 1) { out[i] = src[i]; i++; }
        while (i > 0 && ((unsigned char)src[i] & 0xC0) == 0x80) i--;
        out[i] = '\0';
        return out;
    }

    /* Grow a prefix one UTF-8 character at a time, keeping the longest whose
     * "prefix…" still fits. O(n^2) in glyph_text_width, but UI strings are short.
     * The 3-byte ellipsis + NUL must always fit in `out` (hence outsz - 4). */
    static const char ELL[] = "\xe2\x80\xa6";  /* U+2026 … + NUL */
    if (outsz < (int)sizeof(ELL) || glyph_text_width(ELL) > max_w) {
        out[0] = '\0';
        return out;
    }
    int best = 0, i = 0;
    while (src[i] && i < outsz - 4) {
        unsigned char c = (unsigned char)src[i];
        int step = 1;
        if (c >= 0xF0) step = 4; else if (c >= 0xE0) step = 3; else if (c >= 0xC0) step = 2;
        if (step > outsz - 4 - i) break;
        int j;
        for (j = 0; j < step && src[i + j]; j++) out[i + j] = src[i + j];
        if (j != step) break;
        int len = i + j;
        out[len] = ELL[0]; out[len + 1] = ELL[1]; out[len + 2] = ELL[2]; out[len + 3] = '\0';
        if (glyph_text_width(out) <= max_w) { best = len; i = len; }
        else break;
    }
    out[best] = ELL[0]; out[best + 1] = ELL[1]; out[best + 2] = ELL[2]; out[best + 3] = '\0';
    return out;
}

void draw_text_ui_elided(surface_t *s, int x, int y, int max_w,
                         const char *str, uint32_t fg)
{
    char buf[256];   /* UI labels; a string wider than this in px is elided anyway */
    glyph_text_elide(str, max_w, buf, sizeof(buf));
    draw_text_ui(s, x, y, buf, fg);
}

void glyph_focus_ring(surface_t *s, int x, int y, int w, int h, int r)
{
    /* Ring just OUTSIDE the control, radius grown to stay concentric. */
    draw_rounded_outline(s, x - FOCUS_RING_W, y - FOCUS_RING_W,
                         w + 2 * FOCUS_RING_W, h + 2 * FOCUS_RING_W,
                         r + FOCUS_RING_W, FOCUS_RING_W, THEME_FOCUS);
}

void glyph_draw_button(surface_t *s, int x, int y, int w, int h,
                       const char *label, glyph_widget_state_t state,
                       int primary, int focused)
{
    uint32_t bg, fg;
    if (state == GLYPH_WS_DISABLED) {
        bg = THEME_SURFACE;
        fg = THEME_TEXT_FAINT;
    } else if (primary) {
        /* Accent call-to-action; hover/pressed shift the accent shade. */
        bg = (state == GLYPH_WS_PRESSED) ? THEME_ACCENT_ACTIVE
           : (state == GLYPH_WS_HOVER || state == GLYPH_WS_SELECTED) ? THEME_ACCENT_HOVER
           : THEME_ACCENT;
        fg = THEME_TEXT_ON_ACCENT;
    } else {
        /* Neutral surface; hover lifts, pressed sinks, selected fills accent. */
        bg = (state == GLYPH_WS_PRESSED) ? THEME_SURFACE
           : (state == GLYPH_WS_HOVER)   ? THEME_HOVER
           : (state == GLYPH_WS_SELECTED) ? THEME_SELECTION
           : THEME_SURFACE_2;
        fg = (state == GLYPH_WS_SELECTED) ? THEME_TEXT_ON_ACCENT : THEME_TEXT;
    }
    draw_rounded_rect(s, x, y, w, h, R_SM, bg);
    int lw = glyph_text_width(label);
    int lh = glyph_text_height();
    draw_text_ui(s, x + (w - lw) / 2, y + (h - lh) / 2, label, fg);
    if (focused)
        glyph_focus_ring(s, x, y, w, h, R_SM);
}

void glyph_draw_toggle(surface_t *s, int x, int y, int w, int h,
                       int on, glyph_widget_state_t state)
{
    int disabled = (state == GLYPH_WS_DISABLED);
    uint32_t track = on ? (disabled ? THEME_SURFACE_2 : THEME_ACCENT)
                        : (state == GLYPH_WS_HOVER ? THEME_HOVER : THEME_SURFACE_2);
    draw_rounded_rect(s, x, y, w, h, h / 2, track);
    if (!on)                          /* subtle edge on the off state */
        draw_rounded_outline(s, x, y, w, h, h / 2, 1, THEME_BORDER);
    int kr  = h / 2 - 3;              /* knob radius, inset from the track */
    int kcy = y + h / 2;
    int kcx = on ? (x + w - h / 2) : (x + h / 2);
    uint32_t knob = disabled ? THEME_TEXT_FAINT
                  : (on ? THEME_TEXT_ON_ACCENT : THEME_TEXT_DIM);
    draw_circle_filled(s, kcx, kcy, kr, knob);
}

void glyph_draw_field(surface_t *s, int x, int y, int w, int h,
                      const char *text, int focused, glyph_widget_state_t state)
{
    draw_rounded_rect(s, x, y, w, h, R_SM, THEME_INPUT_BG);
    if (focused)
        glyph_focus_ring(s, x, y, w, h, R_SM);
    else
        draw_rounded_outline(s, x, y, w, h, R_SM, 1, THEME_BORDER);
    if (text && text[0]) {
        char buf[256];
        glyph_text_elide(text, w - 2 * SP_2, buf, sizeof buf);
        int th = glyph_text_height();
        draw_text_ui(s, x + SP_2, y + (h - th) / 2, buf,
                     state == GLYPH_WS_DISABLED ? THEME_TEXT_FAINT : THEME_TEXT);
    }
}

void glyph_draw_list_row(surface_t *s, int x, int y, int w, int h,
                         const char *label, glyph_widget_state_t state)
{
    uint32_t fg = THEME_TEXT;
    if (state == GLYPH_WS_SELECTED) {
        draw_fill_rect(s, x, y, w, h, THEME_SELECTION);
        fg = THEME_TEXT_ON_ACCENT;
    } else if (state == GLYPH_WS_HOVER) {
        draw_fill_rect(s, x, y, w, h, THEME_HOVER);
    } else if (state == GLYPH_WS_DISABLED) {
        fg = THEME_TEXT_FAINT;
    }
    char buf[256];
    glyph_text_elide(label, w - 2 * SP_3, buf, sizeof buf);
    int th = glyph_text_height();
    draw_text_ui(s, x + SP_3, y + (h - th) / 2, buf, fg);
}

void draw_box_blur(surface_t *s, int x, int y, int w, int h, int radius)
{
    /* Clamp region to surface bounds */
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > s->w) w = s->w - x;
    if (y + h > s->h) h = s->h - y;
    if (w <= 0 || h <= 0 || radius <= 0)
        return;

    int span = 2 * radius + 1;
    /* Fixed-point reciprocal: avg = (sum * recip) >> 16 instead of sum/span.
     * span is a runtime value, so the compiler cannot strength-reduce the
     * division — this removes a real divide from the inner loop. Rounded up so
     * the +-1 quantization never darkens; imperceptible in a blur. */
    uint32_t recip = (65536u + span - 1) / span;

    /* Persistent scratch buffer holding a row/column of ORIGINAL packed pixels,
     * so all three channels are blurred in a single pass per direction (was 3).
     * Reused across calls to avoid malloc/free per blur (topbar + dock + every
     * frosted window). */
    static uint32_t *tmp = NULL;
    static int tmp_cap = 0;
    int scratch_len = w > h ? w : h;
    if (scratch_len > tmp_cap) {
        free(tmp);
        tmp = (uint32_t *)malloc((size_t)scratch_len * sizeof(uint32_t));
        if (!tmp) { tmp_cap = 0; return; }
        tmp_cap = scratch_len;
    }

    /* Horizontal pass — blur each row (R, G, B together) */
    for (int row = y; row < y + h; row++) {
        uint32_t *rowp = &s->buf[row * s->pitch];
        for (int i = 0; i < w; i++)
            tmp[i] = rowp[x + i];

        /* Running per-channel sums with clamped edges */
        int sr = 0, sg = 0, sb = 0;
        uint32_t first = tmp[0], last = tmp[w - 1];
        for (int i = -radius; i <= radius; i++) {
            uint32_t p = i < 0 ? first : (i >= w ? last : tmp[i]);
            sr += (p >> 16) & 0xFF; sg += (p >> 8) & 0xFF; sb += p & 0xFF;
        }

        for (int i = 0; i < w; i++) {
            uint32_t ar = (sr * recip) >> 16;
            uint32_t ag = (sg * recip) >> 16;
            uint32_t ab = (sb * recip) >> 16;
            rowp[x + i] = (tmp[i] & 0xFF000000u) | (ar << 16) | (ag << 8) | ab;

            uint32_t ov = (i - radius) < 0 ? first : tmp[i - radius];
            uint32_t nv = (i + radius + 1) >= w ? last : tmp[i + radius + 1];
            sr += (int)((nv >> 16) & 0xFF) - (int)((ov >> 16) & 0xFF);
            sg += (int)((nv >> 8) & 0xFF)  - (int)((ov >> 8) & 0xFF);
            sb += (int)(nv & 0xFF)         - (int)(ov & 0xFF);
        }
    }

    /* Vertical pass — blur each column (R, G, B together) */
    for (int col = x; col < x + w; col++) {
        for (int i = 0; i < h; i++)
            tmp[i] = s->buf[(y + i) * s->pitch + col];

        int sr = 0, sg = 0, sb = 0;
        uint32_t first = tmp[0], last = tmp[h - 1];
        for (int i = -radius; i <= radius; i++) {
            uint32_t p = i < 0 ? first : (i >= h ? last : tmp[i]);
            sr += (p >> 16) & 0xFF; sg += (p >> 8) & 0xFF; sb += p & 0xFF;
        }

        for (int i = 0; i < h; i++) {
            uint32_t ar = (sr * recip) >> 16;
            uint32_t ag = (sg * recip) >> 16;
            uint32_t ab = (sb * recip) >> 16;
            s->buf[(y + i) * s->pitch + col] =
                (tmp[i] & 0xFF000000u) | (ar << 16) | (ag << 8) | ab;

            uint32_t ov = (i - radius) < 0 ? first : tmp[i - radius];
            uint32_t nv = (i + radius + 1) >= h ? last : tmp[i + radius + 1];
            sr += (int)((nv >> 16) & 0xFF) - (int)((ov >> 16) & 0xFF);
            sg += (int)((nv >> 8) & 0xFF)  - (int)((ov >> 8) & 0xFF);
            sb += (int)(nv & 0xFF)         - (int)(ov & 0xFF);
        }
    }

    /* tmp is retained for next call */
}

void draw_blit_keyed(surface_t *dst, int dx, int dy,
                     const uint32_t *src, int sw, int sh, uint32_t key_color)
{
    for (int y = 0; y < sh; y++) {
        if (dy + y < 0 || dy + y >= dst->h)
            continue;
        for (int x = 0; x < sw; x++) {
            if (dx + x < 0 || dx + x >= dst->w)
                continue;
            uint32_t px = src[y * sw + x];
            if (px != key_color)
                dst->buf[(dy + y) * dst->pitch + (dx + x)] = px;
        }
    }
}

void draw_blend_rect(surface_t *s, int x, int y, int w, int h,
                     uint32_t color, int alpha)
{
    if (alpha <= 0) return;
    if (alpha >= 255) {
        draw_fill_rect(s, x, y, w, h, color);
        return;
    }

    /* Clamp region to surface bounds */
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > s->w) w = s->w - x;
    if (y + h > s->h) h = s->h - y;
    if (w <= 0 || h <= 0)
        return;

    /* The packed blend divides by 256. Scale the weights to the same
     * denominator so tinting a surface its own color never darkens it. */
    uint32_t a = (uint32_t)(alpha + (alpha >> 7));
    uint32_t inv = 256u - a;

    /* Packed alpha blend: process the R+B lanes together and G separately, so
     * each pixel costs 2 multiplies (was 3 with per-channel unpack) and a
     * shift-by-8 instead of a divide-by-255. The +0x80 per lane rounds to
     * nearest; vs the exact /255 this differs by at most 1 LSB per channel —
     * imperceptible for the translucent frosted-glass tints this draws. */
    uint32_t crb = color & 0x00FF00FFu;
    uint32_t cg  = color & 0x0000FF00u;

    for (int j = y; j < y + h; j++) {
        uint32_t *rowp = &s->buf[j * s->pitch];
        for (int i = x; i < x + w; i++) {
            uint32_t px = rowp[i];
            uint32_t rb = ((crb * a + (px & 0x00FF00FFu) * inv + 0x00800080u) >> 8)
                          & 0x00FF00FFu;
            uint32_t g  = ((cg  * a + (px & 0x0000FF00u) * inv + 0x00008000u) >> 8)
                          & 0x0000FF00u;
            rowp[i] = rb | g;
        }
    }
}

void
draw_rounded_outline(surface_t *s, int x, int y, int w, int h,
                     int r, int thickness, uint32_t color)
{
    if (w <= 0 || h <= 0)
        return;
    if (thickness < 1) thickness = 1;
    if (r < 0) r = 0;
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;

    /* Straight edge runs between the corner blocks. */
    draw_fill_rect(s, x + r, y, w - 2 * r, thickness, color);
    draw_fill_rect(s, x + r, y + h - thickness, w - 2 * r, thickness, color);
    draw_fill_rect(s, x, y + r, thickness, h - 2 * r, color);
    draw_fill_rect(s, x + w - thickness, y + r, thickness, h - 2 * r, color);

    /* AA ring in the four r×r corner blocks: per-pixel coverage of the
     * outer arc minus coverage of the inner (deflated) arc. */
    int ri = r - thickness;
    int out2  = (2 * r + 1) * (2 * r + 1);
    int oin2  = (2 * r - 1) * (2 * r - 1);
    int iout2 = (2 * ri + 1) * (2 * ri + 1);
    int iin2  = (2 * ri - 1) * (2 * ri - 1);
    for (int c = 0; c < 4; c++) {
        int left = (c & 1) == 0, top = c < 2;
        int sx = left ? x : x + w - r;
        int sy = top  ? y : y + h - r;
        for (int j = 0; j < r; j++)
            for (int i = 0; i < r; i++) {
                int dx = left ? 2 * (i - r) + 1 : 2 * i + 1;
                int dy = top  ? 2 * (j - r) + 1 : 2 * j + 1;
                int d2 = dx * dx + dy * dy;
                if (d2 >= out2)
                    continue;
                int cov = d2 <= oin2 ? 255
                                     : 255 * (out2 - d2) / (out2 - oin2);
                int cin;
                if (ri <= 0) {
                    int ii = left ? i : r - 1 - i;   /* distance from outer edge */
                    int jj = top  ? j : r - 1 - j;
                    cin = (ii >= thickness && jj >= thickness) ? 255 : 0;
                }
                else if (d2 <= iin2)
                    cin = 255;
                else if (d2 >= iout2)
                    cin = 0;
                else
                    cin = 255 * (iout2 - d2) / (iout2 - iin2);
                if (cov > cin)
                    blend_px(s, sx + i, sy + j, color, cov - cin);
            }
    }
}

/* Composite one ARGB source pixel over a destination pixel. */
static inline uint32_t
blend_argb_over(uint32_t px, uint32_t bg)
{
    uint32_t a = (px >> 24) & 0xFF;
    if (a == 0xFF)
        return px & 0x00FFFFFF;
    uint32_t inv = 255 - a;
    uint32_t r = (((px >> 16) & 0xFF) * a + ((bg >> 16) & 0xFF) * inv) / 255;
    uint32_t g = (((px >> 8) & 0xFF) * a + ((bg >> 8) & 0xFF) * inv) / 255;
    uint32_t b = ((px & 0xFF) * a + (bg & 0xFF) * inv) / 255;
    return (r << 16) | (g << 8) | b;
}

void
draw_blit_alpha_scaled(surface_t *s, int dx, int dy, int dw, int dh,
                       const uint32_t *src, int sw, int sh)
{
    if (!src || dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0)
        return;
    for (int row = 0; row < dh; row++) {
        int y = dy + row;
        if (y < 0 || y >= s->h) continue;
        int sr = row * sh / dh;
        const uint32_t *srow = &src[sr * sw];
        uint32_t *drow = &s->buf[y * s->pitch];
        for (int col = 0; col < dw; col++) {
            int x = dx + col;
            if (x < 0 || x >= s->w) continue;
            uint32_t px = srow[col * sw / dw];
            if (((px >> 24) & 0xFF) == 0) continue;
            drow[x] = blend_argb_over(px, drow[x]);
        }
    }
}

void
draw_blit_scaled_alpha(surface_t *s, int dx, int dy, int dw, int dh,
                       const uint32_t *src, int sw, int sh, int src_pitch,
                       int global_alpha, uint32_t key_color)
{
    if (!src || dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0)
        return;
    if (global_alpha <= 0) return;
    if (global_alpha > 255) global_alpha = 255;
    int a = global_alpha, inv = 255 - a;
    /* Keep the no-key sentinel distinct from an explicit white key. */
    uint32_t key = key_color == 0xFFFFFFFFu ? key_color : key_color & 0x00FFFFFF;
    for (int row = 0; row < dh; row++) {
        int y = dy + row;
        if (y < 0 || y >= s->h) continue;
        int sr = row * sh / dh;
        const uint32_t *srow = &src[sr * src_pitch];
        uint32_t *drow = &s->buf[y * s->pitch];
        for (int col = 0; col < dw; col++) {
            int x = dx + col;
            if (x < 0 || x >= s->w) continue;
            uint32_t px = srow[col * sw / dw] & 0x00FFFFFF;
            if (px == key) continue;
            if (a == 255) { drow[x] = px; continue; }
            uint32_t bg = drow[x];
            uint32_t r = (((px >> 16) & 0xFF) * a + ((bg >> 16) & 0xFF) * inv) / 255;
            uint32_t g = (((px >> 8) & 0xFF) * a + ((bg >> 8) & 0xFF) * inv) / 255;
            uint32_t b = ((px & 0xFF) * a + (bg & 0xFF) * inv) / 255;
            drow[x] = (r << 16) | (g << 8) | b;
        }
    }
}
