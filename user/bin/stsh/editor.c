#include "stsh.h"
#include <sys/ioctl.h>

static struct termios s_orig;
static int s_raw_active;

static void
raw_mode_on(void)
{
    if (s_raw_active)
        return;
    if (tcgetattr(STDIN_FILENO, &s_orig) < 0) return;
    struct termios raw = s_orig;
    raw.c_lflag &= ~(ICANON | ECHO | ISIG);
    raw.c_cc[VMIN]  = 1;
    raw.c_cc[VTIME] = 0;
    if (tcsetattr(STDIN_FILENO, TCSANOW, &raw) < 0) return;
    s_raw_active = 1;
}

static void
raw_mode_off(void)
{
    if (!s_raw_active)
        return;
    tcsetattr(STDIN_FILENO, TCSANOW, &s_orig);
    s_raw_active = 0;
}

/* Keep the cursor and a long line on one terminal row. Copy control bytes
 * from recalled multi-line commands as spaces for display only. */
static void
redraw(const char *prompt, const char *buf, int len, int pos)
{
    struct winsize ws;
    int cols = ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 1
             ? ws.ws_col - 1 : 79;
    int plen = (int)strlen(prompt);
    int start = plen + pos < cols ? 0 : plen + pos - cols + 1;
    int end = plen + len < start + cols ? plen + len : start + cols;
    char out[LINE_SIZE + 640];
    int n = 0;
    out[n++] = '\r';
    for (int i = start; i < end; ++i) {
        unsigned char c = i < plen ? prompt[i] : buf[i - plen];
        out[n++] = c < 32 || c == 127 ? ' ' : (char)c;
    }
    memcpy(out + n, "\033[K", 3);
    n += 3;
    if (end > plen + pos)
        n += snprintf(out + n, sizeof(out) - n, "\033[%dD", end - plen - pos);
    write(STDOUT_FILENO, out, n);
}

static int
read_key(void)
{
    unsigned char key;
    ssize_t n;
    do n = read(STDIN_FILENO, &key, 1); while (n < 0 && errno == EINTR);
    return n == 1 ? key : -1;
}

enum { WORD_LEFT = 256, WORD_RIGHT, DELETE_KEY };

/* Translate arrows to the same actions as the control keys. Consume a
 * complete CSI so unknown modified arrows never leave ";5C" on the line. */
static int
escape_key(void)
{
    int c = read_key();
    if (c == 'b') return WORD_LEFT;
    if (c == 'f') return WORD_RIGHT;
    if (c != '[' && c != 'O') return 0;
    char seq[16];
    int n = 0;
    while ((c = read_key()) >= 0 && c < 0x40)
        if (n < (int)sizeof(seq) - 1) seq[n++] = (char)c;
    seq[n] = '\0';
    if (c == 'C') return !strcmp(seq, "1;5") ? WORD_RIGHT : 6;
    if (c == 'D') return !strcmp(seq, "1;5") ? WORD_LEFT : 2;
    if (c == 'A') return 16;
    if (c == 'B') return 14;
    if (c == 'H' || (c == '~' && !strcmp(seq, "1"))) return 1;
    if (c == 'F' || (c == '~' && !strcmp(seq, "4"))) return 5;
    if (c == '~' && !strcmp(seq, "3")) return DELETE_KEY;
    return 0;
}

static int
word_left(const char *buf, int pos)
{
    while (pos && buf[pos-1] == ' ') --pos;
    while (pos && buf[pos-1] != ' ') --pos;
    return pos;
}

/* Keep the original line untouched until the user accepts a match. */
static int
search_history(int *match)
{
    char query[256] = "", label[300];
    int n = 0, start = 1;
    for (;;) {
        const char *line;
        int i = start;
        while ((line = hist_get(i)) && !strstr(line, query)) ++i;
        snprintf(label, sizeof(label), "(%sreverse-i-search) '%s': ",
                 line ? "" : "failed ", query);
        redraw(label, line ? line : "", line ? (int)strlen(line) : 0, 0);
        int c = read_key();
        if (c == 7) return 0; /* Ctrl-G */
        if (c == 27) c = escape_key();
        if (c == 18) {                   /* Ctrl-R again */
            if (line) start = i + 1;
        } else if (c == 127 || c == 8) {
            if (n) query[--n] = '\0';
            start = 1;
        } else if (c >= 32 && c < 127) {
            if (n < (int)sizeof(query) - 1) {
                query[n++] = (char)c;
                query[n] = '\0';
            }
            start = 1;
        } else {
            if (c < 0 || c == 3) return c;
            if (!line) return 0;
            *match = i;
            return c;
        }
    }
}

/* Returns length of line, -1 on EOF, or -2 on cancellation. */
int
editor_readline(const char *prompt, char *buf, int buflen)
{
    char draft[LINE_SIZE];
    int pos = 0, len = 0, offset = 0, saved_pos = 0;
    buf[0] = '\0';
    raw_mode_on();
    write(STDOUT_FILENO, prompt, strlen(prompt));

    for (;;) {
        int c = read_key();
        if (c == 27) c = escape_key();
        int next = offset;
        int searching = c == 18;
        if (searching) c = search_history(&next);
        if (c == 16 || c == 14) { /* Ctrl-P/N or Up/Down */
            next += c == 16 ? 1 : -1;
            if (next < 0 || (next && !hist_get(next))) continue;
            c = 0;
        }
        if (next != offset || (searching && c && next)) {
            if (!offset) {
                memcpy(draft, buf, len + 1);
                saved_pos = pos;
            }
            offset = next;
            snprintf(buf, buflen, "%s", offset ? hist_get(offset) : draft);
            len = (int)strlen(buf);
            pos = offset ? len : saved_pos;
        }
        switch (c) {
        case '\r':
        case '\n':
            if (searching) redraw(prompt, buf, len, len);
            raw_mode_off();
            write(STDOUT_FILENO, "\n", 1);
            return len;
        case DELETE_KEY:
        case -1:
        case 4: /* Ctrl-D */
            if (c == -1 || (c == 4 && len == 0)) {
                raw_mode_off();
                write(STDOUT_FILENO, "\n", 1);
                return -1;
            }
            if (pos < len) {
                memmove(buf + pos, buf + pos + 1, len - pos);
                --len;
            }
            break;
        case 3: /* Ctrl-C */
            buf[0] = '\0';
            raw_mode_off();
            write(STDOUT_FILENO, "\n", 1);
            return -2;
        case 1: pos = 0; break;
        case 5: pos = len; break;
        case 2: if (pos) --pos; break;
        case 6: if (pos < len) ++pos; break;
        case WORD_LEFT: pos = word_left(buf, pos); break;
        case WORD_RIGHT:
            while (pos < len && buf[pos] == ' ') ++pos;
            while (pos < len && buf[pos] != ' ') ++pos;
            break;
        case 11: /* Ctrl-K */
            len = pos;
            break;
        case 21: /* Ctrl-U */
        case 23: /* Ctrl-W */
        case 127:
        case 8:
            if (pos) {
                int start = c == 21 ? 0 : c == 23 ? word_left(buf, pos) : pos - 1;
                memmove(buf + start, buf + pos, len - pos);
                len -= pos - start;
                pos = start;
            }
            break;
        case 12: /* Ctrl-L */
            write(STDOUT_FILENO, "\033[2J\033[H", 7);
            break;
        case '\t':
            complete(buf, &pos, &len, buflen);
            break;
        default:
            if (c >= 32 && c < 127 && len < buflen - 1) {
                memmove(buf + pos + 1, buf + pos, len - pos);
                buf[pos++] = (char)c;
                ++len;
            }
            break;
        }
        buf[len] = '\0';
        redraw(prompt, buf, len, pos);
    }
}
