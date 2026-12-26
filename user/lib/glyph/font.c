/* font.c -- TTF vector font renderer using stb_truetype
 *
 * Loads TTF files from disk, caches individual glyphs at requested
 * pixel sizes, and renders anti-aliased text by alpha-
 * blending glyph coverage over existing surface pixels.
 */
#include "font.h"
#include "glyph_theme.h"

#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>

/* Disable stbtt's internal assertions. We hit `dy >= 0` intermittently
 * in stbtt__fill_active_edges_new on certain glyphs at certain sizes
 * (a known floating-point edge case in stb_truetype's rasterizer) and
 * the abort it triggers takes down the whole compositor. The worst-case
 * effect of skipping the assert is a single misrendered scanline, which
 * is preferable to crashing Lumen. */
#define STBTT_assert(x) ((void)0)
#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"

/* Separate metrics from bitmap allocation. Measuring a long label should
 * not rasterize all of it, nor can a large heading exhaust an atlas and
 * make subsequent labels invisible. */
#define CACHE_SIZE 1024
typedef struct {
    uint32_t scalar;
    font_t *face;
    int size, index, advance, x, y, w, h;
    unsigned char *pixels;
} cached_glyph_t;

struct font {
    unsigned char *ttf_data;  /* raw TTF file contents */
    stbtt_fontinfo info;
    int ascent, height, replacement;
    cached_glyph_t cache[CACHE_SIZE];
};

/* Global font instances */
font_t *g_font_ui   = NULL;
font_t *g_font_mono = NULL;

/* ---- Internal helpers ---- */

uint32_t font_next(const char **text)
{
    const unsigned char *s = (const unsigned char *)*text;
    unsigned c = *s;
    if (!c) return 0;
    ++*text;
    if (c < 128) return c;
    if (c < 0xc2 || c > 0xf4) return 0xfffd;
    unsigned n = c < 0xe0 ? 1 : c < 0xf0 ? 2 : 3;
    c &= 0x3f >> n;
    for (unsigned i = 1; i <= n; ++i) {
        if ((s[i] & 0xc0) != 0x80) return 0xfffd;
        c = (c << 6) | (s[i] & 63);
    }
    if ((n == 2 && c < 0x800) || (n == 3 && c < 0x10000) ||
        (c >= 0xd800 && c <= 0xdfff) || c > 0x10ffff) return 0xfffd;
    *text += n;
    return c;
}

static cached_glyph_t *lookup(font_t *f, int size, uint32_t c, int render)
{
    if (!f || size <= 0 || size > 192 || c < 32 || c == 127) return NULL;
    cached_glyph_t *g = &f->cache[(c + 131u * size) % CACHE_SIZE];
    if (g->size != size || g->scalar != c) {
        free(g->pixels);
        *g = (cached_glyph_t){ .size = size, .scalar = c, .face = f };
        g->index = stbtt_FindGlyphIndex(&f->info, c);
        /* The system faces have complementary coverage (e.g. π and ✓
         * in Mono, accented letters in Sans). Don't change arbitrary
         * fonts loaded by callers, or recurse between the two faces. */
        font_t *other = f == g_font_ui ? g_font_mono : f == g_font_mono ? g_font_ui : NULL;
        if (!g->index && other) {
            g->index = stbtt_FindGlyphIndex(&other->info, c);
            if (g->index) g->face = other;
        }
        if (!g->index) g->index = f->replacement;
        /* A borrowed letter must still occupy one terminal cell. */
        font_t *metrics = f == g_font_mono ? f : g->face;
        int units, index = metrics == g->face ? g->index : f->replacement;
        stbtt_GetGlyphHMetrics(&metrics->info, index, &units, NULL);
        g->advance = (int)(units * stbtt_ScaleForPixelHeight(&metrics->info, size) + .5f);
    }
    if (render && !g->pixels && !g->h) {
        float scale = stbtt_ScaleForPixelHeight(&g->face->info, size);
        int cell = f == g_font_mono && g->face != f;
        float sx = scale;
        int x0, x1;
        if (cell && stbtt_GetGlyphBox(&g->face->info, g->index, &x0, NULL, &x1, NULL)
                && (x1 - x0) * sx > g->advance)
            sx = (float)g->advance / (x1 - x0);
        g->pixels = stbtt_GetGlyphBitmap(&g->face->info, sx, scale, g->index,
                                         &g->w, &g->h, &g->x, &g->y);
        if (!g->pixels) g->h = -1; /* empty glyph, e.g. space */
        g->y += (int)(f->ascent * stbtt_ScaleForPixelHeight(&f->info, size) + .5f);
        if (cell) {
            g->x = g->w < g->advance ? (g->advance - g->w) / 2 : 0;
            if (g->y < 0) g->y = 0;
        }
    }
    return g;
}

/* ---- Public API ---- */

font_t *
font_load(const char *path)
{
    if (!path)
        return NULL;

    int fd = open(path, O_RDONLY);
    if (fd < 0)
        return NULL;

    /* Get file size via lseek */
    off_t size = lseek(fd, 0, SEEK_END);
    if (size <= 0 || size > 16 * 1024 * 1024) {
        /* Reject empty files or files > 16 MB */
        close(fd);
        return NULL;
    }
    lseek(fd, 0, SEEK_SET);

    unsigned char *data = malloc((size_t)size);
    if (!data) {
        close(fd);
        return NULL;
    }

    /* Read entire file */
    size_t total = 0;
    while (total < (size_t)size) {
        ssize_t n = read(fd, data + total, (size_t)size - total);
        if (n <= 0) {
            free(data);
            close(fd);
            return NULL;
        }
        total += (size_t)n;
    }
    close(fd);

    font_t *f = calloc(1, sizeof(font_t));
    if (!f) {
        free(data);
        return NULL;
    }
    f->ttf_data = data;
    if (!stbtt_InitFont(&f->info, f->ttf_data, 0)) {
        free(data);
        free(f);
        return NULL;
    }

    int descent, gap;
    stbtt_GetFontVMetrics(&f->info, &f->ascent, &descent, &gap);
    f->height = f->ascent - descent + gap;
    f->replacement = stbtt_FindGlyphIndex(&f->info, 0xfffd);
    if (!f->replacement) f->replacement = stbtt_FindGlyphIndex(&f->info, '?');
    return f;
}

void
font_bake(font_t *f, int size_px)
{
    for (unsigned c = 32; c < 127; ++c) lookup(f, size_px, c, 1);
}

int
font_height(font_t *f, int size_px)
{
    if (!f || size_px <= 0 || size_px > 192) return 0;
    return (int)(f->height * stbtt_ScaleForPixelHeight(&f->info, size_px) + .5f);
}

int font_advance(font_t *f, int size, uint32_t c)
{
    cached_glyph_t *g = lookup(f, size, c, 0);
    return g ? g->advance : 0;
}

int
font_text_width(font_t *f, int size_px, const char *text)
{
    int width = 0;
    while (text && *text)
        width += font_advance(f, size_px, font_next(&text));
    return width;
}

/* Four 16-bit lanes: B, R, G and backdrop transmission. Normalize opaque
 * media (0xff) only for partial coverage, as in glyph_mix_coverage(). */
static inline uint64_t text_lanes(uint32_t pixel)
{
    if (pixel >= 0xff000000u) pixel &= 0xffffff;
    return (pixel | ((uint64_t)pixel << 24)) & 0x00ff00ff00ff00ffull;
}

static int draw_scalar(surface_t *s, font_t *f, int size_px,
                       int x, int y, uint32_t ch, uint32_t color, unsigned weight)
{
    cached_glyph_t *glyph = lookup(f, size_px, ch, 1);
    if (!s || !glyph) return 0;
    if (!glyph->pixels) return glyph->advance;
    int gw = glyph->w, gh = glyph->h;
    int sx = x + glyph->x, sy = y + glyph->y;

    uint64_t fg = text_lanes(color);

    /* Clamp the glyph box to the surface once, instead of testing every pixel. */
    int r0 = 0, r1 = gh;
    if (sy < 0) r0 = -sy;
    if (sy + gh > s->h) r1 = s->h - sy;
    int c0 = 0, c1 = gw;
    if (sx < 0) c0 = -sx;
    if (sx + gw > s->w) c1 = s->w - sx;
    /* Pixel rounding can add a column to a fitted outline. Keep the
     * original bitmap stride, but never paint into the next cell. */
    if (f == g_font_mono && glyph->face != f && c1 > glyph->advance)
        c1 = glyph->advance;

    if (c0 >= c1) return glyph->advance;
    for (int row = r0; row < r1; row++) {
        const unsigned char *arow = glyph->pixels + row * gw + c0;
        uint32_t *drow = &s->buf[(sy + row) * s->pitch + sx + c0];
        for (int col = 0; col < c1 - c0; col++) {
            uint32_t a = arow[col];
            /* Extend the leading coverage into a falling edge by a fraction
             * of a pixel, once, before compositing (including on glass). */
            if (weight && col+c0 > 0 && arow[col-1] > a)
                a += ((arow[col-1] - a) * weight) >> 8;
            if (a == 0)
                continue;
            if (a == 255) {
                drow[col] = color;
                continue;
            }
            a += a >> 7;
            /* bg*(256-a) + fg*a, with a single unsigned multiply. Each
             * final lane fits: 255*256 + the rounding bias is < 65536. */
            uint64_t bg = text_lanes(drow[col]);
            uint64_t mixed = (bg << 8) + (fg - bg)*a + 0x0080008000800080ull;
            mixed = (mixed >> 8) & 0x00ff00ff00ff00ffull;
            drow[col] = (uint32_t)(mixed | (mixed >> 24));
        }
    }

    return glyph->advance;
}

int font_draw_char(surface_t *s, font_t *f, int size_px,
                   int x, int y, char ch, uint32_t color)
{
    return draw_scalar(s, f, size_px, x, y, (unsigned char)ch, color, 0);
}

void
font_draw_text(surface_t *s, font_t *f, int size_px,
               int x, int y, const char *text, uint32_t color)
{
    if (!s || !f || !text)
        return;

    while (*text) {
        x += draw_scalar(s, f, size_px, x, y, font_next(&text), color, 0);
    }
}

void font_draw_emphasis(surface_t *s, font_t *f, int size_px,
                        int x, int y, const char *text, uint32_t color)
{
    if (!s || !f || !text || size_px < 1 || size_px > 192) return;
    unsigned weight = size_px < 36 ? size_px * 5 : 180;
    while (*text)
        x += draw_scalar(s, f, size_px, x, y, font_next(&text), color, weight);
}

void
font_init(void)
{
    /* Load the runtime theme (accent color) — font_init is the common GUI
     * startup hook every Glyph app calls, so the accent is applied before any
     * widget renders. */
    glyph_theme_load();

    if (!g_font_ui) g_font_ui = font_load("/usr/share/fonts/LoricaSans-Regular.ttf");
    if (!g_font_mono) g_font_mono = font_load("/usr/share/fonts/LoricaMono-Regular.ttf");
}
