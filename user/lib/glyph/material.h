/* Window materials for LUMEN_WIN_FLAG_GLASS clients. The upper byte
 * stores the uncovered fraction of the backdrop, in 256ths. RGB holds
 * the foreground contribution, already weighted. Ordinary 0x00RRGGBB
 * pixels are opaque, as are 0xffRRGGBB pixels from opaque media. */
#ifndef GLYPH_MATERIAL_H
#define GLYPH_MATERIAL_H

#include "glyph_theme.h"

enum glyph_material {
    GLYPH_GLASS_BODY, GLYPH_GLASS_TITLE, GLYPH_GLASS_RAIL,
    GLYPH_GLASS_CARD, GLYPH_GLASS_SELECTION
};

static inline unsigned glyph_glass_strength(enum glyph_material role)
{
    if (g_glyph_theme.glass == GLYPH_SOLID) return 0;
    unsigned light = glyph_theme_light();
    int clear = g_glyph_theme.glass == GLYPH_CLEARER;
    unsigned through = clear ? (light ? 74 : 82) : (light ? 51 : 58);
    switch (role) {
    case GLYPH_GLASS_TITLE: through += 12; break;
    case GLYPH_GLASS_RAIL: through = clear ? (light ? 82 : 90) : (light ? 67 : 76); break;
    case GLYPH_GLASS_CARD: through /= 2; break;
    case GLYPH_GLASS_SELECTION: through /= 4; break;
    case GLYPH_GLASS_BODY: break;
    }
    return through;
}

static inline uint32_t glyph_glass(uint32_t rgb, enum glyph_material role)
{
    unsigned through = glyph_glass_strength(role);
    unsigned a = 256 - through;
    uint32_t rb = ((rgb & 0xff00ff) * a + 0x800080) >> 8;
    uint32_t g = ((rgb & 0xff00) * a + 0x8000) >> 8;
    return (through << 24) | (rb & 0xff00ff) | (g & 0xff00);
}

/* Secondary labels have to survive the brightest and darkest wallpaper. */
static inline uint32_t glyph_glass_muted(void)
{
    if (g_glyph_theme.glass == GLYPH_CLEARER)
        return glyph_theme_light() ? 0x2a3449 : 0xe6edfe;
    return glyph_theme_light() ? 0x364158 : 0xd0d4e5;
}

static inline uint32_t glyph_glass_faint(void)
{
    return glyph_theme_light() ? 0x535d72 : 0xb2bad0;
}

static inline unsigned glyph_transmission(uint32_t pixel)
{
    unsigned t = pixel >> 24;
    return t == 255 ? 0 : t;
}

/* Interpolate coverage along with the RGB lanes. A constant-colored
 * antialiased edge must not leave a matte on the glass beneath it. */
static inline uint32_t glyph_mix_coverage(uint32_t bg, uint32_t fg, unsigned a)
{
    unsigned t = glyph_transmission(bg) * (256 - a) + glyph_transmission(fg) * a;
    return ((t + 128) >> 8) << 24;
}

#endif
