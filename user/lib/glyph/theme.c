/* Runtime preferences: /etc/aegis/theme.conf followed by per-user overrides
 * in $HOME/.config/aegis/theme.conf. Publish complete files by rename. */
#include "glyph_theme.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <errno.h>
#include <limits.h>

/* Live theme state — default accent "indigo", animations on, 24-hour clock,
 * traditional scrolling, UTC, dark theme, normal pointer, Afterglow wallpaper,
 * night light off, NTP on. Keep in sync with apply_palette(). */
glyph_theme_t g_glyph_theme = {
    .accent = 0x006366F1u, .accent_hover = 0x007C7FF5u, .accent_active = 0x004F52D6u,
    .animations = 1, .clock_24h = 1, .natural_scroll = 0, .tz_offset_min = 0,
    .light = 0, .pointer_speed = 150, .wallpaper = 0, .night_light = 0, .ntp_auto = 1,
    .glass = GLYPH_FROSTED, .dock_lift = 1, .clock_date = 1,
    .wifi_banners = 1, .notification_badge = 1, .double_click_ms = 400, .media_volume = 100,
    /* terminal: Lorica scheme, 16px, block cursor, blinking, 500-line history */
    .term_scheme = 0, .term_font_px = 16, .term_cursor = 0, .term_blink = 1,
    .term_scrollback = 500,
    /* dark palette */
    .bg = 0x000D0E14u, .surface = 0x00171923u, .surface_2 = 0x001F2230u,
    .hover = 0x002A2E40u, .input_bg = 0x0011121Au,
    .desktop_top = 0x001D1C30u, .desktop_bot = 0x000B0B12u,
    .border = 0x002A2D3Cu, .border_strong = 0x003B3F52u,
    .text = 0x00F4F7FFu, .text_dim = 0x00BBC6DAu, .text_faint = 0x009AA9C3u,
    .text_on_accent = 0x00FFFFFFu,
    .ok = 0x0030C85Au, .warn = 0x00E8B23Eu, .error = 0x00FF5F57u,
};

/* Indices are persistent preferences. Append rather than reorder. */
static const char *s_walls[] = { "Afterglow", "Solid", "Slate", "Accent", "Ridge" };
static const int   s_nwalls = (int)(sizeof(s_walls) / sizeof(s_walls[0]));

/* Set the 13 palette fields from the theme mode. */
static void
apply_palette(int light)
{
    if (light) {
        g_glyph_theme.bg             = 0x00E6E9F0u;
        g_glyph_theme.surface        = 0x00FBFCFEu;
        g_glyph_theme.surface_2      = 0x00EEF1F6u;
        g_glyph_theme.hover          = 0x00E0E5EFu;
        g_glyph_theme.input_bg       = 0x00FFFFFFu;
        g_glyph_theme.desktop_top    = 0x00D6E2F2u;
        g_glyph_theme.desktop_bot    = 0x00BCCEE6u;
        g_glyph_theme.border         = 0x00D0D6E0u;
        g_glyph_theme.border_strong  = 0x00B4BFCEu;
        g_glyph_theme.text           = 0x0013223Au;
        g_glyph_theme.text_dim       = 0x00475770u;
        g_glyph_theme.text_faint     = 0x0060718Bu;
        g_glyph_theme.text_on_accent = 0x00FFFFFFu;
        /* Deeper status hues for AA contrast on the light surfaces. */
        g_glyph_theme.ok             = 0x001E8E3Eu;
        g_glyph_theme.warn           = 0x00B06000u;
        g_glyph_theme.error          = 0x00C5221Fu;
    } else {
        g_glyph_theme.bg             = 0x000D0E14u;
        g_glyph_theme.surface        = 0x00171923u;
        g_glyph_theme.surface_2      = 0x001F2230u;
        g_glyph_theme.hover          = 0x002A2E40u;
        g_glyph_theme.input_bg       = 0x0011121Au;
        g_glyph_theme.desktop_top    = 0x001D1C30u;
        g_glyph_theme.desktop_bot    = 0x000B0B12u;
        g_glyph_theme.border         = 0x002A2D3Cu;
        g_glyph_theme.border_strong  = 0x003B3F52u;
        g_glyph_theme.text           = 0x00F4F7FFu;
        g_glyph_theme.text_dim       = 0x00BBC6DAu;
        g_glyph_theme.text_faint     = 0x009AA9C3u;
        g_glyph_theme.text_on_accent = 0x00FFFFFFu;
        /* Dark-tuned status hues (the prior fixed values). */
        g_glyph_theme.ok             = 0x0030C85Au;
        g_glyph_theme.warn           = 0x00E8B23Eu;
        g_glyph_theme.error          = 0x00FF5F57u;
    }
    g_glyph_theme.light = light ? 1 : 0;
}

/* Accent presets. base/hover/active are 0x00RRGGBB. */
static const struct {
    const char *name;
    uint32_t base, hover, active;
} s_accents[] = {
    { "blue",   0x004A90E8u, 0x005E9FF0u, 0x003A7BCCu },
    { "indigo", 0x006366F1u, 0x007C7FF5u, 0x004F52D6u },
    { "purple", 0x009B59E0u, 0x00AE72ECu, 0x007E42C4u },
    { "pink",   0x00E0529Bu, 0x00EC6FB0u, 0x00C43F82u },
    { "red",    0x00E0524Au, 0x00EC6E66u, 0x00C43F38u },
    { "orange", 0x00E08A3Au, 0x00ECA15Eu, 0x00C4722Au },
    { "green",  0x0033C06Au, 0x004FD083u, 0x0028A055u },
    { "teal",   0x002BB5C0u, 0x004FCAD4u, 0x002196A0u },
};

static int s_naccent = (int)(sizeof(s_accents) / sizeof(s_accents[0]));

static int user_config_path(char *out, size_t outsz);

int
glyph_theme_accent_count(void)
{
    return s_naccent;
}

const char *
glyph_theme_accent_name(int i)
{
    return (i >= 0 && i < s_naccent) ? s_accents[i].name : "";
}

uint32_t
glyph_theme_accent_color(int i)
{
    return (i >= 0 && i < s_naccent) ? s_accents[i].base : 0;
}

int
glyph_theme_current_accent(void)
{
    for (int i = 0; i < s_naccent; i++)
        if (g_glyph_theme.accent == s_accents[i].base)
            return i;
    return -1;
}

void
glyph_theme_set_accent(int i)
{
    if (i < 0 || i >= s_naccent)
        return;
    g_glyph_theme.accent        = s_accents[i].base;
    g_glyph_theme.accent_hover  = s_accents[i].hover;
    g_glyph_theme.accent_active = s_accents[i].active;
}

int  glyph_theme_animations(void)        { return g_glyph_theme.animations; }
void glyph_theme_set_animations(int on)  { g_glyph_theme.animations = on ? 1 : 0; }
int  glyph_theme_clock24(void)           { return g_glyph_theme.clock_24h; }
const char *glyph_theme_clock_format(void)
{
    if (g_glyph_theme.clock_date) {
        if (g_glyph_theme.clock_seconds)
            return glyph_theme_clock24() ? "%a, %b %d    %H:%M:%S" : "%a, %b %d    %I:%M:%S %p";
        return glyph_theme_clock24() ? "%a, %b %d    %H:%M" : "%a, %b %d    %I:%M %p";
    }
    if (g_glyph_theme.clock_seconds)
        return glyph_theme_clock24() ? "%H:%M:%S" : "%I:%M:%S %p";
    return glyph_theme_clock24() ? "%H:%M" : "%I:%M %p";
}
void glyph_theme_set_clock24(int on)     { g_glyph_theme.clock_24h = on ? 1 : 0; }
int  glyph_theme_natural_scroll(void)    { return g_glyph_theme.natural_scroll; }
void glyph_theme_set_natural_scroll(int on) { g_glyph_theme.natural_scroll = on ? 1 : 0; }
int  glyph_theme_tz_offset(void)         { return g_glyph_theme.tz_offset_min; }
void glyph_theme_set_tz_offset(int m)    { g_glyph_theme.tz_offset_min = m; }
int  glyph_theme_light(void)             { return g_glyph_theme.light; }
void glyph_theme_set_light(int on)       { apply_palette(on ? 1 : 0); }
int  glyph_theme_pointer_speed(void)     { return g_glyph_theme.pointer_speed; }
void glyph_theme_set_pointer_speed(int p){ g_glyph_theme.pointer_speed = p; }
int  glyph_theme_wallpaper(void)         { return g_glyph_theme.wallpaper; }
void glyph_theme_set_wallpaper(int i)    { if (i >= 0 && i < s_nwalls) g_glyph_theme.wallpaper = i; }
int  glyph_theme_wallpaper_count(void)   { return s_nwalls; }
const char *glyph_theme_wallpaper_name(int i) { return (i >= 0 && i < s_nwalls) ? s_walls[i] : ""; }
const char *glyph_theme_wallpaper_path(int i, int light)
{
    if (i == 0) return light ? "/usr/share/dawn.png" : "/usr/share/wallpaper.png";
    if (i == 4) return "/usr/share/ridge.png";
    return NULL;
}

void glyph_theme_gradient(int i, int light, uint32_t *top, uint32_t *bottom)
{
    *top = light ? 0xd6e2f2 : 0x1d1c30;
    *bottom = light ? 0xbccee6 : 0x0b0b12;
    if (i == 1) {
        *top = *bottom = light ? 0xe6e9f0 : 0x0d0e14;
    } else if (i == 2) {
        *top = light ? 0xc4d6ec : 0x344566;
        *bottom = light ? 0x839dbf : 0x0c1120;
    } else if (i == 3) {
        uint32_t accent = THEME_ACCENT;
        uint32_t rb = (*top & 0xff00ff)*160 + (accent & 0xff00ff)*96;
        uint32_t g = (*top & 0xff00)*160 + (accent & 0xff00)*96;
        *top = ((rb >> 8) & 0xff00ff) | ((g >> 8) & 0xff00);
    }
}
int  glyph_theme_night_light(void)       { return g_glyph_theme.night_light; }
void glyph_theme_set_night_light(int on) { g_glyph_theme.night_light = on ? 1 : 0; }
int  glyph_theme_ntp_auto(void)          { return g_glyph_theme.ntp_auto; }
void glyph_theme_set_ntp_auto(int on)    { g_glyph_theme.ntp_auto = on ? 1 : 0; }
int  glyph_theme_term_scheme(void)       { return g_glyph_theme.term_scheme; }
void glyph_theme_set_term_scheme(int i)  { if (i >= 0) g_glyph_theme.term_scheme = i; }
int  glyph_theme_term_font_px(void)      { return g_glyph_theme.term_font_px; }
void glyph_theme_set_term_font_px(int px){ if (px >= 8 && px <= 40) g_glyph_theme.term_font_px = px; }
int  glyph_theme_term_cursor(void)       { return g_glyph_theme.term_cursor; }
void glyph_theme_set_term_cursor(int s)  { if (s >= 0 && s <= 2) g_glyph_theme.term_cursor = s; }
int  glyph_theme_term_blink(void)        { return g_glyph_theme.term_blink; }
void glyph_theme_set_term_blink(int on)  { g_glyph_theme.term_blink = on ? 1 : 0; }
int  glyph_theme_term_scrollback(void)   { return g_glyph_theme.term_scrollback; }
void glyph_theme_set_term_scrollback(int l) { if (l >= 100 && l <= 100000) g_glyph_theme.term_scrollback = l; }

/* Find `key` at the start of any line in buf; return the value pointer (just
 * past key) or NULL. Line-anchored so "light=" won't match in "night_light=". */
static const char *
find_key(const char *buf, const char *key)
{
    size_t klen = strlen(key);
    const char *p = buf;
    while (p && *p) {
        if (strncmp(p, key, klen) == 0)
            return p + klen;
        const char *nl = strchr(p, '\n');
        p = nl ? nl + 1 : NULL;
    }
    return NULL;
}

/* Parse `<key>=on|off` (also 1/0/true/yes); updates *v if the key is present. */
static void
parse_bool_key(const char *buf, const char *key, int *v)
{
    const char *p = find_key(buf, key);
    if (!p)
        return;
    int on = (*p == '1' || *p == 'o' || *p == 'O' || *p == 't' || *p == 'y');
    if ((p[0] == 'o' || p[0] == 'O') && (p[1] == 'f' || p[1] == 'F'))
        on = 0;            /* "off" starts 'o' like "on" — 2nd char decides */
    *v = on ? 1 : 0;
}

/* Parse `<key>=<signed int>`; updates *v if the key is present. */
static void
parse_int_key(const char *buf, const char *key, int *v)
{
    const char *p = find_key(buf, key);
    if (!p)
        return;
    int sign = 1;
    if (*p == '-') { sign = -1; p++; }
    else if (*p == '+') p++;
    if (*p < '0' || *p > '9')
        return;
    int n = 0;
    while (*p >= '0' && *p <= '9') {
        int digit = *p++ - '0';
        if (n > (INT_MAX - digit) / 10) return;
        n = n * 10 + digit;
    }
    if (*p && *p != '\r' && *p != '\n') return;
    *v = sign * n;
}

static void bounded(const char *buf, const char *key, int *field, int min, int max)
{
    int n = *field;
    parse_int_key(buf,key,&n);
    if (n >= min && n <= max) *field = n;
}

/* Apply all runtime-pref keys found in `buf` to the live theme. */
static void
apply_prefs(const char *buf)
{
    parse_bool_key(buf, "animations=",     &g_glyph_theme.animations);
    parse_bool_key(buf, "clock24=",        &g_glyph_theme.clock_24h);
    parse_bool_key(buf, "natural_scroll=", &g_glyph_theme.natural_scroll);
    bounded(buf, "tz_offset=", &g_glyph_theme.tz_offset_min, -720, 840);
    parse_bool_key(buf, "light=",          &g_glyph_theme.light);
    bounded(buf, "pointer_speed=", &g_glyph_theme.pointer_speed, 50, 400);
    bounded(buf, "wallpaper=", &g_glyph_theme.wallpaper, 0, s_nwalls-1);
    const char *picture = find_key(buf,"picture=");
    if (picture) {
        size_t n = strcspn(picture,"\r\n");
        if (n < sizeof(g_glyph_theme.picture) && (!n || *picture == '/')) {
            memcpy(g_glyph_theme.picture,picture,n);
            g_glyph_theme.picture[n] = 0;
        }
    }
    bounded(buf,"media_volume=",&g_glyph_theme.media_volume,0,100);
    bounded(buf, "glass=", &g_glyph_theme.glass, GLYPH_SOLID, GLYPH_CLEARER);
    bounded(buf, "double_click_ms=", &g_glyph_theme.double_click_ms, 200, 800);
    parse_bool_key(buf, "dock_lift=", &g_glyph_theme.dock_lift);
    parse_bool_key(buf, "clock_date=", &g_glyph_theme.clock_date);
    parse_bool_key(buf, "clock_seconds=", &g_glyph_theme.clock_seconds);
    parse_bool_key(buf, "wifi_banners=", &g_glyph_theme.wifi_banners);
    parse_bool_key(buf, "notification_badge=", &g_glyph_theme.notification_badge);
    parse_bool_key(buf, "night_light=",    &g_glyph_theme.night_light);
    parse_bool_key(buf, "ntp=",            &g_glyph_theme.ntp_auto);
    bounded(buf, "term_scheme=", &g_glyph_theme.term_scheme, 0, 255);
    bounded(buf, "term_font=", &g_glyph_theme.term_font_px, 8, 40);
    bounded(buf, "term_cursor=", &g_glyph_theme.term_cursor, 0, 2);
    parse_bool_key(buf, "term_blink=",     &g_glyph_theme.term_blink);
    bounded(buf, "term_scrollback=", &g_glyph_theme.term_scrollback, 100, 100000);
    apply_palette(g_glyph_theme.light);    /* keep palette in sync with mode */
}

/* Aegis can stop a read at the destination's next page boundary. Never
 * apply a truncated key or let the stack layout decide which keys load. */
enum { CONFIG_SIZE = 1024 };
static int read_config(const char *path, char buf[CONFIG_SIZE])
{
    int fd = open(path,O_RDONLY);
    if (fd < 0) return 0;
    size_t used = 0;
    while (used < CONFIG_SIZE) {
        ssize_t n = read(fd,buf+used,CONFIG_SIZE-used);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) { used = 0; break; }
        if (!n) break;
        used += n;
    }
    close(fd);
    if (!used || used == CONFIG_SIZE) return 0;
    buf[used] = 0;
    return 1;
}

/* Re-read runtime preferences without changing the accent. */
void
glyph_theme_reload_prefs(void)
{
    char up[256];
    int have_user = user_config_path(up, sizeof(up));
    const char *paths[2] = { "/etc/aegis/theme.conf", up };
    for (int i = 0; i < 1 + have_user; i++) {
        char buf[CONFIG_SIZE];
        if (read_config(paths[i],buf)) apply_prefs(buf);
    }
}

static int
accent_index_by_name(const char *name)
{
    for (int i = 0; i < s_naccent; i++)
        if (strcmp(name, s_accents[i].name) == 0)
            return i;
    return -1;
}

/* Apply `accent=<name>` and `animations=on|off` from a config file.
 * Returns 1 if anything was applied. */
static int
load_config_file(const char *path)
{
    char buf[CONFIG_SIZE];
    if (!read_config(path,buf)) return 0;

    int applied = 0;

    const char *p = find_key(buf, "accent=");
    if (p) {
        char name[32];
        int k = 0;
        while (*p && *p != '\n' && *p != '\r' && *p != ' ' &&
               k < (int)sizeof(name) - 1)
            name[k++] = *p++;
        name[k] = '\0';
        int idx = accent_index_by_name(name);
        if (idx >= 0) {
            glyph_theme_set_accent(idx);
            applied = 1;
        }
    }

    /* Any runtime-pref key present → apply them (apply_prefs only touches the
     * fields whose keys appear, and re-syncs the palette to `light`). */
    if (strchr(buf, '=')) {
        apply_prefs(buf);
        applied = 1;
    }

    return applied;
}

static int
user_config_path(char *out, size_t outsz)
{
    const char *home = getenv("HOME");
    if (!home || *home != '/') return 0;
    return (size_t)snprintf(out, outsz, "%s/.config/aegis/theme.conf", home) < outsz;
}

int
glyph_theme_load(void)
{
    int applied = 0;
    /* System default first, then per-user override (user wins). */
    applied |= load_config_file("/etc/aegis/theme.conf");
    char up[256];
    if (user_config_path(up, sizeof(up))) applied |= load_config_file(up);
    return applied;
}

/* The Video audio thread and Tunes child do not own the UI theme. */
int glyph_media_volume(void)
{
    int level = 100;
    char path[256], buf[CONFIG_SIZE];
    if (user_config_path(path,sizeof(path)) && read_config(path,buf))
        bounded(buf,"media_volume=",&level,0,100);
    return level;
}

int
glyph_theme_save(void)
{
    char path[256];
    if (!user_config_path(path, sizeof(path))) return 0;
    const char *home = getenv("HOME");
    char dir[256];
    snprintf(dir, sizeof(dir), "%s/.config", home);
    if (mkdir(dir, 0755) && errno != EEXIST) return 0;
    snprintf(dir, sizeof(dir), "%s/.config/aegis", home);
    if (mkdir(dir, 0755) && errno != EEXIST) return 0;
    int idx = glyph_theme_current_accent();
    if (idx < 0)
        idx = 0;
    if (strpbrk(g_glyph_theme.picture,"\r\n")) return 0;
    char line[CONFIG_SIZE];
    int len = snprintf(line, sizeof(line),
                       "accent=%s\nanimations=%s\nclock24=%s\n"
                       "natural_scroll=%s\ntz_offset=%d\nlight=%s\n"
                       "pointer_speed=%d\nwallpaper=%d\nnight_light=%s\nntp=%s\n"
                       "term_scheme=%d\nterm_font=%d\nterm_cursor=%d\n"
                       "term_blink=%s\nterm_scrollback=%d\n"
                       "glass=%d\ndock_lift=%d\nclock_date=%d\nclock_seconds=%d\n"
                       "wifi_banners=%d\nnotification_badge=%d\ndouble_click_ms=%d\n"
                       "media_volume=%d\npicture=%s\n",
                       s_accents[idx].name,
                       g_glyph_theme.animations ? "on" : "off",
                       g_glyph_theme.clock_24h ? "on" : "off",
                       g_glyph_theme.natural_scroll ? "on" : "off",
                       g_glyph_theme.tz_offset_min,
                       g_glyph_theme.light ? "on" : "off",
                       g_glyph_theme.pointer_speed,
                       g_glyph_theme.wallpaper,
                       g_glyph_theme.night_light ? "on" : "off",
                       g_glyph_theme.ntp_auto ? "on" : "off",
                       g_glyph_theme.term_scheme,
                       g_glyph_theme.term_font_px,
                       g_glyph_theme.term_cursor,
                       g_glyph_theme.term_blink ? "on" : "off",
                       g_glyph_theme.term_scrollback, g_glyph_theme.glass, g_glyph_theme.dock_lift,
                       g_glyph_theme.clock_date, g_glyph_theme.clock_seconds,
                       g_glyph_theme.wifi_banners, g_glyph_theme.notification_badge,
                       g_glyph_theme.double_click_ms,g_glyph_theme.media_volume,g_glyph_theme.picture);
    if (len < 0 || (size_t)len >= sizeof(line)) return 0;
    char tmp[272];
    snprintf(tmp, sizeof(tmp), "%s.XXXXXX", path);
    int fd = mkstemp(tmp);
    if (fd < 0) return 0;
    int written = 0;
    while (written < len) {
        ssize_t n = write(fd, line + written, (size_t)(len - written));
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        written += (int)n;
    }
    int ok = written == len && !fsync(fd);
    if (close(fd) || !ok || rename(tmp,path)) {
        unlink(tmp);
        return 0;
    }
    return 1;
}
