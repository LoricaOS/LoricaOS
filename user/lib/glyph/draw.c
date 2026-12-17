/* draw.c — Framebuffer drawing primitives for Lumen compositor
 *
 * All functions take a surface_t pointer and perform bounds-checked
 * pixel writes. Font rendering uses the Terminus 10x20 bitmap font.
 */
#include "draw.h"
#include "font.h"
#include "terminus20.h"
#include <stdlib.h>
#include <string.h>
#if defined(__SSE2__)
#include <emmintrin.h>
#endif

/* ---- TTF-aware text measurement helpers ---- */

/* UI font size used by Glyph widgets */
#define UI_FONT_SIZE 14

int glyph_label_width(const char *text, int size)
{
    if (g_font_ui)
        return font_text_width(g_font_ui, size, text);
    int len = 0;
    while (text && *text) { font_next(&text); len++; }
    return len * FONT_W;
}

int glyph_text_width(const char *text)
{
    return glyph_label_width(text, UI_FONT_SIZE);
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
    else while (*str) {
        unsigned c = font_next(&str);
        char cell[2] = {c == 0x2026 ? '.' : c < 128 ? (char)c : '?', 0};
        draw_text_t(s, x, y, cell, fg);
        x += FONT_W;
    }
}

void draw_px(surface_t *s, int x, int y, uint32_t c)
{
    if (x >= 0 && x < s->w && y >= 0 && y < s->h)
        s->buf[y * s->pitch + x] = c;
}

/* Clip once without overflowing x+w or y+h for a large offscreen extent. */
static inline int clip_rect(const surface_t *s, int *x, int *y, int *w, int *h)
{
    if (*w <= 0 || *h <= 0 || *x >= s->w || *y >= s->h) return 0;
    if (*x < 0) { *w += *x; *x = 0; }
    if (*y < 0) { *h += *y; *y = 0; }
    if (*w > s->w - *x) *w = s->w - *x;
    if (*h > s->h - *y) *h = s->h - *y;
    return *w > 0 && *h > 0;
}

void draw_fill_rect(surface_t *s, int x, int y, int w, int h, uint32_t c)
{
    if (!clip_rect(s,&x,&y,&w,&h)) return;
    /* Give -O2 a full vector's worth of identical pixels to store, without
     * assuming alignment or touching the neighboring window / row padding. */
    const uint32_t block[4] = {c,c,c,c};
    for (int j = y; j < y + h; j++) {
        uint32_t *row = s->buf + (size_t)j*s->pitch + x;
        int i = 0;
        for (; i <= w-4; i += 4) memcpy(row+i,block,sizeof(block));
        for (; i < w; ++i) row[i] = c;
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
        uint32_t c = glyph_mix_coverage(c1, c2, t + (t >> 7)) |
                     (r << 16) | (g << 8) | b;
        for (i = 0; i < w; i++)
            draw_px(s, x + i, y + j, c);
    }
}

void draw_char(surface_t *s, int x, int y, char ch, uint32_t fg, uint32_t bg)
{
    const uint8_t *glyph = &font_terminus[(unsigned char)ch * FONT_H * 2];
    int row, col;
    for (row = 0; row < FONT_H; row++) {
        uint16_t bits = ((uint16_t)glyph[row * 2] << 8) | glyph[row * 2 + 1];
        for (col = 0; col < FONT_W; col++) {
            uint32_t c = (bits & (0x8000 >> col)) ? fg : bg;
            draw_px(s, x + col, y + row, c);
        }
    }
}

void draw_text(surface_t *s, int x, int y, const char *str,
               uint32_t fg, uint32_t bg)
{
    while (*str) {
        draw_char(s, x, y, *str, fg, bg);
        x += FONT_W;
        str++;
    }
}

void draw_text_t(surface_t *s, int x, int y, const char *str, uint32_t fg)
{
    while (*str) {
        const uint8_t *glyph = &font_terminus[(unsigned char)*str * FONT_H * 2];
        int row, col;
        for (row = 0; row < FONT_H; row++) {
            uint16_t bits = ((uint16_t)glyph[row * 2] << 8) | glyph[row * 2 + 1];
            for (col = 0; col < FONT_W; col++)
                if (bits & (0x8000 >> col))
                    draw_px(s, x + col, y + row, fg);
        }
        x += FONT_W;
        str++;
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
    /* A panel corner partly covers a cutout, not the dark RGB key.
     * Completely untouched pixels keep the exact click-through key. */
    if (bg == C_PANEL_CLEAR && glyph_transmission(color)) bg = 0xfe000000;
    int inv = 255 - alpha;
    uint32_t r = (((color >> 16) & 0xFF) * (unsigned)alpha + ((bg >> 16) & 0xFF) * (unsigned)inv) / 255;
    uint32_t g = (((color >> 8) & 0xFF) * (unsigned)alpha + ((bg >> 8) & 0xFF) * (unsigned)inv) / 255;
    uint32_t b = ((color & 0xFF) * (unsigned)alpha + (bg & 0xFF) * (unsigned)inv) / 255;
    s->buf[y * s->pitch + x] = glyph_mix_coverage(bg, color, alpha + (alpha >> 7)) |
                                (r << 16) | (g << 8) | b;
}

/* All four corners share the same coverage, not necessarily the same
 * background. Walk outwards from the center of the arc, stopping at the rim.
 * For an outline, subtract the coverage of the concentric inner arc. */
static void aa_corners(surface_t *s, int x, int y, int w, int h, int r,
                       int inner, uint32_t color, int alpha)
{
    if (r <= 0) return;
    int in2  = (2 * r - 1) * (2 * r - 1);
    int out2 = (2 * r + 1) * (2 * r + 1);
    int iin2  = inner > 0 ? (2 * inner - 1) * (2 * inner - 1) : 0;
    int iout2 = inner > 0 ? (2 * inner + 1) * (2 * inner + 1) : 0;
    int inside = x >= 0 && y >= 0 && x <= s->w - w && y <= s->h - h;
    for (int j = 0; j < r; j++) {
        int top = y + r - 1 - j, bottom = y + h - r + j;
        int dy = 2 * j + 1;
        for (int i = 0; i < r; i++) {
            int dx = 2 * i + 1;
            int d2 = dx * dx + dy * dy;
            if (d2 >= out2) break;
            if (d2 <= iin2) continue;
            int a = d2 <= in2 ? alpha
                              : alpha * (out2 - d2) / (out2 - in2);
            if (d2 < iout2) a -= 255 * (iout2 - d2) / (iout2 - iin2);
            int left = x + r - 1 - i, right = x + w - r + i;
            if (inside && a == 255) {
                uint32_t *t = s->buf + (size_t)top*s->pitch;
                uint32_t *b = s->buf + (size_t)bottom*s->pitch;
                t[left] = t[right] = b[left] = b[right] = color;
                continue;
            }
            blend_px(s, left,  top,    color, a);
            blend_px(s, right, top,    color, a);
            blend_px(s, left,  bottom, color, a);
            blend_px(s, right, bottom, color, a);
        }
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
 * Same squared-distance coverage trick as aa_corners (no sqrt). */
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
    uint32_t ink = ((((color >> 16) & 0xFF) * 2 / 5) << 16) |
                   ((((color >> 8)  & 0xFF) * 2 / 5) << 8)  |
                    (((color        & 0xFF) * 2 / 5));
    /* Antialiased filled disc: blend `color` over whatever is behind it with a
     * 1px coverage ramp at the edge, so the rim is smooth against the titlebar
     * (no stair-steps). Distances are in half-pixel units (d2 = 4*(dx²+dy²)). */
    int in2  = (2 * r - 1) * (2 * r - 1);
    int out2 = (2 * r + 1) * (2 * r + 1);
    for (int dy = -r - 1; dy <= r + 1; dy++)
        for (int dx = -r - 1; dx <= r + 1; dx++) {
            int d2 = 4 * (dx * dx + dy * dy);
            if (d2 >= out2) continue;
            int a = (d2 <= in2) ? 255 : 255 * (out2 - d2) / (out2 - in2);
            blend_px(s, cx + dx, cy + dy, color, a);
        }
    /* sym: 0 = plain disc (macOS shows the glyph only on hover). */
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

    aa_corners(s, x, y, w, h, r, 0, color, 255);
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
    aa_corners(s, x, y, w, h, r, 0, color, alpha);
}

static uint32_t cover_mix(uint32_t a, uint32_t b, unsigned weight)
{
    unsigned inv = 256 - weight;
    uint32_t rb = (a & 0xff00ff) * inv + (b & 0xff00ff) * weight;
    uint32_t g = (a & 0xff00) * inv + (b & 0xff00) * weight;
    return ((rb >> 8) & 0xff00ff) | ((g >> 8) & 0xff00);
}

void draw_cover(surface_t *dst, const uint32_t *src, int sw, int sh)
{
    int w = dst->w, h = dst->h;
    if (!src || sw <= 0 || sh <= 0 || w <= 0 || h <= 0) return;
    if (w == sw && h == sh) {
        draw_blit(dst, 0, 0, src, sw, sh);
        return;
    }
    int64_t dx = ((int64_t)sw << 16) / w, dy = ((int64_t)sh << 16) / h;
    int64_t step = dx < dy ? dx : dy;
    int64_t x0 = (((int64_t)(sw-1) << 16) - (w-1) * step) / 2;
    int64_t y0 = (((int64_t)(sh-1) << 16) - (h-1) * step) / 2;
    for (int y = 0; y < h; ++y) {
        int64_t v = y0 + y * step;
        if (v < 0) v = 0;
        int sy = v >> 16;
        const uint32_t *a = src + (size_t)sy * sw;
        const uint32_t *b = sy+1 < sh ? a + sw : a;
        uint32_t *row = dst->buf + (size_t)y * dst->pitch;
        for (int x = 0; x < w; ++x) {
            int64_t u = x0 + x * step;
            if (u < 0) u = 0;
            int i = u >> 16, j = i+1 < sw ? i+1 : i;
            unsigned t = (u >> 8) & 255;
            row[x] = cover_mix(cover_mix(a[i],a[j],t),cover_mix(b[i],b[j],t),(v >> 8) & 255);
        }
    }
}

void draw_blit_scaled(surface_t *dst, int dx, int dy, int dw, int dh,
                      const uint32_t *src, int sw, int sh)
{
    int y;
    if (dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0)
        return;

    /* Fixed-point 16.16 stepping — eliminates per-pixel division in inner loop */
    int x_step = (sw << 16) / dw;

    /* Clamp destination to surface bounds for row-level skip */
    int y0 = 0, y1 = dh;
    if (dy < 0) y0 = -dy;
    if (dy + dh > dst->h) y1 = dst->h - dy;
    int x0 = 0, x1 = dw;
    if (dx < 0) x0 = -dx;
    if (dx + dw > dst->w) x1 = dst->w - dx;

    for (y = y0; y < y1; y++) {
        int src_y = y * sh / dh;
        const uint32_t *src_row = src + src_y * sw;
        uint32_t *dst_row = dst->buf + (dy + y) * dst->pitch + dx;
        int x_acc = x0 * x_step;
        for (int x = x0; x < x1; x++) {
            dst_row[x] = src_row[x_acc >> 16];
            x_acc += x_step;
        }
    }
}

void draw_text_center(surface_t *s, int x, int y, int w, const char *str,
                      uint32_t fg, uint32_t bg)
{
    int len = 0;
    const char *p = str;
    while (*p++) len++;
    int text_w = len * FONT_W;
    int offset = (w - text_w) / 2;
    if (offset < 0) offset = 0;
    draw_text(s, x + offset, y, str, fg, bg);
}

const char *glyph_label_fit(const char *src, int size, int max_w, int keep_end,
                            char *out, int outsz)
{
    if (!out || outsz <= 0) return out;
    if (!src) { out[0] = '\0'; return out; }

    const char *p = src;
    int width = glyph_label_width(src, size);
    int cut = width > max_w;
    int marker = cut ? glyph_label_width("…", size) : 0;
    if (cut && (outsz < 4 || marker > max_w)) {
        out[0] = '\0';
        return out;
    }
    int cap = outsz - 1 - (cut ? 3 : 0);
    int budget = max_w - marker;
    if (keep_end) {
        const char *end = src + strlen(src);
        while (*p && (width > budget || end - p > cap)) {
            unsigned c = font_next(&p);
            width -= g_font_ui ? font_advance(g_font_ui, size, c) : FONT_W;
        }
        if (cut) memcpy(out, "…", 3);
        strcpy(out + (cut ? 3 : 0), p);
    } else {
        int used = 0;
        while (*p && used < cap) {
            unsigned c = font_next(&p);
            budget -= g_font_ui ? font_advance(g_font_ui, size, c) : FONT_W;
            if (budget < 0 || p - src > cap) break;
            used = (int)(p - src);
        }
        memcpy(out, src, used);
        strcpy(out + used, cut ? "…" : "");
    }
    return out;
}

const char *glyph_text_elide(const char *src, int max_w, char *out, int outsz)
{
    return glyph_label_fit(src, UI_FONT_SIZE, max_w, 0, out, outsz);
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

/* One row, or a leftover column. Keep the exact upward-rounded reciprocal
 * and round each pass separately. In particular, don't average the high byte. */
static void blur_line(uint32_t *p, int n, int step, int radius, uint32_t recip,
                      uint32_t *tmp)
{
    if (step == 1) memcpy(tmp,p,(size_t)n*sizeof(*p));
    else for (int i = 0; i < n; ++i) tmp[i] = p[(size_t)i*step];

    uint32_t first = tmp[0], last = tmp[n-1];
    unsigned sr = ((first >> 16) & 255) * (radius+1u);
    unsigned sg = ((first >> 8) & 255) * (radius+1u);
    unsigned sb = (first & 255) * (radius+1u);
    for (int i = 1; i <= radius && i < n; ++i) {
        sr += (tmp[i] >> 16) & 255;
        sg += (tmp[i] >> 8) & 255;
        sb += tmp[i] & 255;
    }
    if (radius >= n) {
        unsigned extra = radius-n+1;
        sr += ((last >> 16) & 255) * extra;
        sg += ((last >> 8) & 255) * extra;
        sb += (last & 255) * extra;
    }
    for (int i = 0; i < n; ++i) {
        p[(size_t)i*step] = (tmp[i] & 0xff000000u) | ((sr*recip) & 0xffff0000u) |
                            (((sg*recip) >> 16) << 8) | ((sb*recip) >> 16);
        uint32_t old = i < radius ? first : tmp[i-radius];
        uint32_t add = i >= n-radius-1 ? last : tmp[i+radius+1];
        sr += ((add >> 16) & 255) - ((old >> 16) & 255);
        sg += ((add >> 8) & 255) - ((old >> 8) & 255);
        sb += (add & 255) - (old & 255);
    }
}

#if defined(__SSE2__)
/* SSE2 is part of the x86-64 baseline. Through radius 128, each channel sum
 * fits in 16 unsigned bits (257 * 255), and the original reciprocal still
 * produces at most 255. Larger radii use the full-width scalar arithmetic. */
static inline __m128i blur_load(const uint32_t *p)
{
    __m128i v;
    memcpy(&v, p, sizeof(v));  /* also for unaligned sub-surfaces */
    return v;
}

static inline __m128i blur_pack(__m128i lo, __m128i hi, __m128i scale, __m128i original)
{
    __m128i rgb = _mm_packus_epi16(_mm_mulhi_epu16(lo,scale), _mm_mulhi_epu16(hi,scale));
    __m128i mask = _mm_set1_epi32(0x00ffffff);
    return _mm_or_si128(_mm_and_si128(rgb,mask), _mm_andnot_si128(mask,original));
}

/* Two consecutive window sums: add d0 and d0+d1 to the preceding sum. */
static inline __m128i blur_pair(__m128i sum, __m128i delta)
{
    return _mm_add_epi16(_mm_unpackhi_epi64(sum,sum),
                         _mm_add_epi16(delta,_mm_slli_si128(delta,8)));
}

static void blur_row(uint32_t *p, int w, int radius, __m128i scale, uint32_t *tmp)
{
    /* Pad the source, not the surface. Start with the window centered at -1
     * and allow three spare input pixels for the last partial group. */
    int span = radius*2 + 1;
    uint32_t *line = tmp + radius + 1;
    for (int i = 0; i <= radius; ++i) tmp[i] = p[0];
    memcpy(line,p,(size_t)w*sizeof(*p));
    for (int i = 0; i < radius+3; ++i) line[(size_t)w+i] = p[w-1];
    __m128i zero = _mm_setzero_si128(), sum = zero;
    for (int i = 0; i < span; ++i)
        sum = _mm_add_epi16(sum,_mm_unpacklo_epi8(_mm_set1_epi32(tmp[i]),zero));
    for (size_t i = 0; i < (size_t)w; i += 4) {
        __m128i old = blur_load(tmp+i), add = blur_load(tmp+i+span);
        __m128i lo = blur_pair(sum,_mm_sub_epi16(_mm_unpacklo_epi8(add,zero),
                                                 _mm_unpacklo_epi8(old,zero)));
        sum = blur_pair(lo,_mm_sub_epi16(_mm_unpackhi_epi8(add,zero),
                                         _mm_unpackhi_epi8(old,zero)));
        __m128i colors = blur_pack(lo,sum,scale,blur_load(line+i));
        if (i+4 <= (size_t)w) memcpy(p+i,&colors,sizeof(colors));
        else memcpy(p+i,&colors,(w-i)*sizeof(*p));
    }
}

/* Sweep a cache line's worth of columns together. The incoming row hasn't
 * been touched yet. Save just the last radius rows of this strip in a ring
 * so we can subtract the outgoing pixels after overwriting them. */
enum { BLUR_STRIP = 16 };
static void blur_columns(uint32_t *p, int h, int pitch, int radius,
                         __m128i scale, uint32_t *ring)
{
    __m128i zero = _mm_setzero_si128(), sums[BLUR_STRIP/2];
    __m128i copies = _mm_set1_epi16(radius+1);
    memcpy(ring,p,BLUR_STRIP*sizeof(*p));
    for (int j = 0; j < BLUR_STRIP; j += 4) {
        __m128i c = blur_load(p+j);
        sums[j/2] = _mm_mullo_epi16(_mm_unpacklo_epi8(c,zero),copies);
        sums[j/2+1] = _mm_mullo_epi16(_mm_unpackhi_epi8(c,zero),copies);
    }
    for (int i = 1; i <= radius; ++i) {
        const uint32_t *row = p + (size_t)i*pitch;
        for (int j = 0; j < BLUR_STRIP; j += 4) {
            __m128i c = blur_load(row+j);
            sums[j/2] = _mm_add_epi16(sums[j/2],_mm_unpacklo_epi8(c,zero));
            sums[j/2+1] = _mm_add_epi16(sums[j/2+1],_mm_unpackhi_epi8(c,zero));
        }
    }

    uint32_t *slot = ring;
    for (int i = 0; i < h; ++i) {
        uint32_t *row = p + (size_t)i*pitch;
        const uint32_t *incoming = p + (size_t)(i < h-radius-1 ? i+radius+1 : h-1)*pitch;
        const uint32_t *outgoing = i < radius ? ring : slot;
        for (int j = 0; j < BLUR_STRIP; j += 4) {
            __m128i old = blur_load(outgoing+j), add = blur_load(incoming+j);
            __m128i c = blur_load(row+j);
            __m128i colors = blur_pack(sums[j/2],sums[j/2+1],scale,c);
            memcpy(slot+j,&c,sizeof(c));
            memcpy(row+j,&colors,sizeof(colors));
            __m128i lo = _mm_sub_epi16(_mm_unpacklo_epi8(add,zero),_mm_unpacklo_epi8(old,zero));
            __m128i hi = _mm_sub_epi16(_mm_unpackhi_epi8(add,zero),_mm_unpackhi_epi8(old,zero));
            sums[j/2] = _mm_add_epi16(sums[j/2],lo);
            sums[j/2+1] = _mm_add_epi16(sums[j/2+1],hi);
        }
        slot += BLUR_STRIP;
        if (slot == ring + radius*BLUR_STRIP) slot = ring;
    }
}
#endif

int draw_box_blur(surface_t *s, int x, int y, int w, int h, int radius)
{
    if (radius <= 0 || !clip_rect(s,&x,&y,&w,&h)) return 0;
    uint32_t recip = 1 + 65535u / (2u*radius + 1);
    /* Same one-line allocation for both passes. If a strip's ring wouldn't
     * fit (e.g. unusually large radii), process those columns individually. */
    static uint32_t *tmp;
    static size_t tmp_cap;
    size_t n = w > h ? w : h;
#if defined(__SSE2__)
    size_t padded = (size_t)w + 2u*radius + 4;
    if (radius <= 128 && padded > n) n = padded;
#endif
    if (n > tmp_cap) {
        if (n > SIZE_MAX / sizeof(*tmp)) return 0;
        free(tmp);
        tmp = malloc(n * sizeof(*tmp));
        tmp_cap = tmp ? n : 0;
        if (!tmp) return 0;
    }

    uint32_t *p = s->buf + (size_t)y*s->pitch + x;
    int col = 0;
#if defined(__SSE2__)
    if (radius <= 128) {
        __m128i scale = _mm_set1_epi16(recip);
        for (int i = 0; i < h; ++i)
            blur_row(p + (size_t)i*s->pitch,w,radius,scale,tmp);
        if (radius < h && (size_t)radius <= n/BLUR_STRIP)
            for (; col <= w-BLUR_STRIP; col += BLUR_STRIP)
                blur_columns(p+col,h,s->pitch,radius,scale,tmp);
    } else
#endif
    {
        for (int i = 0; i < h; ++i)
            blur_line(p + (size_t)i*s->pitch,w,1,radius,recip,tmp);
    }
    for (; col < w; ++col)
        blur_line(p+col,h,s->pitch,radius,recip,tmp);
    return 1;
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
    if (!clip_rect(s,&x,&y,&w,&h)) return;

    if (alpha < 0) alpha = 0;
    if (alpha > 255) alpha = 255;
    uint32_t a = (uint32_t)alpha;
    uint32_t inv = 255u - a;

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
            rowp[i] = rb | g | glyph_mix_coverage(px, color, a + (a >> 7));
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

    aa_corners(s, x, y, w, h, r, r - thickness, color, 255);
}

/* Work in units of 1/dw and 1/dh of a source pixel. Each output box has
 * area sw*sh in these units, even for fractional reductions like 144→64.
 * Weight color by covered area: hidden RGB must not tint an edge. */
void draw_resample_argb(uint32_t *dst, int dw, int dh,
                        const uint32_t *src, int sw, int sh)
{
    if (!src || !dst || dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0) return;
    uint64_t area = (uint64_t)sw * sh;
    for (int y = 0; y < dh; ++y) {
        int64_t top = (int64_t)y * sh, bottom = top + sh;
        for (int x = 0; x < dw; ++x) {
            int64_t left = (int64_t)x * sw, right = left + sw;
            uint64_t a = 0, r = 0, g = 0, b = 0;
            for (int64_t j = top / dh; j * dh < bottom; ++j) {
                int64_t y0 = j * dh, y1 = y0 + dh;
                int64_t h = (y1 < bottom ? y1 : bottom) - (y0 > top ? y0 : top);
                for (int64_t i = left / dw; i * dw < right; ++i) {
                    int64_t x0 = i * dw, x1 = x0 + dw;
                    int64_t w = (x1 < right ? x1 : right) - (x0 > left ? x0 : left);
                    uint32_t p = src[j * sw + i];
                    uint64_t weight = (uint64_t)w * h * (p >> 24);
                    a += weight;
                    r += (p >> 16 & 255) * weight;
                    g += (p >> 8 & 255) * weight;
                    b += (p & 255) * weight;
                }
            }
            uint32_t alpha = (a + area/2) / area;
            dst[(size_t)y * dw + x] = !alpha ? 0 :
                (alpha << 24) | ((r+a/2)/a << 16) | ((g+a/2)/a << 8) | (b+a/2)/a;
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
    return glyph_mix_coverage(bg, 0, a + (a >> 7)) | (r << 16) | (g << 8) | b;
}

void
draw_blit_alpha_scaled(surface_t *s, int dx, int dy, int dw, int dh,
                       const uint32_t *src, int sw, int sh)
{
    int x = dx, y = dy, w = dw, h = dh;
    if (!src || sw <= 0 || sh <= 0 || !clip_rect(s,&x,&y,&w,&h)) return;
    int left = x-dx, top = y-dy;
    for (int row = 0; row < h; row++) {
        const uint32_t *in = src + ((int64_t)(top+row) * sh / dh) * sw;
        uint32_t *out = s->buf + (size_t)(y+row) * s->pitch + x;
        /* Cached launcher/dock sprites are already at the requested size. */
        if (dw == sw) {
            for (int col = 0; col < w; ++col) {
                uint32_t px = in[left+col];
                if (px >> 24) out[col] = blend_argb_over(px,out[col]);
            }
        } else {
            /* Increment floor(col*sw/dw) exactly; a truncated fixed-point
             * step would change the sample at some fractional scales. */
            unsigned step = sw/dw, remainder = sw%dw;
            unsigned index = (uint64_t)left*sw/dw, phase = (uint64_t)left*sw%dw;
            for (int col = 0; col < w; ++col) {
                uint32_t px = in[index];
                if (px >> 24) out[col] = blend_argb_over(px,out[col]);
                index += step;
                phase += remainder;
                if (phase >= (unsigned)dw) { phase -= dw; ++index; }
            }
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
    uint32_t key = key_color & 0x00FFFFFF;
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
            drow[x] = glyph_mix_coverage(bg, 0, a + (a >> 7)) |
                      (r << 16) | (g << 8) | b;
        }
    }
}
