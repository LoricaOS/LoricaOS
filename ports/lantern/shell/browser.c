/* Interactive Lantern client. Lumen delivers coordinates in physical pixels
 * and keyboard input as individual bytes. WPE uses viewport coordinates and
 * pairs of key events. */
#define _GNU_SOURCE
#include "browser.h"
#include "launch.h"
#include "../interactive.h"
#include <controls.h>
#include <font.h>
#include <poll.h>
#include <stdio.h>
#include <strings.h>
#include <time.h>

enum { BAR = 52, ADDRESS = 100, GO, KEY_UP = 0xf1, KEY_DOWN, KEY_RIGHT, KEY_LEFT };
enum { BAD_ADDRESS = 1, TOO_LONG };
enum { URL_CAP = sizeof(((lantern_msg *)0)->text) };

typedef struct {
    glyph_ui_t ui;
    surface_t surface;
    glyph_rect_t viewport;
    char location[URL_CAP], edit[URL_CAP], error[URL_CAP];
#ifdef LUMEN_OP_WORK
    char published[sizeof(((lumen_work_t *)0)->paths[0])];
    int reported;
#endif
    int saving;
    const char *notice;
    int cursor, selected, invalid, flags, page_down, inside, repaint;
    int last_x, last_y;
    int initial_width, generation, resizing;
    /* Poll Lumen again only after the previous event's messages have
     * drained. A resize can release a button, leave the page and resize,
     * plus a reserved frame ACK. */
    lantern_msg pending[3];
    int count, ack;
    int navigation, waiting, have_frame;
    int disconnected;
    time_t deadline, alive, blocked;
    unsigned presented;
    uint32_t *pixels;
} browser;

static int page_visible(const browser *b)
{
    return b->have_frame && !b->waiting && !b->error[0];
}

static time_t seconds(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return now.tv_sec;
}

static void queue(browser *b, lantern_msg m)
{
    if (m.type == L_GO || m.type == L_BACK || m.type == L_FORWARD ||
        m.type == L_RELOAD || m.type == L_RESIZE)
        b->deadline = seconds() + 120;
    b->pending[b->count++] = m;
}

static int flush(browser *b, int channel)
{
    if (b->ack) {
        int rc = lantern_send(channel, &(lantern_msg){ .type = L_ACK });
        if (rc <= 0) return rc;
        b->ack = 0;
    }
    while (b->count) {
        int rc = lantern_send(channel, &b->pending[0]);
        if (rc <= 0) return rc;
        if (--b->count) memmove(b->pending, b->pending+1, b->count * sizeof(*b->pending));
    }
    return 1;
}

/* A full input queue must not turn a user close into an unexplained EOF.
 * Give the view up to one second to consume earlier events. */
static int close_view(browser *b, int channel)
{
    struct timespec start, now;
    struct pollfd p = { .fd=channel, .events=POLLOUT };
    queue(b, (lantern_msg){ .type=L_CLOSE });
    int rc = flush(b, channel);
    if (rc) return rc;
    if (clock_gettime(CLOCK_MONOTONIC, &start)) return -1;
    while (!rc) {
        if (clock_gettime(CLOCK_MONOTONIC, &now)) return -1;
        long left = 1000 - (now.tv_sec - start.tv_sec) * 1000
                    - (now.tv_nsec - start.tv_nsec) / 1000000;
        if (left <= 0) return 0;
        int ready = poll(&p, 1, (int)left);
        if (ready < 0 && errno == EINTR) continue;
        if (ready <= 0) return ready;
        if (p.revents & (POLLERR|POLLHUP|POLLNVAL)) return -1;
        rc = flush(b, channel);
    }
    return rc;
}

static void address(browser *b)
{
    glyph_ui_t *ui = &b->ui;
    int editing = ui->focus == ADDRESS;
    glyph_colors_t p = ui->colors;
    int save = !editing && ui->width >= 405 ? 88 : 0;
    if (save)
        glyph_ui_button(ui,L_SAVE_PAGE,(glyph_rect_t){ui->width-91,9,80,34},
                        GLYPH_SUBTLE,b->saving ? GLYPH_DISABLED : 0,
                        b->saving ? "Saving" : "Save",GLYPH_SMALL,GLYPH_DISK);
    glyph_rect_t box = {121, 9, ui->width - 132 - save, 34};
    glyph_ui_add(ui, ADDRESS, box, 0);
    glyph_ui_box(ui, box, 11, p.raised);
    glyph_ui_outline(ui, box, 11, editing ? 2 : 1,
                     b->invalid ? p.error : editing ? p.accent : p.line);
    glyph_ui_symbol(ui, (glyph_rect_t){131, 16, 20, 20}, GLYPH_NETWORK, p.accent);
    glyph_rect_t area = {160, 13, ui->width - (editing ? 215 : 182), 26};
    if (!editing) {
        area.w -= save;
        glyph_ui_text(ui, area, GLYPH_BODY, GLYPH_LEFT, b->location, p.ink);
        return;
    }
    /* Keep the insertion point visible when traversing a long URL. */
    char saved = b->edit[b->cursor];
    b->edit[b->cursor] = 0;
    const char *visible = b->edit;
    int px = glyph_px(ui, GLYPH_BODY);
    int width = glyph_label_width(visible, px);
    while (*visible && width > glyph_px(ui, area.w - 16)) {
        unsigned c = font_next(&visible);
        width -= g_font_ui ? font_advance(g_font_ui, px, c) : FONT_W;
    }
    b->edit[b->cursor] = saved;
    int caret = width * ui->width / b->surface.w;
    if (b->selected) glyph_ui_box(ui, area, 5, p.tint);
    glyph_ui_text(ui, area, GLYPH_BODY, GLYPH_LEFT,
                  *b->edit ? visible : "Enter an HTTPS address", *b->edit ? p.ink : p.muted);
    if (!b->selected)
        glyph_ui_box(ui, (glyph_rect_t){area.x+caret,16,2,20}, 1, p.accent);
    glyph_ui_symbol(ui, (glyph_rect_t){ui->width-43, 15, 22, 22}, GLYPH_NEXT, p.accent);
}

#if defined(LUMEN_OP_WORK) || defined(LUMEN_OP_ACTIVITY)
/* The small installer SDK also builds Lantern. It exposes the wire types
 * but not the full desktop library's work and activity helpers. */
static int publish(int fd, const void *frame, size_t size)
{
    size_t sent = 0;
    while (sent < size) {
        ssize_t n = send(fd,(const char *)frame+sent,size-sent,MSG_NOSIGNAL);
        if (n > 0) { sent += (size_t)n; continue; }
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            struct pollfd p = {.fd=fd,.events=POLLOUT};
            int rc = poll(&p,1,1000);
            if ((rc > 0 && (p.revents & POLLOUT)) || (rc < 0 && errno == EINTR)) continue;
        }
        return -1; /* Never append damage after a partial frame. */
    }
    return 0;
}
#endif

#ifdef LUMEN_OP_WORK
/* Publish before first damage so Projects can place the restored window. */
static int publish_location(browser *b, lumen_window_t *win)
{
    const char *url = b->location;
    int valid = !strncasecmp(url,"https://",8) && url[8] && !strchr("/?#:",url[8]) &&
                !strpbrk(url," \t\r\n") && strlen(url) < sizeof(b->published);
    char page[sizeof(b->published)] = "";
    if (valid) {
        strcpy(page,"https://");
        strcpy(page+8,url+8);
    }
    if (b->reported && !strcmp(page,b->published)) return 0;
    /* An unsupported or too-long location clears a previously valid URL. */
    struct {
        lumen_msg_hdr_t header;
        lumen_work_t work;
    } msg = {{LUMEN_OP_WORK,sizeof(lumen_work_t)},
             {.window_id=win->id,.kind=LUMEN_WORK_WEB,.count=valid}};
    strcpy(msg.work.paths[0],page);
    if (publish(win->fd,&msg,sizeof(msg))) return -1;
    strcpy(b->published,page);
    b->reported = 1;
    return 0;
}
#endif

/* The shell alone knows the account's home. Use local names, exclusive
 * creation and a bounded buffer. A failed write never produces a notice. */
static int save_document(char path[256], int kind, const void *data, int size)
{
    static const char *const ext[] = {
        [DOC_BINARY]="bin", [DOC_HTML]="html", [DOC_TEXT]="txt", [DOC_PNG]="png",
        [DOC_JPEG]="jpg", [DOC_PDF]="pdf", [DOC_JSON]="json"
    };
    const char *home = getenv("HOME");
    if (!home || *home != '/' || size <= 0 || size > L_CAPACITY ||
        (unsigned)kind >= sizeof(ext)/sizeof(*ext)) return -1;
    char dir[256], stamp[32];
    time_t now = time(NULL);
    struct tm t;
    if (!localtime_r(&now,&t) || !strftime(stamp,sizeof(stamp),"%Y%m%d-%H%M%S",&t) ||
        snprintf(dir,sizeof(dir),"%s/Downloads",home) >= (int)sizeof(dir) ||
        (mkdir(dir,0755) && errno != EEXIST)) return -1;
    for (int i = 0; i < 100; ++i) {
        if (snprintf(path,256,"%s/page-%s-%02d.%s",dir,stamp,i,ext[kind]) >= 256) return -1;
        int fd = open(path,O_CREAT|O_EXCL|O_WRONLY,0644);
        if (fd < 0 && errno == EEXIST) continue;
        if (fd < 0) return -1;
        int sent = 0;
        while (sent < size) {
            ssize_t n = write(fd,(const char *)data+sent,size-sent);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) break;
            sent += n;
        }
        int ok = sent == size && !fsync(fd);
        if (close(fd) || !ok) { unlink(path); return -1; }
        return 0;
    }
    return -1;
}

static void request_document(browser *b)
{
    if (b->saving) return;
    b->repaint = 1;
    if (!page_visible(b) || (b->flags & L_LOADING)) {
        b->notice = "Wait for a page to load before saving";
        return;
    }
    b->saving = 1;
    b->notice = "Saving the main document…";
    queue(b,(lantern_msg){.type=L_SAVE_PAGE,.x=b->navigation});
}

static int paint(browser *b, lumen_window_t *win)
{
#ifdef LUMEN_OP_WORK
    if (publish_location(b,win)) return -1;
#endif
    glyph_ui_t *u = &b->ui;
    surface_t *s = &b->surface;
    glyph_ui_begin_glass(u, s, u->width);
    glyph_colors_t p = u->colors;
    /* The page blit covers the entire remaining surface at native size. */
    draw_fill_rect(s, 0, 0, s->w, page_visible(b) ? b->viewport.y : s->h, p.canvas);
    glyph_ui_box(u, (glyph_rect_t){0,0,u->width,BAR}, 0, p.rail);
    glyph_ui_button(u, L_BACK, (glyph_rect_t){8,9,34,34}, GLYPH_SUBTLE,
                    b->flags & L_CAN_BACK ? 0 : GLYPH_DISABLED, "", GLYPH_BODY, GLYPH_BACK);
    glyph_ui_button(u, L_FORWARD, (glyph_rect_t){44,9,34,34}, GLYPH_SUBTLE,
                    b->flags & L_CAN_FORWARD ? 0 : GLYPH_DISABLED, "", GLYPH_BODY, GLYPH_NEXT);
    glyph_ui_button(u, L_RELOAD, (glyph_rect_t){80,9,34,34}, GLYPH_SUBTLE,
                    0, "", GLYPH_BODY, GLYPH_REFRESH);
    /* The Go button takes hit-test priority over the surrounding field. */
    if (u->focus == ADDRESS) glyph_ui_add(u, GO, (glyph_rect_t){u->width-50,9,38,34}, 0);
    address(b);
    if (b->flags & L_LOADING)
        glyph_ui_box(u, (glyph_rect_t){121, BAR-4, u->width-132, 2}, 1, p.accent);
    if (page_visible(b)) {
        glyph_rect_t r = b->viewport;
        draw_blit(s, r.x, r.y, b->pixels, r.w, r.h);
    } else {
        int failed = b->error[0] != 0;
        int y = (u->height + BAR) / 2;
        glyph_ui_symbol(u, (glyph_rect_t){u->width/2-18,y-55,36,36},
                        failed ? GLYPH_WARNING : GLYPH_SUN, failed ? p.error : p.accent);
        glyph_ui_heading(u, (glyph_rect_t){20,y-9,u->width-40,30}, 23, GLYPH_CENTER,
                         failed ? "Could not open this page" :
                         b->resizing && b->presented ? "Resizing page…" : "Opening page…", p.ink);
        glyph_ui_text(u, (glyph_rect_t){20,y+23,u->width-40,25}, GLYPH_BODY, GLYPH_CENTER,
                      failed ? b->error : b->location, p.muted);
    }
    if (b->notice && !b->invalid) {
        int w = u->width < 360 ? u->width-20 : 340;
        glyph_rect_t r = {u->width-w-10,59,w,36};
        glyph_ui_box(u,r,10,p.raised);
        glyph_ui_outline(u,r,10,1,p.line);
        glyph_ui_text(u,r,GLYPH_SMALL,GLYPH_CENTER,b->notice,p.ink);
    }
    if (b->invalid) {
        int x = u->width < 437 ? u->width-315 : 122;
        glyph_ui_box(u, (glyph_rect_t){x,55,303,34}, 9, p.raised);
        glyph_ui_text(u, (glyph_rect_t){x+9,55,285,34}, GLYPH_SMALL, GLYPH_LEFT,
                      b->invalid == TOO_LONG ? "Address too long" :
                      "Enter an HTTPS address without spaces", p.error);
    }
    lumen_window_present(win);
    if (b->resizing && page_visible(b)) {
        fprintf(stderr, "[LANTERN] presented viewport %dx%d generation %d\n",
                b->viewport.w, b->viewport.h, b->generation);
        b->resizing = 0;
    }
    b->repaint = 0;
    return 0;
}

static void focus_address(browser *b)
{
    if (b->ui.focus != ADDRESS) strcpy(b->edit, b->location);
    b->ui.focus = ADDRESS;
    b->cursor = (int)strlen(b->edit);
    b->selected = b->cursor != 0;
    b->repaint = 1;
}

static void blur_address(browser *b)
{
    b->ui.focus = b->selected = b->invalid = 0;
    b->repaint = 1;
}

static void submit(browser *b)
{
    if (b->invalid == TOO_LONG) return;
    const char *host = b->edit;
    if (!strncasecmp(host, "https://", 8)) host += 8;
    lantern_msg m = { .type = L_GO };
    int n = snprintf(m.text, sizeof(m.text), "https://%s", host);
    if (!*host || strchr("/?#:", *host) || strpbrk(host, " \t\r\n") ||
        (host == b->edit && strstr(host, "://")) || n < 0 || n >= URL_CAP) {
        b->invalid = n >= URL_CAP ? TOO_LONG : BAD_ADDRESS;
        b->repaint = 1;
        return;
    }
    queue(b, m);
    strcpy(b->location, m.text);
    b->waiting = 1;
    blur_address(b);
}

static void edit(browser *b, unsigned c)
{
    b->repaint = 1;
    int n = (int)strlen(b->edit);
    if (c == 27 || c == '\t') { blur_address(b); return; }
    if (c == '\r' || c == '\n') { submit(b); return; }
    if (c == 1) { focus_address(b); return; }
    if (c == KEY_RIGHT || c == KEY_LEFT) {
        if (b->selected) b->cursor = c == KEY_LEFT ? 0 : n;
        else if (c == KEY_LEFT && b->cursor) --b->cursor;
        else if (c == KEY_RIGHT && b->cursor < n) ++b->cursor;
        b->selected = 0;
        return;
    }
    if (c == 21 || c == 127 || c == 8) {
        b->invalid = 0;
        if (c == 21 || b->selected) {
            b->edit[0] = 0;
            b->cursor = 0;
        } else if (b->cursor) {
            --b->cursor;
            memmove(b->edit+b->cursor, b->edit+b->cursor+1, (size_t)(n-b->cursor));
        }
        b->selected = 0;
    } else if (c >= 32 && c < 127) {
        if (b->selected) {
            b->edit[0] = 0;
            n = b->cursor = 0;
        }
        b->selected = 0;
        if (n + 1 >= URL_CAP) { b->invalid = TOO_LONG; return; }
        b->invalid = 0;
        memmove(b->edit+b->cursor+1, b->edit+b->cursor, (size_t)(n+1-b->cursor));
        b->edit[b->cursor++] = (char)c;
    }
}

/* Lumen sends one press for each US layout byte and four synthetic arrows.
 * Preserve shifted characters and send a release after each press. */
static void key(browser *b, unsigned c)
{
    if (b->notice) { b->notice = NULL; b->repaint = 1; }
    if (c == 19) { b->invalid = 0; request_document(b); return; } /* Ctrl+S */
    if (c == 12) { focus_address(b); return; }  /* Ctrl+L */
    if (c == 18) { blur_address(b); queue(b, (lantern_msg){ .type = L_RELOAD }); return; }
    if (b->ui.focus == ADDRESS) { edit(b, c); return; }
    lantern_msg m = { .type=L_KEY, .down=1 };
    switch (c) {
    case KEY_UP:    m.value=0xff52; m.x=103; break;
    case KEY_DOWN:  m.value=0xff54; m.x=108; break;
    case KEY_RIGHT: m.value=0xff53; m.x=106; break;
    case KEY_LEFT:  m.value=0xff51; m.x=105; break;
    case '\r': case '\n': m.value=0xff0d; m.x=28; break;
    case 8: case 127: m.value=0xff08; m.x=14; break;
    case '\t': m.value=0xff09; m.x=15; break;
    case 27: m.value=0xff1b; m.x=1; break;
    default: {
        if (c > 126 || !c) return;
        if (c <= 26) { c += 'a'-1; m.mods = L_CTRL; }
        static const char base[]  = "  1234567890-=  qwertyuiop[]  asdfghjkl;'\x60 \\zxcvbnm,./";
        static const char shift[] = "  !@#$%^&*()_+  QWERTYUIOP{}  ASDFGHJKL:\"~ |ZXCVBNM<>?";
        const char *p = strchr(base, (int)c);
        if (c == ' ') m.x = 57;
        else if (p) m.x = (int)(p - base);
        else if ((p = strchr(shift, (int)c))) { m.x = (int)(p-shift); m.mods |= L_SHIFT; }
        else return;
        m.value = (int)c;
        break;
    }
    }
    queue(b, m);
    m.down = 0;
    queue(b, m);
}

static void leave(browser *b)
{
    if (b->page_down) {
        queue(b, (lantern_msg){ .type=L_BUTTON, .x=b->last_x, .y=b->last_y, .value=1 });
        b->page_down = 0;
    }
    if (b->inside) queue(b, (lantern_msg){ .type=L_MOVE, .x=-1, .y=-1 });
    b->inside = 0;
}

/* Lumen may adapt the initial window for display density. Keep that
 * toolbar scale across user resizes and give WebKit every content pixel. */
static int layout(browser *b, lumen_window_t *win)
{
    b->surface = (surface_t){ win->backbuf, win->w, win->h, win->stride };
    int width = (win->w * L_WIDTH + b->initial_width/2) / b->initial_width;
    glyph_ui_begin_glass(&b->ui, &b->surface, width < 320 ? 320 : width);
    int top = glyph_px(&b->ui, BAR);
    int w = win->w, h = win->h - top;
    if (!lantern_size(w, h)) {
        fprintf(stderr, "[LANTERN] unsupported viewport %dx%d\n", w, h);
        return -1;
    }
    if (w != b->viewport.w || h != b->viewport.h) {
        if (b->generation == INT32_MAX) return -1;
        leave(b);
        b->ui.hover = b->ui.pressed = 0;
        b->have_frame = 0;
        b->resizing = 1;
        queue(b, (lantern_msg){ .type=L_RESIZE, .x=w, .y=h, .value=++b->generation });
    }
    b->viewport = (glyph_rect_t){ 0, top, w, h };
    b->repaint = 1;
    return 0;
}

static void mouse(browser *b, const lumen_event_t *e)
{
    int x = e->mouse.x, y = e->mouse.y, what = e->mouse.evtype, buttons = e->mouse.buttons;
    int old_hover = b->ui.hover, old_pressed = b->ui.pressed;
    int hit = glyph_ui_pointer(&b->ui, x, y, what, buttons);
    if (old_hover != b->ui.hover || old_pressed != b->ui.pressed) b->repaint = 1;
    if (b->notice && what == LUMEN_MOUSE_DOWN) { b->notice = NULL; b->repaint = 1; }
    if (hit == L_SAVE_PAGE) { request_document(b); return; }
    if (hit == ADDRESS) { focus_address(b); return; }
    if (hit == GO) { submit(b); return; }
    if (hit) {
        blur_address(b);
        queue(b, (lantern_msg){ .type=hit });
        return;
    }
    glyph_rect_t r = b->viewport;
    if (!page_visible(b) || x < r.x || x >= r.x+r.w || y < r.y || y >= r.y+r.h) {
        leave(b);
        return;
    }
    b->inside = 1;
    b->last_x = x-r.x;
    b->last_y = y-r.y;
    lantern_msg m = { .x=b->last_x, .y=b->last_y };
    if (what == LUMEN_MOUSE_WHEEL) {
        m.type = L_SCROLL;
        m.value = -e->mouse.scroll;
    } else if (what == LUMEN_MOUSE_MOVE) {
        m.type = L_MOVE;
    } else if (what == LUMEN_MOUSE_DOWN) {
        blur_address(b);
        m.type = L_BUTTON;
        m.value = (buttons & 1) ? 1 : (buttons & 2) ? 3 : 2;
        m.down = 1;
        if (m.value == 1) b->page_down = 1;
        else {
            /* Lumen only sends a separate release for the left button. */
            queue(b, m);
            m.down = 0;
        }
    } else if (what == LUMEN_MOUSE_UP && b->page_down) {
        m.type = L_BUTTON;
        m.value = 1;
        b->page_down = 0;
    } else return;
    queue(b, m);
}

static int receive(browser *b, int channel, const uint32_t *shared, lumen_window_t *win)
{
    lantern_msg m;
    int rc = lantern_recv(channel, &m);
    if (rc <= 0) return rc;
    switch (m.type) {
    case L_ALIVE:
        b->alive = seconds();
        return 0;
    case L_DOCUMENT: {
        if (!b->saving || b->ack) return -1;
        b->saving = 0;
        b->ack = m.value > 0;
        char path[256];
        if (m.value == DOC_TOO_LARGE || m.value > L_CAPACITY)
            b->notice = "This document exceeds the 8 MiB limit";
        else if (m.value <= 0) b->notice = "No complete document to save";
        else if (save_document(path,m.x,shared,m.value))
            b->notice = "Could not save in Downloads";
        else {
            b->notice = "Document saved in Downloads";
            fprintf(stderr,"[LANTERN] saved %d bytes to %s\n",m.value,path);
#ifdef LUMEN_OP_ACTIVITY
            struct {
                lumen_msg_hdr_t header;
                lumen_activity_t event;
            } msg = {{LUMEN_OP_ACTIVITY,sizeof(lumen_activity_t)},
                     {.window_id=win->id,.kind=LUMEN_DOWNLOAD,.items=1,.bytes=m.value}};
            strcpy(msg.event.path,path);
            if (publish(win->fd,&msg,sizeof(msg))) return -1;
#else
            (void)win;
#endif
        }
        break;
    }
    case L_FRAME:
        if (b->ack) return -1;
        b->ack = 1;
        /* Older frames can be in flight during a resize, including when
         * a restore returns to the original dimensions. Always ACK them. */
        if (m.value != b->generation || m.x != b->viewport.w || m.y != b->viewport.h)
            return 0;
        memcpy(b->pixels, shared, (size_t)m.x * m.y * sizeof(*shared));
        if (!b->error[0]) b->have_frame = 1;
        if (!b->waiting && !(b->flags & L_LOADING)) b->deadline = 0;
        break;
    case L_LOCATION:
        /* The URI may change before WebKit starts the next document. Old
         * pixels can still arrive in the meantime. STARTED and FINISHED
         * may also coalesce into just one notification. */
        if (m.x != b->navigation) {
            b->navigation = m.x;
            b->have_frame = b->waiting = 0;
            b->presented = 0;
        } else if (!(m.value & L_LOADING)) {
            b->waiting = 0; /* Same-document navigation, e.g. a fragment. */
        } else if (!(b->flags & L_LOADING)) {
            b->waiting = 1;
        }
        b->flags = m.value;
        if (!b->waiting && b->have_frame && !(b->flags & L_LOADING)) b->deadline = 0;
        else if (!b->deadline) b->deadline = seconds() + 120;
        b->error[0] = 0;
        if (m.text[0]) strcpy(b->location, m.text);
        break;
    case L_ERROR:
        b->deadline = 0;
        b->flags &= ~L_LOADING;
        b->have_frame = b->waiting = 0;
        strcpy(b->error, m.text[0] ? m.text : "WebKit could not load this address");
        fprintf(stderr, "[LANTERN] %s\n", b->error);
        break;
    default: return -1;
    }
    b->repaint = 1;
    return m.type == L_FRAME && page_visible(b);
}

static void warning(browser *b, const char *reason)
{
    b->flags = b->have_frame = b->waiting = 0;
    b->deadline = 0;
    b->notice = NULL;
    strcpy(b->error, reason);
    fprintf(stderr, "[LANTERN] %s\n", reason);
    b->repaint = 1;
}

/* Don't depend on the GLib loop to diagnose its own failure. The original
 * view has no heartbeat, so arm that check only after the first one. */
static void check_view(browser *b)
{
    time_t now = seconds();
    if (b->count && !b->blocked) b->blocked = now;
    if (!b->count) b->blocked = 0;
    if ((b->alive && now - b->alive >= 45) || (b->blocked && now - b->blocked >= 45)) {
        b->count = 0;
        b->blocked = b->alive = 0;
        warning(b, "View unresponsive. Retry with Reload or close.");
    } else if (b->deadline && now >= b->deadline) {
        warning(b, b->navigation ? "Page timed out. Reload to retry or close."
                                 : "Startup timed out. Reload to retry or close.");
    }
}

static void disconnected(browser *b, int *channel)
{
    if (b->disconnected) return;
    close(*channel);
    *channel = -1;
    b->count = b->ack = b->saving = 0;
    b->disconnected = 1;
    warning(b, "View stopped. Reload to relaunch or close.");
}

int browser_run(lumen_window_t *win, const char *url)
{
    int channel = lantern_channel();
    int supervisor = getenv("LANTERN_SUPERVISOR") ? lantern_descriptor("LANTERN_SUPERVISOR") : -1;
    uint32_t *shared = lantern_pixels(0);
    browser *b = calloc(1, sizeof(*b));
    int rc = 1;
    if (channel < 0 || !shared || !b || !(b->pixels = malloc(L_CAPACITY))) {
        perror("[LANTERN] interactive channel");
        goto out;
    }
    snprintf(b->location, sizeof(b->location), "%s", url);
    b->flags = L_LOADING;
    b->deadline = seconds() + 120;
    b->initial_width = win->w > L_WIDTH ? win->w : L_WIDTH;
    b->viewport = (glyph_rect_t){ 0, BAR, L_WIDTH, L_HEIGHT };
    if (layout(b, win) < 0) goto out;
    if (flush(b, channel) < 0) disconnected(b, &channel);
    if (paint(b, win)) goto out;
    /* Glyph may buffer events while waiting for a create or resize reply.
     * Check that queue before sleeping, even when the socket is quiet. */
    int drain_lumen = 1;
    for (;;) {
        /* Wait on both sources so a quiet desktop never stalls a page and
         * a busy page never starves the desktop. Queue bounded input while
         * the renderer starts up, retaining each frame ACK on EAGAIN. */
        /* Aegis can report events even for fd -1. Omit disabled
         * sources entirely, including the desktop under backpressure. */
        struct pollfd fds[3];
        nfds_t count = 0;
        struct pollfd *desktop = NULL, *view = NULL, *control = NULL;
        if (!b->count) {
            desktop = &fds[count++];
            *desktop = (struct pollfd){ .fd=win->fd, .events=POLLIN };
        }
        if (channel >= 0) {
            view = &fds[count++];
            *view = (struct pollfd){ .fd=channel,
                .events=POLLIN | ((b->count || b->ack) ? POLLOUT : 0) };
        }
        if (supervisor >= 0) {
            control = &fds[count++];
            *control = (struct pollfd){ .fd=supervisor, .events=POLLIN };
        }
        int n = poll(fds, count, desktop && drain_lumen ? 0 : 1000);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) break;
        if (control && control->revents) {
            /* The launcher normally waits for us before closing this socket.
             * Only remove the slot if we can claim this run's marker. */
            const char *owner = getenv("LANTERN_SLOT");
            if (owner && !strncmp(owner, SLOT_PREFIX, sizeof(SLOT_PREFIX) - 1) &&
                strlen(owner) == sizeof(SLOT_PREFIX) - 1 + 6 &&
                !strchr(owner + sizeof(SLOT_PREFIX) - 1, '/') && !unlink(owner))
                rmdir(LOCK_PATH);
            break;
        }
        if (view && (view->revents & (POLLERR|POLLHUP|POLLNVAL))) disconnected(b, &channel);
        if (desktop && (desktop->revents || drain_lumen)) {
            lumen_event_t e;
            int got = lumen_poll_event(win->fd, &e);
            if (got < 0 || (!got && (desktop->revents & (POLLERR|POLLHUP|POLLNVAL)))) break;
            if (!got) drain_lumen = 0;
            if (got) {
                if (e.type == LUMEN_EV_CLOSE_REQUEST) {
                    if (b->disconnected) { rc = 0; break; }
                    int sent = close_view(b, channel);
                    if (sent > 0) rc = 0;
                    if (!sent) {
                        fprintf(stderr, "[LANTERN] Timed out sending close to the renderer\n");
                        goto out;
                    }
                    break;
                }
                if (e.type == LUMEN_EV_THEME) { glyph_theme_load(); b->repaint = 1; }
                if (e.type == LUMEN_EV_FOCUS && !e.focus.focused) leave(b);
                if (e.type == LUMEN_EV_RESIZED) {
                    int w = e.resized.new_w, h = e.resized.new_h;
                    if (w != win->w || h != win->h) {
                        drain_lumen = 1;
                        if (lumen_window_apply_resize(win, w, h) < 0)
                            fprintf(stderr, "[LANTERN] could not resize window to %dx%d\n", w, h);
                        else if (layout(b, win) < 0) goto out;
                    }
                }
                if (e.type == LUMEN_EV_MOUSE) mouse(b, &e);
                if (e.type == LUMEN_EV_KEY && e.key.pressed) key(b, e.key.keycode);
            }
        }
        int frame = 0;
        if (b->disconnected) {
            for (int i = 0; i < b->count; ++i) {
                if (b->pending[i].type != L_RELOAD && b->pending[i].type != L_GO) continue;
                lantern_msg retry = { .type=L_GO };
                strcpy(retry.text, b->location);
                if (lantern_send(supervisor, &retry) == 1) {
                    rc = L_RELAUNCH;
                    goto out;
                }
                warning(b, "Cannot relaunch. Close and reopen Lantern.");
            }
            b->count = 0;
        } else {
            if (view && (view->revents & POLLIN)) frame = receive(b, channel, shared, win);
            if (frame < 0 || flush(b, channel) < 0) {
                disconnected(b, &channel);
                frame = 0;
            } else check_view(b);
        }
        if (b->repaint && paint(b, win)) break;
        if (frame) {
            ++b->presented;
            if (b->presented == 1 || b->presented % 60 == 0)
                fprintf(stderr, "[LANTERN] presented frame %u document %d\n",
                        b->presented, b->navigation);
        }
    }
    if (rc) fprintf(stderr, "[LANTERN] renderer or display disconnected\n");
out:
    if (supervisor >= 0) close(supervisor);
    if (channel >= 0) close(channel);
    if (shared) munmap(shared, L_CAPACITY);
    if (b) { free(b->pixels); free(b); }
    return rc;
}
