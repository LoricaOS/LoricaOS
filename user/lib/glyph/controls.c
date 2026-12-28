#include "controls.h"
#include "font.h"
#include "layout.h"
#include "lumen_proto.h"
#include <math.h>

/* Interpolate both the foreground contribution and backdrop coverage. */
static uint32_t mix(uint32_t a, uint32_t b, unsigned t)
{
    unsigned u = 256 - t;
    return glyph_mix_coverage(a,b,t) |
           ((((a & 0xff00ff) * u + (b & 0xff00ff) * t) >> 8) & 0xff00ff) |
           ((((a & 0x00ff00) * u + (b & 0x00ff00) * t) >> 8) & 0x00ff00);
}

void glyph_ui_begin(glyph_ui_t *u, surface_t *s, int width)
{
    u->surface = s;
    u->width = width;
    u->height = s->h * width / s->w;
    u->count = 0;
    int light = glyph_theme_light();
    glyph_colors_t *p = &u->colors;
    p->canvas = light ? 0xf5f8fe : 0x111728;
    p->raised = light ? 0xffffff : 0x252e45;
    p->recessed = light ? 0xe6edf7 : 0x0c1120;
    p->rail = light ? 0xe5ecf8 : 0x0c1224;
    p->line = light ? 0xcdd8e9 : 0x35415c;
    p->ink = THEME_TEXT;
    p->muted = THEME_TEXT_DIM;
    p->faint = THEME_TEXT_FAINT;
    /* The brighter presets need more darkening for white text in the
     * light palette, including when the button is pressed. */
    int green = (THEME_ACCENT >> 8) & 255;
    p->accent = light ? mix(THEME_ACCENT, 0, green >= 130 ? 116 : 92) :
                        mix(THEME_ACCENT, 0xffffff, 128);
    p->on_accent = light ? 0xffffff : 0x111329;
    p->tint = mix(p->canvas, THEME_ACCENT, light ? 30 : 54);
    p->error = light ? 0xaf1d37 : 0xff9199;
}

void glyph_ui_begin_glass(glyph_ui_t *u, surface_t *s, int width)
{
    glyph_ui_begin(u, s, width);
    glyph_colors_t *p = &u->colors;
    p->canvas = glyph_glass(p->canvas, GLYPH_GLASS_BODY);
    p->raised = glyph_glass(p->raised, GLYPH_GLASS_CARD);
    p->recessed = glyph_glass(p->recessed, GLYPH_GLASS_CARD);
    p->rail = glyph_glass(p->rail, GLYPH_GLASS_RAIL);
    p->line = glyph_glass(p->line, GLYPH_GLASS_BODY);
    p->tint = glyph_glass(p->tint, GLYPH_GLASS_SELECTION);
    p->muted = glyph_glass_muted();
    p->faint = glyph_glass_faint();
}

int glyph_px(const glyph_ui_t *u, int n)
{
    int half = u->width / 2;
    return ((int64_t)n * u->surface->w + (n < 0 ? -half : half)) / u->width;
}

glyph_rect_t glyph_pixels(const glyph_ui_t *u, glyph_rect_t r)
{
    int x = glyph_px(u, r.x), y = glyph_px(u, r.y);
    return (glyph_rect_t){ x, y, glyph_px(u, r.x + r.w) - x, glyph_px(u, r.y + r.h) - y };
}

static int logical_width(const glyph_ui_t *u, int pixels)
{
    return ((int64_t)pixels * u->width + u->surface->w - 1) / u->surface->w;
}

int glyph_ui_width(const glyph_ui_t *u, int size, const char *text)
{
    return logical_width(u,glyph_label_width(text,glyph_px(u,size)));
}

static void label(glyph_ui_t *u, glyph_rect_t r, int size, enum glyph_align align,
                  const char *text, uint32_t ink, int emphasis)
{
    if (!text || !*text) return;
    r = glyph_pixels(u, r);
    surface_t s = *u->surface;
    if (r.w <= 0 || r.h <= 0 || r.x >= s.w || r.y >= s.h ||
        r.x <= -r.w || r.y <= -r.h) return;
    /* Fit and align in the original row, even when scrolling clips it.
     * Restrict the drawing surface to the visible part of that row. */
    int left = r.x > 0 ? r.x : 0, top = r.y > 0 ? r.y : 0;
    s.buf += top * s.pitch + left;
    if (s.w > r.x + r.w) s.w = r.x + r.w;
    if (s.h > r.y + r.h) s.h = r.y + r.h;
    s.w -= left;
    s.h -= top;
    int px = glyph_px(u, size);
    char fitted[256];
    int w = glyph_label_width(text, px);
    if (w > r.w) {
        text = glyph_label_fit(text, px, r.w, align == GLYPH_RIGHT, fitted, sizeof(fitted));
        w = glyph_label_width(text, px);
    }
    int x = align == GLYPH_RIGHT ? r.w - w : align == GLYPH_CENTER ? (r.w - w) / 2 : 0;
    int h = g_font_ui ? font_height(g_font_ui, px) : FONT_H;
    x += r.x - left;
    int y = (r.h - h) / 2 + r.y - top;
    if (!g_font_ui) draw_text_ui(&s, x, y, text, ink);
    else if (emphasis) font_draw_emphasis(&s, g_font_ui, px, x, y, text, ink);
    else font_draw_text(&s, g_font_ui, px, x, y, text, ink);
}

void glyph_ui_text(glyph_ui_t *u, glyph_rect_t r, int size, enum glyph_align align,
                   const char *text, uint32_t ink)
{
    label(u,r,size,align,text,ink,size >= 24);
}

void glyph_ui_heading(glyph_ui_t *u, glyph_rect_t r, int size, enum glyph_align align,
                      const char *text, uint32_t ink)
{
    label(u,r,size,align,text,ink,1);
}

void glyph_ui_box(glyph_ui_t *u, glyph_rect_t r, int radius, uint32_t fill)
{
    if (r.w <= 0 || r.h <= 0) return;
    r = glyph_pixels(u, r);
    draw_rounded_rect(u->surface, r.x, r.y, r.w, r.h, glyph_px(u, radius), fill);
}

void glyph_ui_outline(glyph_ui_t *u, glyph_rect_t r, int radius, int weight, uint32_t ink)
{
    r = glyph_pixels(u, r);
    draw_rounded_outline(u->surface, r.x, r.y, r.w, r.h, glyph_px(u, radius),
                         glyph_px(u, weight), ink);
}

/* Small, round-ended strokes on a 24-unit grid. These symbols don't depend
 * on a private icon font. Negative radii draw a ring. */
static void stroke(surface_t *s, glyph_rect_t r, uint32_t ink,
                   float x, float y, float x2, float y2, float radius)
{
    float k = r.w / 24.f;
    float dx = x2 - x, dy = y2 - y, len = dx*dx + dy*dy;
    float inv = len ? 1.f / len : 0;
    /* Most segments cover only a small part of the symbol. Bound the capsule
     * (or the ring's outer radius), keeping an extra pixel for the AA ramp.
     * Evaluate the same distance and coverage at the original pixel centers. */
    float pad = radius > 0 ? radius : 1.f - radius;
    int left   = (int)(((x < x2 ? x : x2) - pad) * k) - 1;
    int top    = (int)(((y < y2 ? y : y2) - pad) * k) - 1;
    int right  = (int)(((x > x2 ? x : x2) + pad) * k) + 2;
    int bottom = (int)(((y > y2 ? y : y2) + pad) * k) + 2;
    if (left < 0) left = 0;
    if (top < 0) top = 0;
    if (right > r.w) right = r.w;
    if (bottom > r.h) bottom = r.h;
    if (r.x >= s->w || r.y >= s->h || r.x <= -right || r.y <= -bottom) return;
    if (left + r.x < 0) left = -r.x;
    if (top + r.y < 0) top = -r.y;
    if (right + r.x > s->w) right = s->w - r.x;
    if (bottom + r.y > s->h) bottom = s->h - r.y;
    for (int j = top; j < bottom; ++j) {
        float v = (j + .5f) / k - y;
        for (int i = left; i < right; ++i) {
            float a = (i + .5f) / k - x;
            float t = (a*dx + v*dy) * inv;
            t = t < 0 ? 0 : t > 1 ? 1 : t;
            float b = v - t*dy;
            a -= t*dx;
            float d = sqrtf(a*a + b*b);
            float coverage = .5f + k * (radius > 0 ? radius - d : 1.f - fabsf(d + radius));
            if (coverage <= 0) continue;
            uint32_t *p = s->buf + (size_t)(r.y+j) * s->pitch + (r.x+i);
            *p = coverage >= 1 ? ink : mix(*p, ink, (unsigned)(coverage * 256));
        }
    }
}

void glyph_ui_symbol(glyph_ui_t *u, glyph_rect_t r, enum glyph_symbol symbol, uint32_t ink)
{
    r = glyph_pixels(u, r);
    int n = r.w < r.h ? r.w : r.h;
    if (n <= 0) return;
    r.x += (r.w - n) / 2;
    r.y += (r.h - n) / 2;
    r.w = r.h = n;
#define LINE(a,b,c,d) stroke(u->surface, r, ink, a,b,c,d, 1)
#define RING(a,b,n) stroke(u->surface, r, ink, a,b,a,b, -(n))
    switch (symbol) {
    case GLYPH_BACKSPACE:
        LINE(2,12,8,5); LINE(8,5,22,5); LINE(22,5,22,19);
        LINE(22,19,8,19); LINE(8,19,2,12); LINE(11,9,17,15); LINE(11,15,17,9);
        break;
    case GLYPH_CLOCK:
        RING(12,12,9); LINE(12,7,12,12); LINE(12,12,16,14);
        break;
    case GLYPH_CHECK:
        LINE(4,12,10,18); LINE(10,18,20,6);
        break;
    case GLYPH_BACK: case GLYPH_NEXT: {
        int x = symbol == GLYPH_NEXT ? 19 : 5;
        LINE(5,12,19,12); LINE(12,5,x,12); LINE(12,19,x,12);
        break;
    }
    case GLYPH_LOCK:
        LINE(8,11,8,7); LINE(8,7,10,4); LINE(10,4,14,4); LINE(14,4,16,7); LINE(16,7,16,11);
        LINE(5,11,19,11); LINE(5,11,5,20); LINE(19,11,19,20); LINE(5,20,19,20);
        LINE(12,15,12,16);
        break;
    case GLYPH_USER:
        RING(12,8,4); LINE(4,20,6,16); LINE(6,16,10,15); LINE(10,15,14,15);
        LINE(14,15,18,16); LINE(18,16,20,20);
        break;
    case GLYPH_DISK:
        LINE(3,13,6,5); LINE(6,5,18,5); LINE(18,5,21,13); LINE(3,13,21,13);
        LINE(3,13,3,19); LINE(21,13,21,19); LINE(3,19,21,19); LINE(16,16,17,16);
        break;
    case GLYPH_WARNING:
        RING(12,12,9); LINE(12,7,12,12); LINE(12,16,12,16);
        break;
    case GLYPH_SEARCH:
        RING(10,10,6.5f); LINE(15,15,21,21);
        break;
    case GLYPH_WINDOW:
        LINE(3,5,21,5); LINE(3,9,21,9); LINE(3,5,3,19);
        LINE(21,5,21,19); LINE(3,19,21,19);
        break;
    case GLYPH_BELL:
        LINE(12,3,12,4); LINE(12,4,8,5); LINE(8,5,6,9); LINE(6,9,6,14);
        LINE(6,14,4,17); LINE(4,17,20,17); LINE(20,17,18,14); LINE(18,14,18,9);
        LINE(18,9,16,5); LINE(16,5,12,4); LINE(10,20,14,20);
        break;
    case GLYPH_POWER:
        LINE(12,3,12,11); LINE(7,6,4,10); LINE(4,10,4,15); LINE(4,15,7,19);
        LINE(7,19,12,21); LINE(12,21,17,19); LINE(17,19,20,15);
        LINE(20,15,20,10); LINE(20,10,17,6);
        break;
    case GLYPH_LOGOUT:
        LINE(11,4,4,4); LINE(4,4,4,20); LINE(4,20,11,20);
        LINE(10,12,21,12); LINE(16,7,21,12); LINE(16,17,21,12);
        break;
    case GLYPH_HOME:
        LINE(2,11,12,3); LINE(12,3,22,11); LINE(5,9,5,20); LINE(19,9,19,20);
        LINE(5,20,10,20); LINE(10,20,10,14); LINE(10,14,14,14);
        LINE(14,14,14,20); LINE(14,20,19,20);
        break;
    case GLYPH_TERMINAL:
        LINE(4,5,11,12); LINE(11,12,4,19); LINE(12,19,21,19);
        break;
    case GLYPH_REFRESH:
        LINE(20,5,20,10); LINE(20,10,15,10); LINE(20,10,17,5);
        LINE(17,5,12,4); LINE(12,4,7,6); LINE(7,6,4,10);
        LINE(4,19,4,14); LINE(4,14,9,14); LINE(4,14,7,19);
        LINE(7,19,12,20); LINE(12,20,17,18); LINE(17,18,20,14);
        break;
    case GLYPH_EYE:
        LINE(2,12,7,7); LINE(7,7,12,6); LINE(12,6,17,7); LINE(17,7,22,12);
        LINE(2,12,7,17); LINE(7,17,12,18); LINE(12,18,17,17); LINE(17,17,22,12);
        RING(12,12,2.5f);
        break;
    case GLYPH_SUN:
        RING(12,12,5); LINE(12,2,12,4); LINE(12,20,12,22);
        LINE(2,12,4,12); LINE(20,12,22,12);
        LINE(5,5,6.5f,6.5f); LINE(17.5f,17.5f,19,19);
        LINE(5,19,6.5f,17.5f); LINE(17.5f,6.5f,19,5);
        break;
    case GLYPH_DISPLAY:
        LINE(3,4,21,4); LINE(21,4,21,17); LINE(21,17,3,17); LINE(3,17,3,4);
        LINE(12,17,12,21); LINE(8,21,16,21);
        break;
    case GLYPH_POINTER:
        LINE(5,3,20,13); LINE(20,13,14,14); LINE(14,14,18,20);
        LINE(18,20,15,22); LINE(15,22,11,15); LINE(11,15,7,19); LINE(7,19,5,3);
        break;
    case GLYPH_NETWORK:
        RING(12,12,9); LINE(3,12,21,12);
        LINE(12,3,9,8); LINE(9,8,9,16); LINE(9,16,12,21);
        LINE(12,3,15,8); LINE(15,8,15,16); LINE(15,16,12,21);
        break;
    case GLYPH_GRID:
        for (int x=4; x<=14; x+=10) for (int y=4; y<=14; y+=10) {
            LINE(x,y,x+6,y); LINE(x+6,y,x+6,y+6);
            LINE(x+6,y+6,x,y+6); LINE(x,y+6,x,y);
        }
        break;
    case GLYPH_INFO:
        RING(12,12,9); LINE(12,7,12,7.5f); LINE(12,11,12,17);
        break;
    case GLYPH_SPEAKER:
        LINE(3,9,7,9); LINE(7,9,12,5); LINE(12,5,12,19);
        LINE(12,19,7,15); LINE(7,15,3,15); LINE(3,15,3,9);
        LINE(15.5f,9,17,12); LINE(17,12,15.5f,15);
        LINE(18,6,20,9); LINE(20,9,20,15); LINE(20,15,18,18);
        break;
    case GLYPH_CLOSE:
        LINE(6,6,18,18); LINE(6,18,18,6);
        break;
    case GLYPH_WIFI:
        LINE(2,9,5,7); LINE(5,7,9,6); LINE(9,6,15,6);
        LINE(15,6,19,7); LINE(19,7,22,9);
        LINE(5,12.5f,8,11); LINE(8,11,12,10.5f);
        LINE(12,10.5f,16,11); LINE(16,11,19,12.5f);
        LINE(8.5f,16,10,15.25f); LINE(10,15.25f,14,15.25f); LINE(14,15.25f,15.5f,16);
        LINE(12,19,12,19.5f);
        break;
    case GLYPH_NONE: break;
    }
#undef LINE
#undef RING
}

glyph_widget_state_t glyph_ui_add(glyph_ui_t *u, int id, glyph_rect_t r, int flags)
{
    if (!id || (flags & GLYPH_DISABLED) || r.w <= 0 || r.h <= 0 ||
        u->count == GLYPH_MAX_CONTROLS) {
        if (id == u->focus) u->focus = 0;
        if (id == u->pressed) u->pressed = 0;
        if (id == u->hover) u->hover = 0;
        return GLYPH_WS_DISABLED;
    }
    u->order[u->count].id = id;
    u->order[u->count++].pixels = glyph_pixels(u, r);
    if (u->hover == id) return u->pressed == id ? GLYPH_WS_PRESSED : GLYPH_WS_HOVER;
    return (flags & GLYPH_SELECTED) ? GLYPH_WS_SELECTED : GLYPH_WS_NORMAL;
}

int glyph_ui_cycle(glyph_ui_t *u, int dir)
{
    if (!u->count) return u->focus = 0;
    int i = 0;
    while (i < u->count && u->order[i].id != u->focus) ++i;
    if (i == u->count && dir > 0) i = -1;
    i = (i + (dir > 0 ? 1 : -1) + u->count) % u->count;
    return u->focus = u->order[i].id;
}

int glyph_ui_hit(const glyph_ui_t *u, int x, int y)
{
    for (int i = 0; i < u->count; ++i) {
        glyph_rect_t r = u->order[i].pixels;
        if (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h)
            return u->order[i].id;
    }
    return 0;
}

int glyph_ui_pointer(glyph_ui_t *u, int x, int y, int event, int buttons)
{
    u->hover = glyph_ui_hit(u, x, y);
    if (event == LUMEN_MOUSE_DOWN && (buttons & 1)) u->pressed = u->hover;
    if (event == LUMEN_MOUSE_UP) {
        int id = u->pressed;
        u->pressed = 0;
        if (id && id == u->hover) return id;
    }
    return 0;
}

static void focus(glyph_ui_t *u, glyph_rect_t r, int radius)
{
    glyph_ui_outline(u, glyph_inset(r, -3), radius + 3, FOCUS_RING_W, u->colors.accent);
}

/* Keep disabled captions readable over a dark wallpaper through light glass. */
static uint32_t disabled_ink(glyph_colors_t p)
{
    return glyph_theme_light() ? mix(p.faint,p.ink,48) : p.faint;
}

void glyph_ui_button(glyph_ui_t *u, int id, glyph_rect_t r, enum glyph_role role,
                     int flags, const char *label, int size, enum glyph_symbol symbol)
{
    glyph_widget_state_t state = glyph_ui_add(u, id, r, flags);
    if (r.w <= 0 || r.h <= 0) return;
    glyph_colors_t p = u->colors;
    int selected = flags & GLYPH_SELECTED;
    int radius = role == GLYPH_SEGMENT || r.h < 36 ? 8 : 11;
    uint32_t bg = p.raised, fg = p.ink;
    switch (role) {
    case GLYPH_SEGMENT:
        if (!selected) { bg = p.recessed; fg = p.muted; }
        break;
    case GLYPH_SUBTLE: bg = p.recessed; break;
    case GLYPH_TINTED: bg = p.tint; fg = p.accent; break;
    case GLYPH_PRIMARY: bg = p.accent; fg = p.on_accent; break;
    case GLYPH_DANGER: bg = 0xb42340; fg = 0xffffff; break;
    case GLYPH_NEUTRAL: break;
    }
    int pressed = state == GLYPH_WS_PRESSED;
    int hovered = state == GLYPH_WS_HOVER;
    int disabled = state == GLYPH_WS_DISABLED;
    if (disabled) { bg = p.recessed; fg = disabled_ink(p); }
    else if (pressed || hovered) {
        /* Preserve the contrast of accent text on translucent selection fills. */
        int amount = role == GLYPH_TINTED ? (pressed ? 14 : 7) : (pressed ? 22 : 12);
        bg = mix(bg, fg, amount);
    }
    /* No displaced geometry on hover or press. A shallow contact shadow,
     * fine lip and separate keyboard ring distinguish depth from focus. */
    int raised = !disabled && role != GLYPH_SUBTLE && (role != GLYPH_SEGMENT || selected);
    if (raised && !pressed) {
        glyph_rect_t shadow = r;
        shadow.y += 2;
        glyph_ui_box(u,shadow,radius,mix(p.canvas,0,glyph_theme_light() ? 19 : 96));
    }
    glyph_ui_box(u, r, radius, bg);
    if (raised || hovered || pressed) {
        uint32_t rim = mix(bg,p.ink,24);
        if (role == GLYPH_SEGMENT && selected) rim = p.accent;
        else if (hovered || pressed) {
            uint32_t edge = role == GLYPH_PRIMARY || role == GLYPH_DANGER ? fg : p.accent;
            rim = mix(bg,edge,pressed ? 140 : 92);
        }
        glyph_ui_outline(u,r,radius,1,rim);
        if (raised && !pressed && r.w > 2*radius)
            glyph_ui_box(u,(glyph_rect_t){r.x+radius,r.y,r.w-2*radius,1},0,
                         mix(rim,0xffffff,glyph_theme_light() ? 20 : 25));
    }
    if (u->focus == id && !disabled) {
        /* Segments can touch, and compact toolbar actions have 2px gaps. */
        if (role == GLYPH_SEGMENT)
            glyph_ui_outline(u,r,radius,FOCUS_RING_W,p.accent);
        else if (r.h <= 36) {
            if (role == GLYPH_PRIMARY)
                glyph_ui_outline(u,r,radius,1,p.on_accent);
            glyph_ui_outline(u,glyph_inset(r,-2),radius+2,FOCUS_RING_W,p.accent);
        } else focus(u, r, radius);
    }
    glyph_rect_t content = glyph_inset4(r,0,SP_1,0,SP_1);
    if (symbol != GLYPH_NONE) {
        int width = label && *label ? glyph_ui_width(u,size,label) : 0;
        /* Preserve the whole action name before spending space on an icon. */
        if (!width) {
            if (content.w > 22) {
                content.x += (content.w - 22) / 2;
                content.w = 22;
            }
            glyph_ui_symbol(u,content,symbol,fg);
            return;
        }
        if (width + 18 + SP_2 <= content.w) {
            int x = content.x + (content.w - width - 18 - SP_2) / 2;
            glyph_ui_symbol(u,(glyph_rect_t){x,r.y,18,r.h},symbol,fg);
            glyph_cut_left(&content,18,SP_2);
        }
    }
    if (selected || role == GLYPH_PRIMARY || role == GLYPH_DANGER)
        glyph_ui_heading(u,content,size,GLYPH_CENTER,label,fg);
    else glyph_ui_text(u,content,size,GLYPH_CENTER,label,fg);
}

void glyph_ui_field(glyph_ui_t *u, int id, glyph_rect_t r, int flags,
                    const char *value, const char *hint, enum glyph_symbol icon)
{
    int disabled = glyph_ui_add(u, id, r, flags) == GLYPH_WS_DISABLED;
    glyph_colors_t p = u->colors;
    int active = u->focus == id && !disabled;
    uint32_t edge = flags & GLYPH_INVALID ? p.error : active ? p.accent :
                    !disabled && u->hover == id ? p.muted : p.line;
    if (disabled) p.ink = p.muted = disabled_ink(p);
    glyph_ui_box(u, r, R_MD, glyph_theme_light() && !disabled ? p.raised : p.recessed);
    glyph_ui_outline(u, r, R_MD, active || (flags & GLYPH_INVALID) ? 2 : 1, edge);
    /* Preserve the error outline when keyboard focus moves onto the field. */
    if (active && (flags & GLYPH_INVALID)) focus(u,r,R_MD);
    r = glyph_inset4(r, 0, SP_3, 0, SP_3);
    if (icon && r.w >= 19 + SP_2 + 2*FONT_W)
        glyph_ui_symbol(u, glyph_cut_left(&r, 19, SP_2), icon, active ? edge : p.muted);
    if (r.w < 5 || r.h < 1) return;
    int caret = r.x;
    if (!*value) {
        glyph_ui_text(u, glyph_inset4(r,0,0,0,4), GLYPH_BODY, GLYPH_LEFT, hint, p.muted);
    } else if (flags & GLYPH_SECRET) {
        while (*value && caret + 10 <= r.x + r.w - 4 && r.h >= 6) {
            value = font_cluster_end(value);
            glyph_ui_box(u, (glyph_rect_t){caret+2,r.y+r.h/2-3,6,6}, 3, p.ink);
            caret += 10;
        }
    } else {
        /* Keep the caret on the same rounded boundary as the visible run. */
        int size = glyph_px(u,GLYPH_BODY);
        int limit = (int)((int64_t)(r.w - 4) * u->surface->w / u->width);
        value = font_fit(g_font_ui, size, value, limit, SIZE_MAX, 1, 0);
        glyph_ui_text(u, r, GLYPH_BODY, GLYPH_LEFT, value, p.ink);
        caret += logical_width(u, glyph_label_width(value, size));
    }
    if (active) {
        int h = r.h > 24 ? 19 : r.h - 4;
        glyph_ui_box(u,(glyph_rect_t){caret,r.y+(r.h-h)/2,2,h},1,edge);
    }
}

void glyph_ui_switch(glyph_ui_t *u, int id, glyph_rect_t r, const char *label, int on)
{
    glyph_widget_state_t state = glyph_ui_add(u, id, r, 0);
    glyph_colors_t p = u->colors;
    glyph_rect_t track = glyph_cut_right(&r, 44, SP_3);
    track.y += (r.h - 24) / 2;
    track.h = 24;
    uint32_t fill = on ? p.accent : mix(p.recessed,p.muted,100);
    if (state == GLYPH_WS_HOVER || state == GLYPH_WS_PRESSED)
        fill = mix(fill, p.ink, state == GLYPH_WS_PRESSED ? 64 : 32);
    glyph_ui_box(u, track, 12, fill);
    glyph_ui_outline(u,track,12,1,mix(fill,0,23));
    if (on) glyph_ui_symbol(u,(glyph_rect_t){track.x+4,track.y+4,16,16},GLYPH_CHECK,p.on_accent);
    glyph_ui_box(u,(glyph_rect_t){track.x+(on ? 23 : 3),track.y+4,18,18},9,mix(fill,0,76));
    glyph_ui_box(u, (glyph_rect_t){track.x + (on ? 23 : 3),track.y+3,18,18}, 9,
                 on ? p.on_accent : 0xffffff);
    if (u->focus == id) focus(u, track, 12);
    glyph_ui_text(u, r, GLYPH_LABEL, GLYPH_LEFT, label, p.ink);
}

void glyph_ui_progress(glyph_ui_t *u, glyph_rect_t r, int percent)
{
    glyph_ui_box(u, r, r.h / 2, u->colors.line);
    if (percent <= 0) return;
    if (percent < 100) r.w = (r.w * percent + 99) / 100;
    glyph_ui_box(u, r, r.h / 2, u->colors.accent);
}
