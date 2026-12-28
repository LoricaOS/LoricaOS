/* lumen_proto.h — Lumen external window protocol wire structs.
 * Included by both the client library and the Lumen server. */
#ifndef LUMEN_PROTO_H
#define LUMEN_PROTO_H

#include <stdint.h>

#define LUMEN_MAGIC     0x4C4D454Eu  /* "LMEN" */
/* v1 shipped incompatible menu layouts under one number. v2 is a
 * lockstep ABI: reject other versions before exchanging any frames. */
#define LUMEN_VERSION   2u

/* ── Handshake (no lumen_msg_hdr_t wrapper — sent raw) ──────────────── */

typedef struct {
    uint32_t magic;    /* LUMEN_MAGIC */
    uint32_t version;  /* LUMEN_VERSION */
} lumen_hello_t;

typedef struct {
    uint32_t magic;    /* LUMEN_MAGIC */
    uint32_t version;  /* server's supported version, even on rejection */
    uint32_t status;   /* 0=OK, 1=version unsupported, 2=server full */
} lumen_hello_reply_t;

static inline int lumen_hello_supported(uint32_t magic, uint32_t version)
{
    return magic == LUMEN_MAGIC && version == LUMEN_VERSION;
}

/* ── Common framed message header ───────────────────────────────────── */

typedef struct {
    uint32_t op;   /* opcode */
    uint32_t len;  /* bytes of payload following this header */
} lumen_msg_hdr_t;

/* ── Client → server opcodes ────────────────────────────────────────── */

#define LUMEN_OP_CREATE_WINDOW   1u
#define LUMEN_OP_DAMAGE          2u
#define LUMEN_OP_SET_TITLE       3u
#define LUMEN_OP_DESTROY_WINDOW  4u
#define LUMEN_OP_CREATE_PANEL    5u  /* chromeless, bottom-anchored, no focus */
#define LUMEN_OP_INVOKE          6u  /* ask server to run a built-in by name */
#define LUMEN_OP_DRAG_START      7u  /* begin compositor-brokered drag-and-drop */
#define LUMEN_OP_SET_ADMIN       8u  /* set per-window admin (red toolbar) flag */
#define LUMEN_OP_RESIZE_BUFFER   9u  /* client asks for a new-sized shared buffer;
                                      * reply = lumen_window_created_t + memfd,
                                      * exactly like CREATE_WINDOW. Sent by the
                                      * client after it receives LUMEN_EV_RESIZED. */
#define LUMEN_OP_ACTIVATE_WINDOW 10u /* dock → server: un-minimize + raise + focus
                                      * the window with this global id */
#define LUMEN_OP_RESIZE_SELF     11u /* client (panel) → server: resize me to w×h.
                                      * Reply = lumen_window_created_t + memfd. Lets
                                      * the dock grow/shrink to fit its task area. */
#define LUMEN_OP_SET_MENU        12u /* client → server: register this window's app
                                      * menu bar (File/Edit/…). Payload =
                                      * lumen_set_menu_t. The compositor shows it in
                                      * the top bar while the window is focused and
                                      * sends LUMEN_EV_MENU_INVOKE when an item is
                                      * chosen. */
#define LUMEN_OP_INVOKE_FOCUSED_MENU 13u /* shell panel → server: invoke a menu
                                      * command on whichever window is currently
                                      * focused (the shell doesn't own that
                                      * window, so it can't use SET_MENU's
                                      * per-window invoke path). Payload =
                                      * lumen_invoke_focused_menu_t. */

/* Optional v2 requests, leaving existing v1 payload sizes unchanged.
 * Only the focused window may copy or request a paste. The compositor
 * stores data, not commands, for the lifetime of the graphical session. */
/* Additive Studio messages. Paths describe already-open documents or
 * directories, never executables, shell arguments or command lines. */
#define LUMEN_OP_WORK       19u
#define LUMEN_OP_ACTIVITY   20u
#define LUMEN_EV_ACTIVITY   0x1fu
#define LUMEN_OP_REVEAL     21u
#define LUMEN_EV_MEDIA_KEY  0x20u
enum { LUMEN_WORK_FILES = 1, LUMEN_WORK_EDITOR, LUMEN_WORK_TERM, LUMEN_WORK_WEB };
enum { LUMEN_TRANSFER = 1, LUMEN_FINISHED, LUMEN_STOPPED, LUMEN_SHOT, LUMEN_DOWNLOAD };
typedef struct {
    uint32_t window_id, kind, count, active;
    char paths[8][256];
} lumen_work_t;
typedef struct {
    uint32_t window_id, kind, items;
    uint32_t id; /* assigned by Lumen and used to reveal this item */
    uint64_t bytes;
    char path[256];
} lumen_activity_t;

#define LUMEN_OP_COPY 14u
#define LUMEN_OP_PASTE 15u
#define LUMEN_OP_MODIFIED 16u
#define LUMEN_OP_MEDIA_VOLUME 17u /* top panel → session, uint32_t percent */
/* A playing client opts into a payload-free screenshot sound. No audio
 * data, file paths or window state travel over the display connection. */
#define LUMEN_OP_MEDIA_MIX 18u /* uint32_t: 1 writing PCM, 2 media keys only, 0 stopped */
#define LUMEN_EV_SHUTTER 0x1Eu
#define LUMEN_EV_PASTE 0x1Bu
#define LUMEN_CLIP_TEXT 0u
#define LUMEN_CLIP_FILE 1u
#define LUMEN_CLIP_CUT  2u
/* Absolute folder followed by basenames, delimited by LF. */
#define LUMEN_CLIP_BATCH_COPY 3u
#define LUMEN_CLIP_BATCH_CUT  4u
#define LUMEN_MOD_CTRL 1u
#define LUMEN_MOD_SHIFT 2u
typedef struct {
    uint32_t window_id, kind;
    char data[1024];
} lumen_clip_t;
typedef struct {
    uint32_t window_id, modified;
} lumen_modified_t;

/* Terminal paste is literal input, never a request to submit a command. */
static inline int lumen_terminal_line(const char *text)
{
    for (const unsigned char *p = (const unsigned char *)text; *p; ++p)
        if (*p < 32 || *p == 127) return 0;
    return 1;
}

/* Drag-and-drop operation requested by the SOURCE. The TARGET executes
 * it (the payload is a path, so the receiving app decides how to copy
 * or move). */
#define LUMEN_DND_MOVE 1u
#define LUMEN_DND_COPY 2u
#define LUMEN_DND_EXTRACT 3u /* archive path, LF, member → Files */

/* CREATE_WINDOW flags */
#define LUMEN_WIN_FLAG_FULLSCREEN 0x0001u  /* chromeless, framebuffer-sized,
                                            * at 0,0, focusable; width/height
                                            * in the request are ignored and
                                            * the reply carries the real fb
                                            * dimensions. Used by the
                                            * Applications launcher. */
#define LUMEN_WIN_FLAG_RESIZABLE  0x0002u  /* window can be maximized/snapped;
                                            * the compositor shows the green
                                            * button and the client must handle
                                            * LUMEN_EV_RESIZED (rebuild its
                                            * surface). Off = today's fixed
                                            * window, unchanged. */
#define LUMEN_WIN_FLAG_ONTOP      0x0004u  /* composite this window above all
                                            * normal windows (never covered by a
                                            * raised window). Panels get this by
                                            * default; regular windows opt in. */
#define LUMEN_WIN_FLAG_ADAPTIVE   0x0008u  /* Prefer logical dimensions. Lumen
                                            * may scale both or reduce height to
                                            * fit. Use the returned pixel size.
                                            * Older servers give the original 1x. */
#define LUMEN_WIN_FLAG_GLASS      0x0010u  /* material.h: inverse coverage + RGB.
                                            * Replaces keying in client pixels.
                                            * Window geometry and DAMAGE unchanged. */

typedef struct {
    uint16_t width;
    uint16_t height;
    uint16_t flags;      /* LUMEN_WIN_FLAG_* */
    uint16_t _pad;
    char     title[64];  /* null-terminated */
} lumen_create_window_t;

/* Panel: no chrome, no focus. Server positions it per `anchor`; width/height
 * are a request (a top-anchored panel is stretched to full screen width by
 * the server regardless of the requested width — see LUMEN_PANEL_TOP).
 * Reply uses lumen_window_created_t (same as CREATE_WINDOW) + memfd. */
#define LUMEN_PANEL_BOTTOM 0u  /* chromeless, bottom-center (the dock) */
#define LUMEN_PANEL_TOP    1u  /* chromeless, full-width strip at y=0 (the
                                * desktop shell's top bar) */

typedef struct {
    uint16_t width;
    uint16_t height;
    uint16_t anchor;     /* LUMEN_PANEL_* */
    uint16_t flags;      /* formerly zero padding; LUMEN_WIN_FLAG_GLASS */
} lumen_create_panel_t;

typedef struct {
    char name[32];   /* null-terminated, e.g. "terminal", "widgets" */
} lumen_invoke_t;

typedef struct {
    uint32_t window_id;
} lumen_damage_t;

typedef struct {
    uint32_t window_id;
    char     title[64];
} lumen_set_title_t;

typedef struct {
    uint32_t window_id;
} lumen_destroy_window_t;

/* SET_ADMIN: terminal reports its shell's admin-session state so Lumen
 * tints THAT window's titlebar red. admin=1 elevated, 0 normal. (Future:
 * scope to the active tab once multi-tab terminal windows exist.) */
typedef struct {
    uint32_t window_id;
    uint32_t admin;
} lumen_set_admin_t;

/* RESIZE_BUFFER: client's response to LUMEN_EV_RESIZED — asks the server to
 * allocate a fresh shared buffer at the new client-area size. The server
 * replies with lumen_window_created_t + the new memfd via SCM_RIGHTS. */
typedef struct {
    uint32_t window_id;
    uint32_t width;
    uint32_t height;
} lumen_resize_buffer_t;

/* ACTIVATE_WINDOW: dock asks the server to restore+raise+focus a window by its
 * global id (from LUMEN_EV_WINDOW_LIST). */
typedef struct {
    uint32_t gid;
} lumen_activate_window_t;

/* RESIZE_SELF: a client (the dock panel) asks to be resized to w×h. Reply is a
 * lumen_window_created_t + new memfd, same shape as CREATE_WINDOW. */
typedef struct {
    uint32_t width;
    uint32_t height;
} lumen_resize_self_t;

/* One window in LUMEN_EV_WINDOW_LIST. The event body is `count` of these back to
 * back (hdr.len = count * sizeof). */
typedef struct {
    uint32_t gid;
    uint8_t  minimized;
    uint8_t  focused;
    uint8_t  _pad[2];
    char     title[64];
} lumen_window_info_t;

/* DRAG_START: sent while the source still holds the left button (the
 * press that began in its content area). The compositor takes over:
 * draws the ghost label at the cursor, sends DRAG_OVER/DRAG_LEAVE to
 * the proxy window under the pointer, and delivers DROP on release. */
typedef struct {
    uint32_t window_id;  /* source window */
    uint8_t  op;         /* LUMEN_DND_* */
    uint8_t  _pad[3];
    char     label[64];  /* ghost text (e.g. file basename) */
    char     path[256];  /* payload: absolute path */
} lumen_drag_start_t;

/* ── App menu bar (top-bar File/Edit/… for the focused window) ──────── */
/* These bound a FIXED-SIZE wire frame (lumen_set_menu_t below), which is sent
 * whole on every menu change no matter how small the actual menu is. Keep the
 * product small enough that the frame fits comfortably inside one AF_UNIX ring
 * (UNIX_BUF_SIZE, 4096): a frame LARGER than the ring can never be written in
 * one go, so the writer spins waiting for space that a busy single-threaded
 * compositor may not free promptly, and both ends end up stuck mid-frame —
 * that was the top-bar freeze. At 6x12 the worst case is 2504 bytes; the
 * richest menu actually shipped is 4 columns of 5 items. */
/* A focused app may opt a menu command into the desktop's ESC+control
 * shortcuts. Ctrl+Shift and Ctrl+Alt share this input encoding. Use
 * uppercase ASCII letters. System shortcuts take priority. */
#define LUMEN_CTRL_SHIFT(letter) (0x4c530000u | ((letter) & 31u))

#define LUMEN_MENU_MAX_COLS   6   /* titles: File, Edit, View, … */
#define LUMEN_MENU_MAX_ITEMS  12  /* items per title */
#define LUMEN_MENU_LABEL_LEN  28

typedef struct {
    char     label[LUMEN_MENU_LABEL_LEN]; /* "" (empty) = separator line */
    uint32_t command;                     /* app-defined; echoed back on invoke */
} lumen_menu_item_t;

typedef struct {
    char     title[LUMEN_MENU_LABEL_LEN]; /* column title */
    uint16_t item_count;
    uint16_t _pad;
    lumen_menu_item_t items[LUMEN_MENU_MAX_ITEMS];
} lumen_menu_col_t;

/* SET_MENU payload: the full menu for one window. Fixed-size so the server's
 * exact-length opcode check applies. col_count == 0 clears the window's menu.
 * MUST stay under UNIX_BUF_SIZE — see the note on the maxima above. */
typedef struct {
    uint32_t window_id;
    uint16_t col_count;
    uint16_t _pad;
    lumen_menu_col_t cols[LUMEN_MENU_MAX_COLS];
} lumen_set_menu_t;

/* Freeze both directions, not just the maximum socket write. */
_Static_assert(sizeof(lumen_set_menu_t) == 2504, "v2 menu layout changed");
_Static_assert(sizeof(lumen_msg_hdr_t) + sizeof(lumen_set_menu_t) < 4096,
               "menu frame must fit in one AF_UNIX socket ring");

/* INVOKE_FOCUSED_MENU payload: the shell picked a menu item; the server
 * targets whichever window is focused at delivery time (not necessarily
 * addressed by id — the shell only ever saw that window's menu via
 * LUMEN_EV_MENU_STATE, it doesn't track window lifecycles). */
typedef struct {
    uint32_t command;
} lumen_invoke_focused_menu_t;

/* ── Server → client (CREATE_WINDOW reply) ──────────────────────────── */
/* Sent as framed message (hdr.op=0) via sendmsg with SCM_RIGHTS memfd  */

typedef struct {
    uint32_t status;     /* 0=OK, nonzero=errno */
    uint32_t window_id;
    uint32_t width;      /* actual width Lumen assigned */
    uint32_t height;     /* actual height Lumen assigned */
    int32_t  x, y;       /* screen position Lumen placed the window at */
} lumen_window_created_t;

/* ── Server → client event opcodes ─────────────────────────────────── */

#define LUMEN_EV_KEY           0x10u
#define LUMEN_EV_MOUSE         0x11u
#define LUMEN_EV_CLOSE_REQUEST 0x12u
#define LUMEN_EV_FOCUS         0x13u
#define LUMEN_EV_THEME         0x1Cu /* empty: reload this user's preferences and repaint */
#define LUMEN_EV_PANEL_THEME   0x1Du /* display values for independently started panels */
typedef struct {
    int32_t accent, light, glass, animations, dock_lift;
    int32_t clock24, clock_date, clock_seconds, tz_offset;
    int32_t wifi_banners, notification_badge, media_volume;
} lumen_panel_theme_t;
#define LUMEN_EV_RESIZED       0x14u  /* v1: defined but never sent */
#define LUMEN_EV_DRAG_OVER     0x15u  /* pointer over this window during DnD */
#define LUMEN_EV_DRAG_LEAVE    0x16u  /* pointer left this window during DnD */
#define LUMEN_EV_DROP          0x17u  /* release: payload delivered here */
#define LUMEN_EV_WINDOW_LIST   0x18u  /* server → dock: the open-window list
                                       * (body = N × lumen_window_info_t) */
#define LUMEN_EV_MENU_INVOKE   0x19u  /* server → client: a top-bar app-menu item
                                       * was chosen (body = lumen_menu_invoke_t) */
#define LUMEN_EV_MENU_STATE    0x1Au  /* server → shell panel: the currently
                                       * focused window's menu (or col_count=0
                                       * if it has none/nothing is focused).
                                       * Sent whenever focus changes. Body =
                                       * lumen_set_menu_t (window_id = the
                                       * focused window's id, needed so the
                                       * shell can echo it back via
                                       * LUMEN_OP_INVOKE_FOCUSED_MENU). */

/* LUMEN_EV_MOUSE evtype values */
#define LUMEN_MOUSE_MOVE  0u
#define LUMEN_MOUSE_DOWN  1u
#define LUMEN_MOUSE_UP    2u
#define LUMEN_MOUSE_WHEEL 3u  /* `scroll` carries the wheel delta (+up/−down) */

typedef struct {
    uint32_t window_id;
    uint32_t keycode;    /* (uint8_t)char from keyboard ISR */
    uint32_t modifiers;  /* reserved, 0 in v1 */
    uint8_t  pressed;    /* 1=down */
    uint8_t  _pad[3];
} lumen_key_event_t;

typedef struct {
    uint32_t window_id;
    int32_t  x, y;       /* client-area-relative (after subtracting chrome) */
    uint8_t  buttons;    /* bitmask: bit0=left, bit1=right, bit2=middle */
    uint8_t  evtype;     /* LUMEN_MOUSE_* */
    int8_t   scroll;     /* wheel delta (+up/−down), only for WHEEL evtype */
    uint8_t  modifiers;   /* LUMEN_MOD_*, reserved zero on older servers */
} lumen_mouse_event_t;

typedef struct {
    uint32_t window_id;
} lumen_close_request_t;

typedef struct {
    uint32_t window_id;
    uint8_t  focused;
    uint8_t  _pad[3];
} lumen_focus_event_t;

typedef struct {
    uint32_t window_id;
    uint32_t new_width;
    uint32_t new_height;
} lumen_resized_event_t;

typedef struct {
    uint32_t window_id;
    int32_t  x, y;       /* client-area-relative */
    uint8_t  op;         /* LUMEN_DND_* */
    uint8_t  _pad[3];
} lumen_drag_over_t;

typedef struct {
    uint32_t window_id;
} lumen_drag_leave_t;

typedef struct {
    uint32_t window_id;
    uint32_t command;   /* app-defined command id of the chosen menu item */
} lumen_menu_invoke_t;

typedef struct {
    uint32_t window_id;
    int32_t  x, y;       /* client-area-relative drop point */
    uint8_t  op;         /* LUMEN_DND_* */
    uint8_t  _pad[3];
    char     path[256];  /* payload */
} lumen_drop_event_t;

#endif /* LUMEN_PROTO_H */
