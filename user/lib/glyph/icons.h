/* icons.h — shared procedural app icons.
 *
 * One icon source for citadel-dock and the Applications launcher so an
 * app looks the same everywhere. Look up /usr/share/icons/lorica/<id>.png
 * first, then the app's portable /apps/<id>/icon.png.
 * Otherwise the built-in procedural artwork is drawn with draw.c primitives
 * (no image assets); `size` is the icon box edge in pixels — all
 * geometry must scale from it (the dock draws at 48, the launcher
 * larger).
 *
 * Known procedural ids (bundle dir names + shell builtins): "applications"
 * (grid), "settings", "filemanager" (alias "files" — folder), "terminal",
 * "calculator", "editor", "gui-installer" (drive + arrow).
 * Unknown ids with no icon.png get a generic application glyph.
 */
#ifndef GLYPH_ICONS_H
#define GLYPH_ICONS_H

#include "draw.h"

/* Cosmetic hint for window-only surfaces, never an activation/identity key.
 * Returns a constant bundle id or NULL for an unrecognized title. */
const char *glyph_window_icon_id(const char *title);

/* Draw the icon for `id` filling the size x size box at (x,y) on s.
 * label is retained for callers of earlier versions and may be NULL. */
void glyph_icon_draw(surface_t *s, const char *id, const char *label,
                     int x, int y, int size);

#endif /* GLYPH_ICONS_H */
