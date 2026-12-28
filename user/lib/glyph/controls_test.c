#include "controls.h"
#include "font.h"
#include "lumen_proto.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static double linear(unsigned c)
{
    double s = (c & 255) / 255.;
    return s <= .04045 ? s / 12.92 : pow((s + .055) / 1.055, 2.4);
}

static double luminance(uint32_t c)
{
    return .2126 * linear(c >> 16) + .7152 * linear(c >> 8) + .0722 * linear(c);
}

static double ratio(uint32_t a, uint32_t b)
{
    double x = luminance(a) + .05, y = luminance(b) + .05;
    return x > y ? x/y : y/x;
}

static void contrast(uint32_t a, uint32_t b)
{
    assert(ratio(a,b) >= 4.5);
}

static uint32_t adverse_backdrop(uint32_t fill, int light)
{
    unsigned t = glyph_transmission(fill);
    return (fill & 0xffffff) + ((light ? 0 : 255)*t >> 8)*0x10101;
}

static void check_labels(void)
{
    glyph_theme_t before = g_glyph_theme;
    glyph_ui_t ui = {0};
    uint32_t pixel;
    surface_t s = {&pixel,1,1,1};
    /* Negative control: the prior muted color fails over a white backdrop
     * showing through a dark Clearer rail. */
    assert(ratio(0xd0d4e5,0x616570) < 4.5);
    for (int light = 0; light <= 1; ++light) {
        glyph_theme_set_light(light);
        for (int mode = GLYPH_SOLID; mode <= GLYPH_CLEARER; ++mode) {
            g_glyph_theme.glass = mode;
            glyph_ui_begin_glass(&ui,&s,1);
            glyph_colors_t p = ui.colors;
            uint32_t fills[] = {p.canvas, p.rail, p.raised, p.recessed};
            for (size_t i = 0; i < sizeof(fills)/sizeof(*fills); ++i) {
                uint32_t worst = adverse_backdrop(fills[i],light);
                contrast(p.ink,worst);
                contrast(p.muted,worst);
            }
        }
    }
    g_glyph_theme = before;
}

static void check_buttons(void)
{
    glyph_theme_t before = g_glyph_theme;
    uint32_t pixels[120*48] = {0};
    surface_t s = {pixels,120,48,120};
    glyph_ui_t ui = {0};
    glyph_rect_t r = {4,4,112,40};
    for (int light = 0; light <= 1; ++light) {
        glyph_theme_set_light(light);
        for (int mode = GLYPH_SOLID; mode <= GLYPH_CLEARER; ++mode) {
            g_glyph_theme.glass = mode;
            for (int accent = 0; accent < glyph_theme_accent_count(); ++accent) {
                glyph_theme_set_accent(accent);
                uint32_t bg[3];
                for (int state = 0; state < 3; ++state) {
                    glyph_ui_begin_glass(&ui,&s,120);
                    ui.hover = state != 0;
                    ui.pressed = state == 2;
                    glyph_ui_button(&ui,1,r,GLYPH_TINTED,0,"Today",17,GLYPH_NONE);
                    bg[state] = pixels[24*s.pitch+10];
                    contrast(adverse_backdrop(bg[state],light),ui.colors.accent);
                }
                assert(bg[0] != bg[1] && bg[1] != bg[2] && bg[0] != bg[2]);
            }
            /* Disabling a pressed control cancels both activation paths. */
            glyph_ui_begin_glass(&ui,&s,120);
            ui.focus = ui.pressed = ui.hover = 1;
            glyph_ui_button(&ui,1,r,GLYPH_PRIMARY,GLYPH_DISABLED,"",17,GLYPH_CLOSE);
            assert(!ui.focus && !ui.hover && !ui.pressed && !ui.count);
            contrast(adverse_backdrop(pixels[24*s.pitch+10],light),pixels[24*s.pitch+60]);
            glyph_ui_begin_glass(&ui,&s,120);
            glyph_ui_button(&ui,1,r,GLYPH_PRIMARY,0,"",17,GLYPH_CLOSE);
            assert(!glyph_ui_pointer(&ui,60,24,LUMEN_MOUSE_UP,0));
        }
    }
    g_glyph_theme = before;
}

static void check_clipping(void)
{
    uint32_t full[128*40] = {0}, visible[80*24] = {0};
    surface_t a = {full,128,40,128}, b = {visible,80,24,80};
    glyph_ui_t ui = {0};
    glyph_ui_begin(&ui,&a,128);
    glyph_ui_text(&ui,(glyph_rect_t){0,0,128,40},17,GLYPH_CENTER,"Applications",ui.colors.ink);
    glyph_ui_begin(&ui,&b,80);
    glyph_ui_text(&ui,(glyph_rect_t){-24,-8,128,40},17,GLYPH_CENTER,"Applications",ui.colors.ink);
    for (int y = 0; y < b.h; ++y)
        assert(!memcmp(visible+y*b.pitch,full+(y+8)*a.pitch+24,b.w*sizeof(*visible)));

    memset(full,0,sizeof(full));
    glyph_ui_begin(&ui,&a,128);
    ui.focus = 1;
    glyph_ui_button(&ui,1,(glyph_rect_t){8,4,35,30},GLYPH_SEGMENT,0,"",16,GLYPH_GRID);
    glyph_ui_field(&ui,2,(glyph_rect_t){48,4,24,30},0,"","Filter",GLYPH_SEARCH);
    assert(full[18*a.pitch+8] == ui.colors.accent);
    for (int y = 0; y < a.h; ++y)
        for (int x = 0; x < a.w; ++x)
            if (x < 8 || (x >= 43 && x < 48) || x >= 72) assert(!full[y*a.pitch+x]);
}

static void check_glass(void)
{
    uint32_t pixels[48*48];
    surface_t s = {pixels,48,48,48};
    glyph_ui_t ui = {0};
    for (int light = 0; light <= 1; ++light) {
        glyph_theme_set_light(light);
        glyph_ui_begin_glass(&ui,&s,48);
        glyph_colors_t p = ui.colors;
        unsigned body = light ? 51 : 58;
        assert(glyph_transmission(p.canvas) == body);
        assert(glyph_transmission(p.rail) > body);
        assert(glyph_transmission(p.raised) == body/2);
        assert(glyph_transmission(p.tint) == body/4);
        assert(!glyph_transmission(p.ink) && !glyph_transmission(0xff804020));
        /* The adverse backdrop is black for light glass, white for dark. */
        uint32_t worst = (p.canvas & 0xffffff) + (light ? 0 : (body-1)*0x10101);
        contrast(p.ink,worst);
        contrast(p.muted,worst);
        draw_fill_rect(&s,0,0,48,48,p.canvas);
        uint32_t icon[] = {0,0x80ffffff,0xff123456};
        draw_blit_alpha_scaled(&s,0,0,3,1,icon,3,1);
        assert(pixels[0] == p.canvas && pixels[2] == 0x123456);
        assert(glyph_transmission(pixels[1]) == body/2);
        draw_blend_rect(&s,0,1,48,1,0,128);
        assert(glyph_transmission(pixels[48]) == body/2);
        draw_gradient_v(&s,0,2,48,3,p.canvas,p.raised);
        assert(pixels[96] == p.canvas && pixels[192] == p.raised);
        if (g_font_ui) {
            font_draw_text(&s,g_font_ui,30,6,8,"A",p.ink);
            int edges = 0;
            for (int i = 5*48; i < 48*48; ++i) {
                unsigned t = glyph_transmission(pixels[i]);
                edges += t > 0 && t < body;
            }
            assert(edges > 10);
        }
        draw_fill_rect(&s,0,0,48,48,C_PANEL_CLEAR);
        draw_rounded_rect(&s,0,0,48,48,12,p.canvas);
        assert(pixels[0] == C_PANEL_CLEAR && pixels[24] == p.canvas);
        int rim = 0;
        for (int i = 0; i < 48; ++i) rim += glyph_transmission(pixels[i]) > body;
        assert(rim > 0);
        glyph_ui_begin(&ui,&s,48);
        assert(!glyph_transmission(ui.colors.canvas));
    }
}

static void check_controls(int scale)
{
    int w = 400*scale/2, h = 240*scale/2;
    surface_t s = {calloc((w+8)*(h+2), sizeof(uint32_t)), w,h,w+8};
    assert(s.buf);
    uint32_t *guard = s.buf;
    s.buf += s.pitch + 4;
    glyph_ui_t ui = {0};
    for (int light = 0; light <= 1; ++light) {
        glyph_theme_set_light(light);
        for (int accent = 0; accent < glyph_theme_accent_count(); ++accent) {
            glyph_theme_set_accent(accent);
            glyph_ui_begin(&ui, &s, 400);
            glyph_colors_t p = ui.colors;
            contrast(p.ink, p.raised);
            contrast(p.muted, p.recessed);
            contrast(p.error, p.canvas);
            contrast(p.accent, p.canvas);
            for (int role = GLYPH_NEUTRAL; role <= GLYPH_SEGMENT; ++role) {
                for (int state = 0; state < 3; ++state) {
                    glyph_ui_begin(&ui, &s, 400);
                    ui.hover = state ? 1 : 0;
                    ui.pressed = state == 2;
                    glyph_ui_button(&ui, 1, (glyph_rect_t){12,12,140,40}, role, 0,
                                    "Action", GLYPH_BODY, GLYPH_NONE);
                    uint32_t bg = s.buf[glyph_px(&ui,32)*s.pitch + glyph_px(&ui,25)];
                    uint32_t fg = role == GLYPH_DANGER ? 0xffffff :
                        role == GLYPH_PRIMARY ? p.on_accent : role == GLYPH_TINTED ? p.accent :
                        role == GLYPH_SEGMENT ? p.muted : p.ink;
                    contrast(bg, fg);
                }
            }
        }
    }
    ui = (glyph_ui_t){0};
    glyph_ui_begin(&ui, &s, 400);
    glyph_ui_button(&ui, 10, (glyph_rect_t){8,8,96,36}, GLYPH_NEUTRAL, 0,
                    "A very long caption — watch the edge", 17, GLYPH_BACK);
    glyph_ui_button(&ui, 11, (glyph_rect_t){112,8,96,36}, GLYPH_PRIMARY,
                    GLYPH_DISABLED, "Disabled", 17, GLYPH_NONE);
    glyph_ui_field(&ui, 12, (glyph_rect_t){8,60,208,40}, GLYPH_INVALID,
                   "éééééééééééééééééééééééééééé", "", GLYPH_USER);
    glyph_ui_switch(&ui, 13, (glyph_rect_t){8,118,300,36}, "A switch", 1);
    glyph_ui_progress(&ui, (glyph_rect_t){8,180,384,8}, 200);
    assert(glyph_ui_cycle(&ui, 1) == 10 && glyph_ui_cycle(&ui, 1) == 12);
    assert(glyph_ui_cycle(&ui, -1) == 10 && glyph_ui_cycle(&ui, -1) == 13);
    assert(glyph_ui_hit(&ui, glyph_px(&ui,104), glyph_px(&ui,18)) == 0);
    assert(glyph_ui_hit(&ui, glyph_px(&ui,114), glyph_px(&ui,18)) == 0);
    int x = glyph_px(&ui,20), y = glyph_px(&ui,20);
    assert(!glyph_ui_pointer(&ui,x,y,LUMEN_MOUSE_DOWN,1));
    assert(!glyph_ui_pointer(&ui,x,0,LUMEN_MOUSE_UP,0));
    assert(!glyph_ui_pointer(&ui,x,y,LUMEN_MOUSE_DOWN,1));
    assert(glyph_ui_pointer(&ui,x,y,LUMEN_MOUSE_UP,0) == 10);
    for (int i = 0; i < s.pitch * (h+2); ++i) {
        int col = i % s.pitch;
        if (col < 4 || col >= w+4 || i < s.pitch || i >= (h+1)*s.pitch) assert(!guard[i]);
    }
    free(guard);
}

static void check_text(const char *font)
{
    g_font_ui = font_load(font);
    assert(g_font_ui);
    uint32_t normal[64*32] = {0}, bold[64*32] = {0};
    surface_t regular = {normal,64,32,64}, emphasis = {bold,64,32,64};
    font_draw_text(&regular,g_font_ui,20,-2,0,"Aa",0xffffff);
    font_draw_emphasis(&emphasis,g_font_ui,20,-2,0,"Aa",0xffffff);
    int heavier = 0;
    for (int i = 0; i < 64*32; ++i) {
        assert(bold[i] >= normal[i]);
        heavier += bold[i] > normal[i];
    }
    assert(heavier);
    const char *bad = "\xc0\x80\xed\xa0\x80\xf4\x90\x80\x80\xe2";
    while (*bad) assert(font_next(&bad) == 0xfffd);
    const char *valid = "éπ…😀";
    assert(font_next(&valid) == 0xe9 && font_next(&valid) == 0x3c0);
    assert(font_next(&valid) == 0x2026 && font_next(&valid) == 0x1f600 && !*valid);
    char buf[32];
    for (int size = 12; size <= 128; size += 4) {
        int w = glyph_label_width("…π5", size);
        assert(!strcmp(glyph_label_fit("123456789π5", size, w, 1, buf, sizeof(buf)), "…π5"));
        assert(glyph_label_width("×÷−…", size) > glyph_label_width("×", size));
        assert(glyph_label_width("😀", size) == glyph_label_width("�", size));
        uint32_t pixels[128*128] = {0};
        surface_t s = {pixels,128,128,128};
        font_draw_text(&s, g_font_ui, size, 0, 0, "…", 0xffffff);
        int drawn = 0;
        for (unsigned i = 0; i < 128*128; ++i) drawn |= pixels[i] != 0;
        assert(drawn);
    }
}

/* A visible '?' is not proof of coverage. */
static void check_glyph(font_t *face, int size, const char *text)
{
    uint32_t pixels[48*48] = {0}, missing[48*48] = {0};
    surface_t s = {pixels,48,48,48};
    int width = font_text_width(face, size, text);
    font_draw_text(&s, face, size, 8, 8, text, 0xffffff);
    s.buf = missing;
    font_draw_text(&s, face, size, 8, 8, "�", 0xffffff);
    assert(memcmp(pixels, missing, sizeof(pixels)) != 0);
    if (face == g_font_mono) assert(width == font_text_width(face, size, "M"));
    int ink = 0;
    for (int j = 0; j < 48*48; ++j) {
        if (!pixels[j]) continue;
        ink++;
        if (face == g_font_mono) {
            assert(j % 48 >= 8 && j % 48 < 8 + width);
            assert(j / 48 >= 8 && j / 48 < 8 + font_height(face, size));
        }
    }
    assert(ink > 0);
}

static void check_field(void)
{
    uint32_t a[144*44], b[144*44];
    surface_t s = {a,144,44,144};
    glyph_ui_t u = {.focus = 1};
    glyph_rect_t r = {4,4,136,36};
    for (int flags = 0; flags <= GLYPH_SECRET; flags += GLYPH_SECRET) {
        memset(a,0,sizeof(a));
        memset(b,0,sizeof(b));
        s.buf = a;
        glyph_ui_begin(&u,&s,144);
        glyph_ui_field(&u,1,r,flags,"Café — Åsa","",GLYPH_NONE);
        s.buf = b;
        glyph_ui_begin(&u,&s,144);
        glyph_ui_field(&u,1,r,flags,"Cafe\u0301 — A\u030Asa","",GLYPH_NONE);
        assert(!memcmp(a,b,sizeof(a)));
    }
    memset(b,0,sizeof(b));
    glyph_ui_begin(&u,&s,144);
    glyph_ui_field(&u,1,r,GLYPH_INVALID,"Café","",GLYPH_NONE);
    assert(b[1*s.pitch+72] == u.colors.accent);
    assert(b[4*s.pitch+72] == u.colors.error);
}

static void check_pair(void)
{
    assert(font_text_width(g_font_ui, 20, "WW") > font_text_width(g_font_ui, 20, "ii"));
    for (int size = 12; size <= 32; ++size) {
        int cell = font_text_width(g_font_mono, size, "M");
        assert(font_text_width(g_font_mono, size, "WiëÆ") == 4 * cell);
        check_glyph(g_font_ui, size, "π");
        check_glyph(g_font_ui, size, "✓");
        check_glyph(g_font_mono, size, "é");
        check_glyph(g_font_mono, size, "Æ");
        check_glyph(g_font_mono, size, "î");
    }
    puts("Glyph font pair: PASS (symbols, accents and fixed cells at 12–32 px)");
}

int main(int argc, char **argv)
{
    check_field();
    check_labels();
    check_buttons();
    check_clipping();
    check_glass();
    for (int scale = 2; scale <= 4; ++scale) check_controls(scale);
    if (argc > 1 && *argv[1]) {
        if (argc > 2 && *argv[2]) {
            g_font_mono = font_load(argv[2]);
            assert(g_font_mono);
        }
        check_text(argv[1]);
        check_field();
        if (g_font_mono) check_pair();
        check_buttons();
        check_clipping();
        check_glass();
        for (int scale = 2; scale <= 4; ++scale) check_controls(scale);
    }
    puts("Glyph controls: PASS (glass coverage, scaling, contrast, borders, focus, input)");
}
