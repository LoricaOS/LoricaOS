#ifndef SETUP_SCENE_H
#define SETUP_SCENE_H

#include <controls.h>

void scene_init(surface_t *screen);
void scene_free(void);
void scene_paint(surface_t *screen, int percent, int music);
int scene_music_hit(int x, int y);
void scene_welcome(glyph_ui_t *u, const char *version);
void scene_install(glyph_ui_t *u, const char *step, int percent);
void scene_complete(glyph_ui_t *u, const char *disk, const char *size, int encrypted,
                    const char *login, int bios);
void scene_buttons(glyph_ui_t *u, int back, int next, int done);

#endif
