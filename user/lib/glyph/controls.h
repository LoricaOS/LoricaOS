/* Immediate-mode client controls. All rectangles are logical; Lumen events
 * and the backing surface remain in physical pixels. Zero-init once per
 * window. Rebuild in tab order after every layout change. ID zero = none. */
#ifndef GLYPH_CONTROLS_H
#define GLYPH_CONTROLS_H
#include "glyph.h"

enum { GLYPH_MAX_CONTROLS = 64 };
enum glyph_align { GLYPH_LEFT, GLYPH_CENTER, GLYPH_RIGHT };
enum glyph_role {
    GLYPH_NEUTRAL, GLYPH_SUBTLE, GLYPH_TINTED, GLYPH_PRIMARY, GLYPH_DANGER,
    GLYPH_SEGMENT
};
enum glyph_symbol {
    GLYPH_NONE, GLYPH_BACKSPACE, GLYPH_CLOCK, GLYPH_CHECK, GLYPH_BACK,
    GLYPH_NEXT, GLYPH_LOCK, GLYPH_USER, GLYPH_DISK, GLYPH_WARNING,
    GLYPH_SEARCH, GLYPH_BELL, GLYPH_POWER, GLYPH_LOGOUT, GLYPH_WINDOW,
    GLYPH_HOME, GLYPH_REFRESH, GLYPH_TERMINAL, GLYPH_EYE,
    GLYPH_SUN, GLYPH_DISPLAY, GLYPH_POINTER, GLYPH_NETWORK, GLYPH_GRID, GLYPH_INFO,
    GLYPH_SPEAKER, GLYPH_CLOSE, GLYPH_WIFI
};
enum { GLYPH_DISABLED = 1, GLYPH_SELECTED = 2, GLYPH_INVALID = 4, GLYPH_SECRET = 8 };
enum { GLYPH_SMALL = 15, GLYPH_BODY = 17, GLYPH_LABEL = 19, GLYPH_HEADING = 32 };

typedef struct {
    uint32_t canvas, raised, recessed, line, ink, muted, faint, rail;
    uint32_t accent, on_accent, tint, error;
} glyph_colors_t;

typedef struct {
    surface_t *surface;
    int width, height;
    glyph_colors_t colors;
    int focus, hover, pressed;
    int count;
    struct { int id; glyph_rect_t pixels; } order[GLYPH_MAX_CONTROLS];
} glyph_ui_t;

void glyph_ui_begin(glyph_ui_t *ui, surface_t *surface, int logical_width);
/* Use only on a glass window. Keep glyph_ui_begin for paper, modal
 * dialogs, the greeter and other opaque/offscreen surfaces. */
void glyph_ui_begin_glass(glyph_ui_t *ui, surface_t *surface, int logical_width);
int glyph_px(const glyph_ui_t *ui, int n);
glyph_rect_t glyph_pixels(const glyph_ui_t *ui, glyph_rect_t r);
int glyph_ui_width(const glyph_ui_t *ui, int size, const char *text);
void glyph_ui_text(glyph_ui_t *ui, glyph_rect_t r, int size, enum glyph_align align,
                   const char *text, uint32_t ink);
void glyph_ui_heading(glyph_ui_t *ui, glyph_rect_t r, int size, enum glyph_align align,
                      const char *text, uint32_t ink);
void glyph_ui_box(glyph_ui_t *ui, glyph_rect_t r, int radius, uint32_t fill);
void glyph_ui_outline(glyph_ui_t *ui, glyph_rect_t r, int radius, int weight, uint32_t ink);
void glyph_ui_symbol(glyph_ui_t *ui, glyph_rect_t r, enum glyph_symbol symbol, uint32_t ink);

/* Register custom controls too. Disabled items never receive pointer or
 * keyboard activation. A release outside the pressed control cancels it. */
glyph_widget_state_t glyph_ui_add(glyph_ui_t *ui, int id, glyph_rect_t r, int flags);
int glyph_ui_cycle(glyph_ui_t *ui, int direction);
int glyph_ui_hit(const glyph_ui_t *ui, int x, int y);
int glyph_ui_pointer(glyph_ui_t *ui, int x, int y, int event, int buttons);
void glyph_ui_button(glyph_ui_t *ui, int id, glyph_rect_t r, enum glyph_role role,
                     int flags, const char *label, int size, enum glyph_symbol symbol);
void glyph_ui_field(glyph_ui_t *ui, int id, glyph_rect_t r, int flags,
                    const char *value, const char *hint, enum glyph_symbol symbol);
void glyph_ui_switch(glyph_ui_t *ui, int id, glyph_rect_t r, const char *label, int on);
void glyph_ui_progress(glyph_ui_t *ui, glyph_rect_t r, int percent);
#endif
