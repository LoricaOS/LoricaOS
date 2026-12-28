#include "glyph_term.h"
#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>

/* Read what the user sees, independent of the ring's physical layout. */
static void check_row(glyph_term_t *t, int row, const char *expected)
{
    char text[32];
    int y = t->pad_y + row * t->cell_h;
    glyph_term_mouse_down(t, t->pad_x, y);
    glyph_term_mouse_up(t, t->pad_x + (t->cols - 1) * t->cell_w, y);
    assert(glyph_term_copy_selection(t, text, sizeof(text)) == (int)strlen(expected));
    assert(strcmp(text, expected) == 0);
    glyph_term_clear_selection(t);
}

static void short_history(void)
{
    glyph_term_t *t = glyph_term_create(8, 3, 8, 16, 2, 2);
    assert(t);
    int bar = t->pad_x + t->cols * t->cell_w;
    assert(!glyph_term_scroll(t, 1));
    assert(!glyph_term_mouse_down(t, bar, t->pad_y));
    assert(t->scroll_offset == 0);

    glyph_term_puts(t, "first\nsecond\nthird\nfourth");
    assert(glyph_term_scroll(t, 1));
    assert(!glyph_term_scroll(t, 1));
    assert(t->scroll_offset == 1);
    check_row(t, 0, "first");
    glyph_term_scroll_back(t, INT_MAX);
    assert(t->scroll_offset == 1);
    assert(glyph_term_scroll(t, -1));
    assert(!glyph_term_scroll(t, -1));
    check_row(t, 2, "fourth");

    assert(glyph_term_mouse_down(t, bar, t->pad_y));
    assert(t->scroll_offset == 1);
    glyph_term_mouse_move(t, bar, t->pad_y + t->rows * t->cell_h);
    assert(t->scroll_offset == 0);
    glyph_term_mouse_up(t, bar, t->pad_y);
    glyph_term_destroy(t);
}

static void wrapped_history(void)
{
    glyph_term_t *t = glyph_term_create(8, 3, 8, 16, 0, 0);
    assert(t);
    const int lines = 4 * GLYPH_TERM_SCROLLBACK;
    const int live = lines - 2;  /* final newline leaves the last row empty */
    char line[32];
    for (int i = 0; i < lines; i++) {
        int len = snprintf(line, sizeof(line), "%d\r\n", i);
        glyph_term_feed(t, line, len);
    }
    glyph_term_scroll_back(t, 37);
    snprintf(line, sizeof(line), "%d", live - 37);
    check_row(t, 0, line);
    assert(glyph_term_resize(t, 10, 4, 9, 18, 18) == 0);
    assert(t->scroll_offset == 37);
    check_row(t, 0, line);
    glyph_term_feed(t, "prompt", 6);
    assert(t->scroll_offset == 0);
    check_row(t, 2, "prompt");
    assert(glyph_term_resize(t, 7, 3, 8, 16, 16) == 0);

    /* Visit every retained line, including both sides of the old ring wrap. */
    for (int i = 0; i <= GLYPH_TERM_SCROLLBACK; i++) {
        snprintf(line, sizeof(line), "%d", live - i);
        check_row(t, 0, line);
        glyph_term_scroll_back(t, 1);
    }
    assert(!glyph_term_scroll(t, 1));
    /* A smaller history keeps the newest rows and clamps the old view. */
    t->scrollback = 2;
    assert(glyph_term_resize(t, 7, 3, 8, 16, 16) == 0);
    assert(t->scroll_offset == 2);
    snprintf(line, sizeof(line), "%d", live - 2);
    check_row(t, 0, line);
    glyph_term_scroll_back(t, INT_MIN);
    check_row(t, 2, "prompt");
    glyph_term_feed(t, "\r\nA\r\nB\r\nC", 9);
    assert(glyph_term_scroll(t, 1));
    assert(t->scroll_offset == 2);
    snprintf(line, sizeof(line), "%d", live + 1);
    check_row(t, 0, line);
    check_row(t, 1, "prompt");
    assert(glyph_term_scroll(t, -1));
    check_row(t, 2, "C");
    glyph_term_destroy(t);
}

int main(void)
{
    wrapped_history();
    short_history();
    puts("Glyph terminal scrollback: PASS");
    return 0;
}
