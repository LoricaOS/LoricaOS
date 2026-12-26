/* Lantern desktop shell. Preserve the one-shot viewer for reference tests. */
#define _POSIX_C_SOURCE 200809L
#include "read_frame.h"
#include "launch.h"
#include "browser.h"
#include <string.h>
#include <controls.h>
#include <font.h>
#include <lumen_client.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

enum { WIDTH = 640, HEIGHT = 400, BAR = 52, TIMEOUT = 120 };

static void paint(lumen_window_t *win, const char *url, int fixture, enum frame_state state,
                  const frame_t *frame, const char *error)
{
    surface_t s = { win->backbuf, win->w, win->h, win->stride };
    glyph_ui_t ui = {0};
    glyph_ui_begin_glass(&ui, &s, WIDTH);
    glyph_colors_t p = ui.colors;
    draw_fill_rect(&s, 0, 0, s.w, s.h, p.canvas);
    glyph_ui_box(&ui, (glyph_rect_t){ 0, 0, WIDTH, BAR }, 0, p.rail);
    glyph_ui_box(&ui, (glyph_rect_t){ 12, 9, WIDTH - 125, 34 }, 11, p.raised);
    glyph_ui_outline(&ui, (glyph_rect_t){ 12, 9, WIDTH - 125, 34 }, 11, 1, p.line);
    glyph_ui_symbol(&ui, (glyph_rect_t){ 22, 16, 20, 20 }, GLYPH_NETWORK, p.accent);
    glyph_ui_text(&ui, (glyph_rect_t){ 51, 9, WIDTH - 177, 34 }, GLYPH_BODY, GLYPH_LEFT,
                  url, p.ink);
    const char *renderer = "WPE preview";
    if (fixture) renderer = "Test frame";
    else if (getenv("LANTERN_RELAY")) renderer = "Linux WPE";
    else if (getenv("LANTERN_AEGIS_QA"))
        renderer = getenv("LANTERN_PINNED") ? "WPE offline" : "Native WPE";
    glyph_ui_heading(&ui, (glyph_rect_t){ WIDTH - 113, 9, 113, 34 }, GLYPH_SMALL,
                     GLYPH_CENTER, renderer, p.muted);

    if (state == RECEIVED) {
        int top = glyph_px(&ui, BAR), available = s.h - top;
        if (available <= 0) return;
        int w = frame->width, h = frame->height;
        /* Retain original pixels when possible. Never stretch or crop. */
        if (w > s.w || h > available) {
            if (s.w * h < available * w) {
                h = h * s.w / w;
                w = s.w;
            } else {
                w = w * available / h;
                h = available;
            }
            if (!w) w = 1;
            if (!h) h = 1;
            draw_blit_scaled(&s, (s.w-w)/2, top+(available-h)/2, w, h,
                             frame->pixels, frame->width, frame->height);
        } else {
            draw_blit(&s, (s.w-w)/2, top+(available-h)/2, frame->pixels, w, h);
        }
    } else {
        int y = (ui.height + BAR) / 2;
        int failed = state == FAILED;
        glyph_ui_symbol(&ui, (glyph_rect_t){ WIDTH/2-18, y-58, 36, 36 },
                        failed ? GLYPH_WARNING : GLYPH_SUN, failed ? p.error : p.accent);
        glyph_ui_heading(&ui, (glyph_rect_t){ 20, y-11, WIDTH-40, 30 }, 23, GLYPH_CENTER,
                         failed ? "No preview available" : "Waiting for the renderer", p.ink);
        glyph_ui_text(&ui, (glyph_rect_t){ 20, y+23, WIDTH-40, 25 }, GLYPH_BODY, GLYPH_CENTER,
                      failed ? error : "Lantern will display the page when the first frame arrives.", p.muted);
    }
    lumen_window_present(win);
}

int main(int argc, char **argv)
{
    if ((argc != 2 && argc != 3) || !argv[1][0] || (argc == 3 && argv[2][0] != '/')) {
        fprintf(stderr, "Usage: lantern URL [/absolute/test-frame]\n");
        return 2;
    }
    int fixture = argc == 3;
    int supervised = !fixture && getenv("LANTERN_LAUNCHED") != NULL;
    const char *path = fixture ? argv[2] : FRAME_PATH;
    const char *status = fixture ? NULL : ERROR_PATH;
    int fd = lumen_connect_retry();
    if (fd < 0) {
        perror("Lantern could not connect to Lumen");
        return 1;
    }
    const char *interactive = getenv("LANTERN_INTERACTIVE");
    int live = !fixture && interactive && !strcmp(interactive, "1");
    unsigned flags = LUMEN_WIN_FLAG_ADAPTIVE | LUMEN_WIN_FLAG_GLASS;
    if (live) flags |= LUMEN_WIN_FLAG_RESIZABLE;
    lumen_window_t *win = lumen_window_create_ex(fd, "Lantern", WIDTH, HEIGHT + BAR, flags);
    if (!win) {
        fprintf(stderr, "Lantern could not create a window\n");
        close(fd);
        return 1;
    }
    font_init();
    if (live) {
        int result = browser_run(win, argv[1]);
        lumen_window_destroy(win);
        close(fd);
        return result;
    }
    frame_t frame = {0};
    char error[ERROR_CAP] = {0};
    enum frame_state state = WAITING;
    int repaint = 1, rc = 1;
    struct timespec start, now;
    if (clock_gettime(CLOCK_MONOTONIC, &start)) {
        perror("Lantern clock");
        goto out;
    }
    for (;;) {
        if (state == WAITING) {
            if (!supervised || !access(READY_PATH, F_OK) || !access(ERROR_PATH, F_OK))
                state = frame_read(path, status, &frame, error);
            if (state == WAITING && (clock_gettime(CLOCK_MONOTONIC, &now) ||
                                     now.tv_sec - start.tv_sec >= TIMEOUT)) {
                state = FAILED;
                snprintf(error, sizeof(error), "No frame received within %d seconds", TIMEOUT);
            }
            if (state == FAILED) fprintf(stderr, "[LANTERN] %s\n", error);
            if (state == RECEIVED)
                fprintf(stderr, "[LANTERN] %s frame %dx%d\n", fixture ? "test" : "received",
                        frame.width, frame.height);
            if (state != WAITING) repaint = 1;
        }
        if (repaint) {
            paint(win, argv[1], fixture, state, &frame, error);
            repaint = 0;
        }
        lumen_event_t ev;
        int received = lumen_wait_event(fd, &ev, state == WAITING ? 200 : -1);
        if (received < 0) break;
        if (!received) continue;
        if (ev.type == LUMEN_EV_CLOSE_REQUEST ||
            (ev.type == LUMEN_EV_KEY && ev.key.pressed && ev.key.keycode == 27)) {
            rc = state == RECEIVED ? 0 : 1;
            break;
        }
        if (ev.type == LUMEN_EV_THEME) {
            glyph_theme_load();
            repaint = 1;
        }
    }
out:
    free(frame.pixels);
    lumen_window_destroy(win);
    close(fd);
    return rc;
}
