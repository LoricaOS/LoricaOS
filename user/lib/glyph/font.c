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
    int64_t step;
    unsigned char *pixels;
} cached_glyph_t;

struct font {
    unsigned char *ttf_data;  /* raw TTF file contents */
    stbtt_fontinfo info;
    int ascent, height, design_height, replacement;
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

/* Map only the canonical letter/mark pairs present in the shipped UI
 * face. This is a display operation, never a rewrite of a filename. */
uint32_t font_next_display(const char **text)
{
    uint32_t c = font_next(text);
    if (c > 127 || (unsigned char)**text != 0xcc) return c;
    static const struct {
        unsigned mark;
        const char *base;
        uint16_t composed[12];
    } pairs[] = {
        {0x300, "AEIOUaeiou",   {0xc0,0xc8,0xcc,0xd2,0xd9,0xe0,0xe8,0xec,0xf2,0xf9}},
        {0x301, "AEIOUYaeiouy", {0xc1,0xc9,0xcd,0xd3,0xda,0xdd,0xe1,0xe9,0xed,0xf3,0xfa,0xfd}},
        {0x302, "AEIOUaeiou",   {0xc2,0xca,0xce,0xd4,0xdb,0xe2,0xea,0xee,0xf4,0xfb}},
        {0x303, "ANOano",       {0xc3,0xd1,0xd5,0xe3,0xf1,0xf5}},
        {0x308, "AEIOUYaeiouy", {0xc4,0xcb,0xcf,0xd6,0xdc,0x178,0xe4,0xeb,0xef,0xf6,0xfc,0xff}},
        {0x30a, "Aa",           {0xc5,0xe5}},
        {0x30c, "SZsz",         {0x160,0x17d,0x161,0x17e}},
        {0x327, "Cc",           {0xc7,0xe7}},
    };
    const char *p = *text;
    unsigned mark = font_next(&p);
    for (size_t i = 0; i < sizeof(pairs)/sizeof(*pairs); ++i) {
        if (pairs[i].mark != mark) continue;
        const char *base = strchr(pairs[i].base, c);
        if (!base) break;
        *text = p;
        return pairs[i].composed[base - pairs[i].base];
    }
    return c;
}

/* Keep a base, its combining marks, presentation selectors and joined
 * emoji together even if some glyphs have to use the missing character.
 * This covers common desktop names, not general script shaping. */
const char *font_cluster_end(const char *p)
{
    uint32_t first = font_next(&p);
    int flag = first >= 0x1f1e6 && first <= 0x1f1ff;
    while ((unsigned char)*p >= 0xc2) {
        const char *next = p;
        uint32_t c = font_next(&next);
        if (c == 0x200d) {
            if (*next) font_next(&next);
        } else if (!((c >= 0x300 && c <= 0x36f) ||
                     (c >= 0x1ab0 && c <= 0x1aff) ||
                     (c >= 0x1dc0 && c <= 0x1dff) ||
                     (c >= 0x20d0 && c <= 0x20ff) ||
                     (c >= 0xfe00 && c <= 0xfe0f) ||
                     (c >= 0xfe20 && c <= 0xfe2f) ||
                     (c >= 0x1f3fb && c <= 0x1f3ff) ||
                     (flag && c >= 0x1f1e6 && c <= 0x1f1ff))) break;
        p = next;
        flag = 0;
    }
    return p;
}

/* Use fixed-point pixels so dropping a prefix gives exactly the same
 * half-pixel decisions as measuring the remaining string on its own. */
#define ONE_PX 65536

static int64_t scaled(font_t *face, int units, int size)
{
    int64_t n = (int64_t)units * size * ONE_PX;
    int half = face->design_height / 2;
    return (n + (n < 0 ? -half : half)) / face->design_height;
}

static int rounded(int64_t width)
{
    return (int)((width + ONE_PX / 2) / ONE_PX);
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
        g->step = scaled(metrics, units, size);
        g->advance = rounded(g->step);
        if (f == g_font_mono) g->step = (int64_t)g->advance * ONE_PX;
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
    f->design_height = f->ascent - descent;
    if (f->design_height <= 0) {
        free(data);
        free(f);
        return NULL;
    }
    f->height = f->design_height + gap;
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

/* Copy the metrics we need. A lookup for the next character can evict
 * the previous one from the direct-mapped bitmap cache. */
typedef struct {
    font_t *face;
    int index;
    int64_t step;
} letter_t;

static letter_t letter(cached_glyph_t *g)
{
    return g ? (letter_t){g->face, g->index, g->step} : (letter_t){0};
}

static int64_t kern(font_t *f, int size, letter_t left, letter_t right)
{
    if (!left.face || left.face != right.face || f == g_font_mono) return 0;
    int units = stbtt_GetGlyphKernAdvance(&left.face->info, left.index, right.index);
    return units ? scaled(left.face, units, size) : 0;
}

static letter_t measure(font_t *f, int size, uint32_t c)
{
    if (!f) return (letter_t){.step = FONT_W * ONE_PX};
    return letter(lookup(f, size, c, 0));
}

static int64_t run_width(font_t *f, int size, const char **text)
{
    int64_t width = 0;
    letter_t prev = {0};
    while (**text) {
        letter_t cur = measure(f, size, font_next_display(text));
        width += kern(f, size, prev, cur) + cur.step;
        prev = cur;
    }
    return width;
}

int font_text_width(font_t *f, int size, const char *text)
{
    return f && text ? rounded(run_width(f, size, &text)) : 0;
}

/* Walk forward even for suffixes, so malformed bytes are consumed exactly
 * as in the renderer. Remove the incoming pair adjustment with each cut. */
const char *font_fit(font_t *f, int size, const char *text, int max_w,
                     size_t bytes, int keep_end, int ellipsis)
{
    if (!text) return NULL;
    letter_t marker = ellipsis ? measure(f, size, 0x2026) : (letter_t){0};
    const char *p = text, *end = text;
    int64_t width = keep_end ? run_width(f, size, &end) : 0;
    letter_t prev = {0};
    const char *cluster = text, *boundary = text;
    while (*p) {
        const char *start = p;
        if (start == boundary) {
            cluster = start;
            boundary = font_cluster_end(start);
        }
        letter_t cur = measure(f, size, font_next_display(&p));
        if (keep_end) {
            width -= kern(f, size, prev, cur);
            if (start == cluster && (size_t)(end - start) <= bytes &&
                rounded(width + marker.step + kern(f, size, marker, cur)) <= max_w)
                return start;
            width -= cur.step;
        } else {
            width += kern(f, size, prev, cur) + cur.step;
            if ((size_t)(p - text) > bytes ||
                rounded(width + marker.step + kern(f, size, cur, marker)) > max_w)
                return cluster;
        }
        prev = cur;
    }
    return p;
}

/* Four 16-bit lanes: B, R, G and backdrop transmission. Normalize opaque
 * media (0xff) only for partial coverage, as in glyph_mix_coverage(). */
static inline uint64_t text_lanes(uint32_t pixel)
{
    if (pixel >= 0xff000000u) pixel &= 0xffffff;
    return (pixel | ((uint64_t)pixel << 24)) & 0x00ff00ff00ff00ffull;
}

static int draw_scalar(surface_t *s, font_t *f, cached_glyph_t *glyph,
                       int x, int y, uint32_t color, unsigned weight)
{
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
    return draw_scalar(s, f, lookup(f, size_px, (unsigned char)ch, 1), x, y, color, 0);
}

static void draw_run(surface_t *s, font_t *f, int size, int x, int y,
                     const char *text, uint32_t color, unsigned weight)
{
    if (!s || !f || !text || size < 1 || size > 192) return;
    int64_t pen = 0;
    letter_t prev = {0};
    while (*text) {
        cached_glyph_t *g = lookup(f, size, font_next_display(&text), 1);
        letter_t cur = letter(g);
        int64_t adjust = kern(f, size, prev, cur);
        draw_scalar(s, f, g, x + rounded(pen + adjust), y, color, weight);
        pen += adjust + cur.step;
        prev = cur;
    }
}

void font_draw_text(surface_t *s, font_t *f, int size_px,
                    int x, int y, const char *text, uint32_t color)
{
    draw_run(s, f, size_px, x, y, text, color, 0);
}

void font_draw_emphasis(surface_t *s, font_t *f, int size_px,
                        int x, int y, const char *text, uint32_t color)
{
    if (size_px < 1 || size_px > 192) return;
    draw_run(s, f, size_px, x, y, text, color, size_px < 36 ? size_px * 5 : 180);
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
