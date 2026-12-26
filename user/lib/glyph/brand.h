/* System artwork supplied by Lumen. */
#ifndef GLYPH_BRAND_H
#define GLYPH_BRAND_H

#include "draw.h"

/* Packed XRGB/ARGB with a little-endian width and height. Caller frees. */
uint32_t *glyph_read_raw(const char *path, int *w, int *h);

/* Paint the horizontal lockup once into a cached backdrop. Returns zero
 * when the asset is missing or invalid, so the caller can use plain text. */
int glyph_draw_wordmark(surface_t *s, const char *path, int x, int y, int width);

#endif
