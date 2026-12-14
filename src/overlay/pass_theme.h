#pragma once

#include "overlay/pass_cards.h"
#include "ui_metrics.h"

// 所有坐标均为 360×640 逻辑单位。prepare 生成静态完成帧，draw 只从该帧取样。
typedef struct {
    const pass_card_t *card;
    fbdraw_fb_t screen, part;
    int x, y;
    int ms, prev_ms, exit_ms;
    int idle_ms;
} theme_frame_t;

typedef struct pass_design {
    uint32_t accent;
    const uint32_t *colors;
    int color_count;
    size_t layer_bytes;
    void (*prepare)(pass_card_t *, const olopinfo_params_t *);
    void (*draw)(theme_frame_t *);
    void (*idle)(theme_frame_t *);
} pass_design_t;

extern const pass_design_t theme_bangdream, theme_manosaba;
extern const pass_design_t theme_starrail, theme_genshin;
extern const pass_design_t theme_zzz, theme_wuwa;
extern const pass_design_t theme_danganronpa;
const pass_design_t *pass_design_for(opinfo_type_t type);

enum { THEME_ONE = 1024 };
enum { THEME_LEFT, THEME_CENTER, THEME_RIGHT };
int theme_phase(int ms, int begin, int end);
int theme_ease(int p);
int theme_scale(int value, int p);

void theme_box(fbdraw_fb_t *fb, int x, int y, int w, int h, uint32_t color);
void theme_line(fbdraw_fb_t *fb, int x1, int y1, int x2, int y2, int width, uint32_t color);
void theme_disc(fbdraw_fb_t *fb, int cx, int cy, int radius, uint32_t color);
void theme_ring(fbdraw_fb_t *fb, int cx, int cy, int radius, int width, uint32_t color);
void theme_star(fbdraw_fb_t *fb, int cx, int cy, int radius, uint32_t color);
void theme_text(fbdraw_fb_t *fb, int x, int y, int w, int px, const char *text,
                uint32_t color, int align);
bool theme_image(fbdraw_fb_t *fb, const olopinfo_params_t *params, int which,
                 int x, int y, int w, int h);

// 区域不重叠，w*h <= 66000。reveal 的源坐标相对区域左上角，dx/dy 为偏移。
fbdraw_fb_t *theme_region(theme_frame_t *f, int x, int y, int w, int h);
void theme_reveal(theme_frame_t *f, int x, int y, int w, int h, int dx, int dy);
void theme_present(theme_frame_t *f);
