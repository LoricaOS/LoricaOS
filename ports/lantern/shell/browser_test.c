/* Drive the real browser loop through both sockets. The desktop endpoint
 * records a sample of every painted page. The view owns the shared buffer
 * again as soon as it sees an ACK and may immediately reuse the storage. */
#define _GNU_SOURCE
#include "browser.h"
#include "launch.h"
#include "../interactive.h"
#include <assert.h>
#include <font.h>
#include <poll.h>
#include <stdio.h>
#include <sys/wait.h>

/* Linux silently ignores negative descriptors. Catch them before the
 * host can hide a guest busy loop during backpressure or after EOF. */
int __real_poll(struct pollfd *, nfds_t, int);
int __wrap_poll(struct pollfd *fds, nfds_t count, int timeout)
{
    for (nfds_t i = 0; i < count; ++i) assert(fds[i].fd >= 0);
    return __real_poll(fds, count, timeout);
}

enum { BAR = 52 };
static int desktop, view;
static const char *buffered_keys, *resize_keys;

int lumen_poll_event(int fd, lumen_event_t *e)
{
    if (buffered_keys && *buffered_keys) {
        *e = (lumen_event_t){ .type=LUMEN_EV_KEY, .key={.keycode=*buffered_keys++, .pressed=1} };
        return 1;
    }
    struct pollfd p = { .fd=fd, .events=POLLIN };
    if (poll(&p, 1, 0) <= 0) return 0;
    return recv(fd, e, sizeof(*e), MSG_WAITALL) == sizeof(*e) ? 1 : -1;
}

int lumen_window_apply_resize(lumen_window_t *w, int width, int height)
{
    if (!lantern_size(width, height)) return -1;
    if (w->backbuf) {
        buffered_keys = resize_keys;
        resize_keys = NULL;
    }
    /* Force a new backing store and a pitch distinct from the page pitch. */
    int stride = width + 3;
    void *buf = calloc((size_t)stride * height, sizeof(uint32_t));
    assert(buf);
    free(w->backbuf);
    w->backbuf = buf;
    w->w = width;
    w->h = height;
    w->stride = stride;
    return 0;
}

void lumen_window_present(lumen_window_t *w)
{
    uint32_t *pixels = w->backbuf;
    uint32_t sample = pixels[(w->h-1) * w->stride + w->w-1];
    assert(write(w->fd, &sample, sizeof(sample)) == sizeof(sample));
}

static void project(const char *location)
{
#ifdef LUMEN_OP_WORK
    lumen_msg_hdr_t header;
    lumen_work_t work;
    assert(recv(desktop,&header,sizeof(header),MSG_WAITALL) == sizeof(header));
    assert(header.op == LUMEN_OP_WORK && header.len == sizeof(work));
    assert(recv(desktop,&work,sizeof(work),MSG_WAITALL) == sizeof(work));
    assert(work.window_id == 83 && work.kind == LUMEN_WORK_WEB && !work.active);
    assert(work.count == (location != NULL));
    assert(!strcmp(work.paths[0],location ? location : ""));
#else
    (void)location;
#endif
}

static uint32_t painted(void)
{
    uint32_t sample;
    assert(recv(desktop, &sample, sizeof(sample), MSG_WAITALL) == sizeof(sample));
#ifdef LUMEN_OP_WORK
    assert(sample != LUMEN_OP_WORK); /* No extra publication on ordinary repaints. */
#endif
    return sample;
}

static void event(lumen_event_t e)
{
    assert(write(desktop, &e, sizeof(e)) == sizeof(e));
}

static void press(unsigned c)
{
    event((lumen_event_t){ .type=LUMEN_EV_KEY, .key={.keycode=c, .pressed=1} });
}

static void type(const char *s)
{
    while (*s) press((unsigned char)*s++);
}

static void mouse(int what, int x, int y, int buttons, int scroll)
{
    event((lumen_event_t){ .type=LUMEN_EV_MOUSE,
                           .mouse={.evtype=what,.x=x,.y=y,.buttons=buttons,.scroll=scroll} });
}

static void click(int x, int y)
{
    mouse(LUMEN_MOUSE_DOWN, x, y, 1, 0);
    mouse(LUMEN_MOUSE_UP, x, y, 0, 0);
}

static lantern_msg expect(int kind)
{
    lantern_msg m;
    char byte;
    assert(recv(view, &byte, 1, MSG_PEEK) == 1);
    assert(lantern_recv(view, &m) == 1);
    assert(m.type == kind);
    return m;
}

static void expect_key(int keysym, int code, int mods)
{
    for (int down = 1; down >= 0; --down) {
        lantern_msg m = expect(L_KEY);
        assert(m.down == down && m.value == keysym && m.x == code && m.mods == mods);
    }
}

static void check_key(unsigned c, int keysym, int code, int mods)
{
    press(c);
    expect_key(keysym, code, mods);
}

static void descriptor(const char *name, int fd)
{
    char number[24];
    snprintf(number, sizeof(number), "%d", fd);
    assert(!setenv(name, number, 1));
}

static pid_t start_browser(int fd, const char *font, size_t *padding, int scale)
{
    int ui[2], channel[2];
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, ui));
    /* Darwin lacks AF_UNIX SOCK_SEQPACKET. Use datagrams for packet
     * boundaries, a stream for the close-only tests (a full datagram
     * queue on Darwin returns ENOBUFS instead of EAGAIN). */
    assert(!socketpair(AF_UNIX, padding ? SOCK_STREAM : SOCK_DGRAM, 0, channel));
    if (padding) {
        char block[4096] = {0};
        ssize_t n;
        assert(!fcntl(channel[1], F_SETFL, O_NONBLOCK));
        *padding = 0;
        while ((n = send(channel[1], block, sizeof(block), MSG_DONTWAIT)) > 0)
            *padding += (size_t)n;
        assert(*padding && n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK));
    }
    pid_t child = fork();
    assert(child >= 0);
    alarm(15);
    if (!child) {
        close(ui[0]);
        close(channel[0]);
        descriptor("LANTERN_CHANNEL", channel[1]);
        descriptor("LANTERN_PIXELS", fd);
        g_font_ui = font_load(font);
        assert(g_font_ui);
        lumen_window_t win = { .fd=ui[1], .id=83 };
        lumen_window_apply_resize(&win, L_WIDTH*scale, (L_HEIGHT+BAR)*scale);
        int rc = browser_run(&win, "https://example.org/");
        free(win.backbuf);
        _exit(rc);
    }
    close(ui[1]);
    close(channel[1]);
    desktop = ui[0];
    view = channel[0];
    project("https://example.org/");
    return child;
}

static void stop_browser(pid_t child)
{
    event((lumen_event_t){ .type=LUMEN_EV_CLOSE_REQUEST });
    expect(L_CLOSE);
    int status;
    assert(waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status));
    close(desktop);
    close(view);
}

static void close_under_pressure(int fd, const char *font, int drain)
{
    size_t padding;
    pid_t child = start_browser(fd, font, &padding, 1);
    painted();
    event((lumen_event_t){ .type=LUMEN_EV_CLOSE_REQUEST });
    struct pollfd ui = { .fd=desktop, .events=POLLIN };
    assert(poll(&ui, 1, 50) == 0); /* Still waiting for space. */
    if (drain) {
        char block[4096];
        while (padding) {
            size_t n = padding < sizeof(block) ? padding : sizeof(block);
            assert(recv(view, block, n, MSG_WAITALL) == (ssize_t)n);
            padding -= n;
        }
        expect(L_CLOSE);
    }
    assert(poll(&ui, 1, 3000) == 1);
    int status;
    assert(waitpid(child, &status, 0) == child && WIFEXITED(status));
    assert(WEXITSTATUS(status) == (drain ? 0 : 1));
    close(desktop);
    close(view);
}

static void launcher_exit(int fd, const char *font, int replaced)
{
    int control[2];
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, control));
    assert(!mkdir(LOCK_PATH, 0700));
    char owner[] = SLOT_PREFIX "XXXXXX";
    int marker = mkstemp(owner);
    assert(marker >= 0 && !close(marker));
    descriptor("LANTERN_SUPERVISOR", control[1]);
    assert(!setenv("LANTERN_SLOT", owner, 1));
    size_t padding;
    pid_t child = start_browser(fd, font, &padding, 1);
    unsetenv("LANTERN_SUPERVISOR");
    unsetenv("LANTERN_SLOT");
    close(control[1]);
    painted();
    if (replaced) assert(!unlink(owner));
    assert(!shutdown(control[0], SHUT_WR));
    int status;
    assert(waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 1);
    if (replaced) assert(!rmdir(LOCK_PATH)); /* New owner still holds the slot. */
    else assert(access(LOCK_PATH, F_OK) < 0 && errno == ENOENT);
    close(control[0]);
    close(desktop);
    close(view);
}

static void view_exit(int fd, const char *font, int retry)
{
    int control[2];
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, control));
    descriptor("LANTERN_SUPERVISOR", control[1]);
    size_t padding;
    pid_t child = start_browser(fd, font, &padding, 1);
    unsetenv("LANTERN_SUPERVISOR");
    close(control[1]);
    painted();
    const char *last = "https://example.net/final";
    lantern_msg location = { .type=L_LOCATION, .x=2 };
    strcpy(location.text, last);
    assert(lantern_send(view, &location) == 1);
    project(last);
    painted();
    close(view);
    painted(); /* A visible error, with the Lumen event loop still alive. */
    if (retry) {
        press(18);
        lantern_msg request;
        assert(recv(control[0], &request, sizeof request, MSG_PEEK) > 0);
        assert(lantern_recv(control[0], &request) == 1);
        assert(request.type == L_GO && !strcmp(request.text, last));
    } else event((lumen_event_t){ .type=LUMEN_EV_CLOSE_REQUEST });
    int status;
    assert(waitpid(child, &status, 0) == child && WIFEXITED(status));
    assert(WEXITSTATUS(status) == (retry ? L_RELAUNCH : 0));
    close(desktop);
    close(control[0]);
}

static void resize(int w, int h)
{
    event((lumen_event_t){ .type=LUMEN_EV_RESIZED, .resized={ .new_w=w, .new_h=h } });
}

static void expect_size(int w, int h, int generation)
{
    lantern_msg m = expect(L_RESIZE);
    assert(m.x == w && m.y == h && m.value == generation);
    painted(); /* Waiting for the resized frame. */
}

static void frame_edge(uint32_t *shared, int w, int h, int generation, uint32_t color)
{
    shared[w*h-1] = color;
    lantern_msg m = { .type=L_FRAME, .x=w, .y=h, .value=generation };
    assert(lantern_send(view, &m) == 1);
    expect(L_ACK);
    shared[w*h-1] = 0;
}

static void check_resize(int fd, const char *font, uint32_t *shared)
{
    /* Glyph can read keys while waiting for create and resize replies.
     * No further desktop traffic should be needed to deliver them. */
    buffered_keys = "lori";
    resize_keys = "ca";
    pid_t child = start_browser(fd, font, NULL, 1);
    buffered_keys = resize_keys = NULL;
    painted();
    expect_key('l', 38, 0);
    expect_key('o', 24, 0);
    expect_key('r', 19, 0);
    expect_key('i', 23, 0);
    resize(1278, 612);
    expect_size(1278, 560, 1);
    expect_key('c', 46, 0);
    expect_key('a', 30, 0);
    frame_edge(shared, L_WIDTH, L_HEIGHT, 0, 0x11111111);
    frame_edge(shared, 1278, 559, 1, 0x12121212); /* Incorrect height. */
    frame_edge(shared, 1278, 560, 1, 0x22222222);
    assert(painted() == 0x22222222);
    /* The last pixel survives reuse of the shared buffer after the ACK. */
    assert(lantern_send(view, &(lantern_msg){ .type=L_LOCATION, .value=L_CAN_BACK }) == 1);
    assert(painted() == 0x22222222);
    resize(4096, 4096); /* Failed desktop allocation leaves this window intact. */
    mouse(LUMEN_MOUSE_DOWN, 1277, 611, 1, 0);
    lantern_msg m = expect(L_BUTTON);
    assert(m.x == 1277 && m.y == 559 && m.down);
    assert(painted() == 0x22222222);

    /* Resize during a drag, then restore before the smaller frame arrives. */
    resize(398, 300);
    resize(L_WIDTH, L_HEIGHT+BAR);
    m = expect(L_BUTTON);
    assert(m.x == 1277 && m.y == 559 && !m.down);
    m = expect(L_MOVE);
    assert(m.x == -1 && m.y == -1);
    expect_size(398, 248, 2);
    expect_size(L_WIDTH, L_HEIGHT, 3);
    frame_edge(shared, 398, 248, 2, 0x33333333);
    frame_edge(shared, L_WIDTH, L_HEIGHT, 0, 0x44444444); /* Same size, stale. */
    frame_edge(shared, L_WIDTH, L_HEIGHT, 3, 0x55555555);
    assert(painted() == 0x55555555);

    resize(L_WIDTH, L_HEIGHT+BAR); /* Duplicate must not start a generation. */
    resize(1001, 640);
    expect_size(1001, 588, 4);
    click(25, 26);
    expect(L_BACK);
    click(860, 26);
    type("example.org/large");
    resize(398, 300);
    m = expect(L_RESIZE);
    assert(m.x == 398 && m.y == 248 && m.value == 5);
    click(398-32, 26);
    assert(!strcmp(expect(L_GO).text, "https://example.org/large"));
    stop_browser(child);

    /* An adapted initial size must also resize WebKit. A 2× toolbar stays
     * 104 pixels high as the window grows, with native page coordinates. */
    child = start_browser(fd, font, NULL, 2);
    expect_size(1280, 800, 1);
    resize(1497, 804);
    expect_size(1497, 700, 2);
    frame_edge(shared, 1497, 700, 2, 0x66666666);
    assert(painted() == 0x66666666);
    mouse(LUMEN_MOUSE_WHEEL, 1496, 104, 0, -1);
    m = expect(L_SCROLL);
    assert(m.x == 1496 && m.y == 0 && m.value == 1);
    stop_browser(child);
}

static void check_projects(int fd, const char *font)
{
    pid_t child = start_browser(fd,font,NULL,1);
    painted();
    lantern_msg m = {.type=L_LOCATION,.x=1,.text="about:blank"};
    assert(lantern_send(view,&m) == 1);
    project(NULL);
    painted();
    strcpy(m.text,"https://example.net/");
    memset(m.text+20,'x',235); /* Last fitting URL, then one byte too long. */
    m.text[255] = 0;
    assert(lantern_send(view,&m) == 1);
    project(m.text);
    painted();
    strcat(m.text,"y");
    assert(lantern_send(view,&m) == 1);
    project(NULL);
    painted();
    press(12); painted();
    type("news.test");
    for (int i = 0; i < 9; ++i) painted();
    press('\r');
    assert(!strcmp(expect(L_GO).text,"https://news.test"));
    project("https://news.test");
    painted();
    stop_browser(child);
}

#ifdef LUMEN_OP_ACTIVITY
static void check_save(int fd, const char *font, uint32_t *shared)
{
    char home[] = "/tmp/lantern-save-XXXXXX", dir[128];
    assert(mkdtemp(home) && !setenv("HOME",home,1));
    snprintf(dir,sizeof(dir),"%s/Downloads",home);
    pid_t child = start_browser(fd,font,NULL,1);
    painted();
    assert(lantern_send(view,&(lantern_msg){.type=L_LOCATION,.x=4,
                .text="https://example.org/"}) == 1);
    painted();
    const uint32_t color = 0x12345678;
    frame_edge(shared,L_WIDTH,L_HEIGHT,0,color);
    assert(painted() == color);
    for (int i = 0; i < 2; ++i) {
        if (i == 0) {
            click(608,26);
            assert(painted() == color); /* Save button pressed. */
        } else press(19);
        assert(expect(L_SAVE_PAGE).x == 4);
        assert(painted() == color);
        assert(lantern_send(view,&(lantern_msg){.type=L_DOCUMENT,
                    .value=i ? DOC_MISSING : DOC_TOO_LARGE}) == 1);
        /* No activity on failure, no page loss and no ACK without bytes. */
        assert(painted() == color && access(dir,F_OK) && errno == ENOENT);
    }
    char names[2][256];
    unsigned char bytes[] = {0x41,0,0xff,0x02};
    for (int i = 0; i < 3; ++i) {
        if (i == 2) {
            /* A regular file blocking the download directory is an error. */
            for (int k = 0; k < 2; ++k) {
                int in = open(names[k],O_RDONLY);
                unsigned char saved[sizeof bytes+1];
                assert(in >= 0 && read(in,saved,sizeof(saved)) == sizeof(bytes));
                bytes[0] = 0x41+k;
                assert(!memcmp(saved,bytes,sizeof bytes));
                close(in);
                assert(!unlink(names[k]));
            }
            assert(!rmdir(dir));
            int file = open(dir,O_CREAT|O_EXCL|O_WRONLY,0600);
            assert(file >= 0 && !close(file));
        }
        press(19);
        assert(expect(L_SAVE_PAGE).x == 4);
        assert(painted() == color);
        bytes[0] = 0x41+i;
        memcpy(shared,bytes,sizeof bytes);
        assert(lantern_send(view,&(lantern_msg){.type=L_DOCUMENT,.x=DOC_HTML,.value=sizeof bytes}) == 1);
        expect(L_ACK);
        memset(shared,0,sizeof bytes);
        if (i < 2) {
            lumen_msg_hdr_t hdr;
            lumen_activity_t a;
            assert(recv(desktop,&hdr,sizeof(hdr),MSG_WAITALL) == sizeof(hdr));
            assert(hdr.op == LUMEN_OP_ACTIVITY && hdr.len == sizeof(a));
            assert(recv(desktop,&a,sizeof(a),MSG_WAITALL) == sizeof(a));
            assert(a.window_id == 83 && a.kind == LUMEN_DOWNLOAD && a.items == 1);
            assert(a.bytes == sizeof(bytes) && !strncmp(a.path,dir,strlen(dir)));
            assert(strstr(a.path,"/page-") && !strcmp(a.path+strlen(a.path)-5,".html"));
            strcpy(names[i],a.path);
            if (i) assert(strcmp(names[0],names[1]));
        }
        assert(painted() == color);
    }
    stop_browser(child);
    assert(!unlink(dir) && !rmdir(home));
}
#endif

int main(int argc, char **argv)
{
    assert(argc == 3);
    int fd = open(argv[1], O_CREAT | O_EXCL | O_RDWR, 0600);
    assert(fd >= 0 && !ftruncate(fd, L_CAPACITY));
    close_under_pressure(fd, argv[2], 1);
    close_under_pressure(fd, argv[2], 0);
    launcher_exit(fd, argv[2], 0);
    launcher_exit(fd, argv[2], 1);
    view_exit(fd, argv[2], 0);
    view_exit(fd, argv[2], 1);
    uint32_t *shared = mmap(NULL, L_CAPACITY, PROT_READ|PROT_WRITE, MAP_SHARED, fd, 0);
    assert(shared != MAP_FAILED);
    check_projects(fd, argv[2]);
    check_resize(fd, argv[2], shared);
    pid_t child = start_browser(fd, argv[2], NULL, 1);
    painted();
    const lantern_msg frame = { .type=L_FRAME, .x=L_WIDTH, .y=L_HEIGHT };
    memset(shared, 0x11, L_BYTES);
    assert(lantern_send(view, &frame) == 1);
    expect(L_ACK);
    memset(shared, 0x22, L_BYTES);
    assert(painted() == 0x11111111);
    /* A toolbar repaint after the ACK must still show the private copy. */
    assert(lantern_send(view, &(lantern_msg){ .type=L_LOCATION, .text="https://example.org/" }) == 1);
    assert(painted() == 0x11111111);
    click(61, 26); /* Disabled Forward must not dispatch. */
    press(18); /* Ctrl+R */
    expect(L_RELOAD);
    assert(painted() == 0x11111111);
    assert(lantern_send(view, &frame) == 1);
    expect(L_ACK);
    assert(painted() == 0x22222222);
    /* Coalesced navigation with no observable L_LOADING transition. */
    assert(lantern_send(view, &(lantern_msg){ .type=L_LOCATION, .x=1,
                                             .text="https://example.com/" }) == 1);
    project("https://example.com/");
    assert(painted() != 0x22222222);
    memset(shared, 0x33, L_BYTES);
    assert(lantern_send(view, &frame) == 1);
    expect(L_ACK);
    assert(painted() == 0x33333333);
    assert(lantern_send(view, &(lantern_msg){ .type=L_ERROR, .text="test load failure" }) == 1);
    uint32_t failure = painted();
    assert(failure != 0x33333333);
    assert(lantern_send(view, &frame) == 1);
    expect(L_ACK);
    assert(painted() == failure);
    assert(lantern_send(view, &(lantern_msg){ .type=L_LOCATION, .x=2, .text="https://example.net/",
                                             .value=L_CAN_BACK|L_CAN_FORWARD }) == 1);
    project("https://example.net/");
    painted();
    assert(lantern_send(view, &frame) == 1);
    expect(L_ACK);
    assert(painted() == 0x33333333);

    click(61, 26);
    expect(L_FORWARD);
    click(25, 26);
    expect(L_BACK);
    click(97, 26);
    expect(L_RELOAD);
    click(320, 26);
    type("http://example.com\r"); /* Unsupported scheme stays in the editor. */
    press(1); /* Ctrl+A */
    type("example.com/x");
    press(127);
    type("az");
    press(0xf4); /* Left */
    type("b\r");
    assert(!strcmp(expect(L_GO).text, "https://example.com/abz"));
    press(12); /* Ctrl+L */
    type("HTTPS://example.io:8080/");
    click(608, 26); /* The editor's Go button. */
    assert(!strcmp(expect(L_GO).text, "https://example.io:8080/"));
    assert(lantern_send(view, &(lantern_msg){ .type=L_LOCATION, .x=3,
                                             .text="https://example.io:8080/" }) == 1);
    assert(lantern_send(view, &frame) == 1);
    expect(L_ACK);
    press(12);
    type("ignored\033");
    check_key('A', 'A', 30, L_SHIFT);
    check_key('.', '.', 52, 0);
    check_key(3, 'c', 46, L_CTRL);
    check_key(0xf1, 0xff52, 103, 0);
    check_key('\t', 0xff09, 15, 0);
    click(100, 80);
    for (int down = 1; down >= 0; --down) {
        lantern_msg m = expect(L_BUTTON);
        assert(m.x == 100 && m.y == 28 && m.down == down && m.value == 1);
    }
    mouse(LUMEN_MOUSE_WHEEL, 200, 300, 0, -2);
    lantern_msg m = expect(L_SCROLL);
    assert(m.value == 2 && m.x == 200 && m.y == 248);
    mouse(LUMEN_MOUSE_WHEEL, 200, 300, 0, 2);
    m = expect(L_SCROLL);
    assert(m.value == -2 && m.x == 200 && m.y == 248);
    mouse(LUMEN_MOUSE_MOVE, 639, 451, 0, 0);
    m = expect(L_MOVE);
    assert(m.x == 639 && m.y == 399);
    mouse(LUMEN_MOUSE_DOWN, 120, 70, 2, 0);
    for (int down = 1; down >= 0; --down) {
        m = expect(L_BUTTON);
        assert(m.x == 120 && m.y == 18 && m.down == down && m.value == 3);
    }
    mouse(LUMEN_MOUSE_DOWN, 0, BAR, 1, 0);
    assert(expect(L_BUTTON).down);
    mouse(LUMEN_MOUSE_MOVE, 0, BAR-1, 1, 0);
    assert(!expect(L_BUTTON).down);
    m = expect(L_MOVE);
    assert(m.x == -1 && m.y == -1);

    stop_browser(child);
#ifdef LUMEN_OP_ACTIVITY
    check_save(fd,argv[2],shared);
#endif
    close(fd);
    munmap(shared, L_CAPACITY);
    puts("Lantern rendering, resize, error recovery, navigation, input and bounded close passed");
}
