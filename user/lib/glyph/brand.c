#include "brand.h"
#include <stdio.h>
#include <stdlib.h>

uint32_t *glyph_read_raw(const char *path, int *w, int *h)
{
    FILE *f = path ? fopen(path, "rb") : NULL;
    if (!f) return NULL;
    uint32_t dims[2], *pixels = NULL;
    if (fread(dims, sizeof(dims), 1, f) == 1 && dims[0] && dims[1] &&
        dims[0] <= 4096 && dims[1] <= 4096) {
        size_t count = (size_t)dims[0] * dims[1];
        pixels = malloc(count * 4);
        if (pixels && fread(pixels, 4, count, f) != count) {
            free(pixels);
            pixels = NULL;
        }
        *w = dims[0];
        *h = dims[1];
    }
    fclose(f);
    return pixels;
}

int glyph_draw_wordmark(surface_t *s, const char *path, int x, int y, int width)
{
    int w, h;
    uint32_t *pixels = glyph_read_raw(path, &w, &h);
    if (!pixels) return 0;
    int height = width > 0 && width <= 4096 && h <= w ? width*h/w : 0;
    if (height && width < w) {
        draw_resample_argb(pixels, width, height, pixels, w, h);
        w = width;
        h = height;
    }
    if (height) draw_blit_alpha_scaled(s, x, y, width, height, pixels, w, h);
    free(pixels);
    return height != 0;
}
