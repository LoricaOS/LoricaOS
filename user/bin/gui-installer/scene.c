/* The Far Shore. Both prints depict the same landscape. Scale and shade
 * once, then interpolate them only as verified installation work advances. */
#include "scene.h"
#include <image_load.h>
#include <icons.h>
#include <stdio.h>
#include <stdlib.h>

static surface_t prints[2];
static glyph_rect_t music_area;

static uint32_t mix(uint32_t a, uint32_t b, unsigned w)
{
    unsigned v = 256 - w;
    return ((((a & 0xff00ff)*v + (b & 0xff00ff)*w) >> 8) & 0xff00ff) |
           ((((a & 0x00ff00)*v + (b & 0x00ff00)*w) >> 8) & 0x00ff00);
}

void scene_init(surface_t *screen)
{
    int w = screen->w, h = screen->h;
    for (int day = 0; day < 2; ++day) {
        surface_t *s = &prints[day];
        *s = (surface_t){ malloc((size_t)w * h * 4), w, h, w };
        if (!s->buf) continue;
        glyph_pixbuf_t pic;
        if (glyph_pixbuf_load_file(glyph_theme_wallpaper_path(0, day), &pic)) {
            draw_gradient_v(s, 0,0,w,h,day ? 0x769fe0 : 0x343862,day ? 0x494f8d : 0x0c1132);
        } else {
            /* Keep the sun at 69% of the width even on a 4:3 display. */
            int dw = w, dh = (int64_t)pic.h * w / pic.w;
            if (dh < h) { dh = h; dw = (int64_t)pic.w * h / pic.h; }
            draw_blit_scaled(s, (w-dw)*69/100, (h-dh)/2, dw,dh, pic.px,pic.w,pic.h);
            glyph_pixbuf_free(&pic);
        }
        for (int y = 0; y < h; y++) {
            uint32_t *row = s->buf + y*w;
            int edge = abs(2*y-h)*128/h - 84;
            for (int x = 0; x < w; x++) {
                int shade = 222 - x*321/w;
                if (shade < 0) shade = 0;
                if (edge > 0) shade += edge*(240-shade)/80;
                row[x] = mix(row[x],0x09112f,shade);
            }
        }
    }
}

void scene_free(void)
{
    free(prints[0].buf);
    free(prints[1].buf);
}

void scene_paint(surface_t *s, int percent, int music)
{
    const uint32_t *a = prints[0].buf, *b = prints[1].buf;
    if (!a || !b || percent == 0 || percent == 100) {
        const uint32_t *src = a && (percent == 0 || !b) ? a : b;
        if (src) draw_blit(s,0,0,src,s->w,s->h);
        else draw_fill_rect(s,0,0,s->w,s->h,0x131b37);
    } else {
        unsigned weight = percent*256/100;
        for (int y = 0; y < s->h; y++) {
            uint32_t *row = s->buf + y*s->pitch;
            for (int x = 0; x < s->w; x++) row[x] = mix(*a++,*b++,weight);
        }
    }
    glyph_ui_t header = {0};
    glyph_ui_begin(&header,s,s->w*800/s->h);
    int width = header.width;
    glyph_icon_draw(s,"LoricaOS","LoricaOS",glyph_px(&header,48),glyph_px(&header,36),
                    glyph_px(&header,36));
    glyph_ui_heading(&header,(glyph_rect_t){96,32,234,44},24,GLYPH_LEFT,
                     "LoricaOS Setup",0xffffff);
    glyph_rect_t r = {width-257,31,211,46};
    music_area = glyph_pixels(&header,r);
    draw_blend_rounded_rect(s,music_area.x,music_area.y,music_area.w,music_area.h,
                            glyph_px(&header,23),0x0d1533,178);
    glyph_ui_symbol(&header,(glyph_rect_t){r.x+16,r.y+12,22,22},GLYPH_SPEAKER,0xffdbb4);
    glyph_ui_text(&header,(glyph_rect_t){r.x+47,r.y+3,151,40},18,GLYPH_CENTER,
                  music == -2 ? "Music paused" : music < 0 ? "Audio unavailable" :
                  music ? "Mute music" : "Resume music",0xffffff);
    glyph_ui_text(&header,(glyph_rect_t){49,723,380,45},18,GLYPH_LEFT,
                  "The Far Shore    /    Alpenglow",0xdce3ff);
}

int scene_music_hit(int x, int y)
{
    return x >= music_area.x && x < music_area.x + music_area.w &&
           y >= music_area.y && y < music_area.y + music_area.h;
}

static void title(glyph_ui_t *u, const char *caption, const char *first, const char *second)
{
    int x = u->width/12, y = u->height/2 - 180;
    int w = u->width/2;
    glyph_ui_box(u,(glyph_rect_t){x+2,y+14,33,2},1,0xffdbb4);
    glyph_ui_heading(u,(glyph_rect_t){x+48,y,w-48,30},18,GLYPH_LEFT,caption,0xffdbb4);
    int pt = w < 550 ? 72 : 92;
    glyph_ui_text(u,(glyph_rect_t){x,y+44,w,96},pt,GLYPH_LEFT,first,0xffffff);
    glyph_ui_heading(u,(glyph_rect_t){x,y+129,w,96},pt,GLYPH_LEFT,second,0xfff4e7);
}

void scene_welcome(glyph_ui_t *u, const char *version)
{
    title(u,version,"Welcome to","LoricaOS");
    glyph_ui_text(u,(glyph_rect_t){u->width/12,u->height/2+52,u->width/2,28},18,GLYPH_LEFT,
                  "You’ll need a disk you can erase.",0xe5e8ff);
}

void scene_install(glyph_ui_t *u, const char *step, int percent)
{
    title(u,"STRIDE","Installing","LoricaOS");
    int x = u->width/12, y = u->height/2+88, w = u->width*43/100;
    char pct[12];
    snprintf(pct,sizeof(pct),"%d%%",percent);
    glyph_ui_text(u,(glyph_rect_t){x,y,w-62,32},19,GLYPH_LEFT,step,0xffffff);
    glyph_rect_t tag = glyph_pixels(u,(glyph_rect_t){x+w-63,y-1,65,34});
    draw_blend_rounded_rect(u->surface,tag.x,tag.y,tag.w,tag.h,glyph_px(u,12),0x0d1533,165);
    glyph_ui_heading(u,(glyph_rect_t){x+w-63,y,65,32},19,GLYPH_CENTER,pct,0xffffff);
    glyph_ui_box(u,(glyph_rect_t){x,y+44,w,6},3,0x62688e);
    int fill = w*percent/100;
    if (fill) glyph_ui_box(u,(glyph_rect_t){x,y+44,fill,6},3,0xffdbb4);
    glyph_ui_text(u,(glyph_rect_t){x,y+70,w,28},17,GLYPH_LEFT,
                  "Keep this computer powered on until Setup finishes.",0xe5e8ff);
}

void scene_complete(glyph_ui_t *u, const char *disk, const char *size, int encrypted,
                    const char *login, int bios)
{
    title(u,"INSTALLATION COMPLETE","Welcome","home.");
    char line[120];
    snprintf(line,sizeof(line),"%s   /   %s   /   System and boot files verified",disk,size);
    int x = u->width/12, y = u->height/2 + 46, w = u->width/2;
    glyph_ui_text(u,(glyph_rect_t){x,y,w,27},18,GLYPH_LEFT,line,0xffffff);
    glyph_ui_text(u,(glyph_rect_t){x,y+28,w,27},18,GLYPH_LEFT,
                  bios ? "Remove the live media and boot this disk with UEFI or BIOS."
                       : "Remove the live media and boot this disk in UEFI mode.",0xffffff);
    if (encrypted) {
        y += 28;
        glyph_ui_text(u,(glyph_rect_t){x,y+28,w,27},17,GLYPH_LEFT,
                      "Unlock the disk with your original account password.",0xffe1bb);
    }
    snprintf(line,sizeof(line),"Sign in as %s",login);
    glyph_ui_text(u,(glyph_rect_t){x,y+56,w,27},18,GLYPH_LEFT,line,0xffffff);
}

void scene_buttons(glyph_ui_t *u, int back, int next, int done)
{
    int x = u->width/12, y = u->height/2 + (done ? 173 : 97);
    u->colors.accent = 0xffdbb4;
    u->colors.on_accent = 0x191830;
    u->colors.raised = 0x293458;
    u->colors.ink = 0xffffff;
    u->colors.line = 0x687592;
    glyph_ui_button(u,back,(glyph_rect_t){x,y,116,47},GLYPH_NEUTRAL,0,
                    done ? "Close" : "Cancel",19,GLYPH_NONE);
    glyph_ui_button(u,next,(glyph_rect_t){x+134,y,168,47},GLYPH_PRIMARY,0,
                    done ? "Restart" : "Continue",19,done ? GLYPH_POWER : GLYPH_NEXT);
}
