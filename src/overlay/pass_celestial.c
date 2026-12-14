#include "overlay/pass_theme.h"

#include <math.h>
#include <stdlib.h>

#define WHITE       0xffffffffu
#define NIGHT       0xff18253eu
#define BLUE_INK    0xff344762u
#define PAPER       0xfffff0d0u
#define WATERMARK   0xfff1dfb7u
#define BRASS       0xffb58b46u
#define GOLD        0xffffcf76u
#define SILK        0xffffefb6u
#define TRAIL       0x92ffd996u
#define SHADE       0x90071228u

static int accelerate(int p){
    return theme_scale(p, p);
}

static fbdraw_fb_t *idle_patch(theme_frame_t *f, int x, int y, int w, int h){
    fbdraw_fb_t *fb = theme_region(f,x,y,w,h);
    theme_reveal(f,0,0,w,h,0,0);
    return fb;
}

static void diamond(fbdraw_fb_t *fb, int x, int y, int w, int h, uint32_t color){
    theme_line(fb,x-w,y,x,y-h,1,color);
    theme_line(fb,x,y-h,x+w,y,1,color);
    theme_line(fb,x+w,y,x,y+h,1,color);
    theme_line(fb,x,y+h,x-w,y,1,color);
}

static void caption(fbdraw_fb_t *fb, int x, int y, int w, int size, const char *s,
                    uint32_t color, int align){
    if(!*s) return;
    theme_text(fb,x+1,y+1,w,size,s,SHADE,align);
    theme_text(fb,x,y,w,size,s,color,align);
}

static const uint32_t ticket_colors[] = {
    NIGHT, BLUE_INK, PAPER, WATERMARK, BRASS, GOLD, SILK, TRAIL, SHADE
};

static int rail_y(int x){
    return 94 - x*x/1800;
}

static void night_route(pass_card_t *c, const olopinfo_params_t *p){
    fbdraw_fb_t *fb = &c->art;
    const pass_profile_t *info = p->profile;
    theme_box(fb,16,18,3,34,GOLD);
    caption(fb,27,16,196,10,"INTERSTELLAR   /   LINE",SILK,THEME_LEFT);
    caption(fb,27,30,201,16,info->group,WHITE,THEME_LEFT);
    theme_image(fb,p,PASS_LOGO,238,7,56,26);
    for(int x = 0; x < 360; x += 6){
        int y = rail_y(x), y2 = rail_y(x+6);
        theme_line(fb,x,y+2,x+6,y2+2,1,SHADE);
        theme_line(fb,x,y,x+6,y2,1,GOLD);
        theme_line(fb,x,y+8,x+6,y2+8,1,TRAIL);
        theme_line(fb,x,y+5,x+1,y+7,1,TRAIL);
    }
    static const int stops[] = {38,123,201,304};
    for(size_t i = 0; i < sizeof(stops)/sizeof(*stops); ++i){
        int x = stops[i], y = rail_y(x);
        int r = i == 2 ? 8 : 5;
        theme_disc(fb,x,y,r,NIGHT);
        theme_ring(fb,x,y,r,1,SILK);
        if(i == 2){
            diamond(fb,x,y,11,14,GOLD);
            theme_star(fb,x,y,6,c->accent);
        }else theme_disc(fb,x,y,2,c->accent);
    }
    theme_star(fb,92,71,3,SILK);
    theme_star(fb,315,63,4,SILK);
    theme_star(fb,150,107,2,WHITE);
}

enum { TICKET_Y = 460, TICKET_H = 180, SEAM = 263 };

static void ticket_art(pass_card_t *c, const olopinfo_params_t *p){
    const pass_profile_t *info = p->profile;
    fbdraw_fb_t *fb = &c->art;
    night_route(c,p);
    for(int y = 481; y < 624; ++y){
        int bevel = LV_MAX(0,abs(y-552)-65);
        theme_box(fb,12+bevel,y,SEAM-12-bevel,1,y < 506 ? GOLD : PAPER);
        theme_box(fb,SEAM,y,85-bevel,1,NIGHT);
    }
    theme_box(fb,18,506,2,102,BRASS);
    theme_box(fb,18,608,18,1,BRASS);
    theme_box(fb,18,615,232,2,BRASS);
    theme_box(fb,18,615,42,2,NIGHT);
    theme_box(fb,23,489,4,8,NIGHT);
    theme_text(fb,32,487,131,12,"BOARDING PASS",NIGHT,THEME_LEFT);
    theme_text(fb,164,487,83,12,info->role,NIGHT,THEME_RIGHT);

    // 票面底纹与文字共用一次离屏合成，撕票时只移动已经排版的两片。
    theme_ring(fb,210,553,40,1,WATERMARK);
    theme_ring(fb,210,553,35,1,WATERMARK);
    for(int i = 0; i < 24; ++i){
        double a = i * 0.2617993878;
        int r = i%3 ? 32 : 26;
        theme_line(fb,210+cos(a)*r,553+sin(a)*r,210+cos(a)*36,553+sin(a)*36,1,WATERMARK);
    }
    diamond(fb,210,553,20,31,WATERMARK);
    diamond(fb,210,553,31,20,WATERMARK);
    theme_text(fb,28,info->alias[0] ? 512 : 520,216,28,info->name,NIGHT,THEME_LEFT);
    theme_text(fb,29,547,info->rating ? 143 : 215,14,info->alias,BLUE_INK,THEME_LEFT);
    for(int i = 0; i < info->rating; ++i) theme_star(fb,239-i*13,554,5,BRASS);
    theme_box(fb,29,570,216,1,BRASS);
    theme_text(fb,29,info->detail[0] ? 577 : 585,217,14,info->quote,NIGHT,THEME_LEFT);
    theme_text(fb,29,597,217,10,info->detail,BLUE_INK,THEME_LEFT);

    theme_text(fb,270,490,70,12,info->code,SILK,THEME_CENTER);
    theme_ring(fb,305,533,23,1,BRASS);
    if(!theme_image(fb,p,PASS_ICON,289,517,32,32)){
        theme_ring(fb,305,533,17,1,GOLD);
        theme_line(fb,281,544,329,522,1,c->accent);
        theme_star(fb,305,533,11,SILK);
        theme_disc(fb,323,525,3,c->accent);
    }
    theme_text(fb,270,562,70,12,info->tag,WHITE,THEME_CENTER);
    for(int i = 0; i < 16; ++i)
        theme_box(fb,274+i*4,586,1+(i*i+i*7+1)%3,21-i%4, i%5 ? SILK : GOLD);
    theme_box(fb,274,612,62,1,c->accent);

    for(int y = 492; y < 613; y += 6) theme_box(fb,SEAM-1,y,2,3,BRASS);
    theme_disc(fb,SEAM,481,6,0);
    theme_disc(fb,SEAM,623,6,0);
    theme_disc(fb,12,552,7,0);
    theme_disc(fb,347,552,7,0);
}

static void ticket_draw(theme_frame_t *f){
    int t = f->ms, exit = f->exit_ms;
    if(f->prev_ms < 1210 || exit >= 0){
        fbdraw_fb_t *fb = theme_region(f,0,0,360,116);
        int track = theme_phase(t,0,1210);
        int x = theme_scale(408,track);
        int dy = -theme_scale(116,accelerate(theme_phase(exit,0,380)));
        theme_reveal(f,0,0,LV_MIN(360,x),116,0,dy);
        if(track && track < THEME_ONE){
            for(int i = 4; i > 0; --i){
                int tail = x-i*11;
                if(tail >= 0) theme_line(fb,tail,rail_y(tail)+dy,tail+10,rail_y(tail+10)+dy,
                                         1+(4-i),i > 2 ? GOLD : SILK);
            }
            theme_star(fb,x,rail_y(x)+dy,8,WHITE);
        }
        theme_present(f);
    }
    if(t < 470) return;
    fbdraw_fb_t *fb = theme_region(f,0,TICKET_Y,360,TICKET_H);
    int main_in = theme_ease(theme_phase(t,470,1460));
    int stub_in = theme_ease(theme_phase(t,1080,1900));
    int tear = theme_phase(exit,0,180);
    int main_out = accelerate(theme_phase(exit,130,500));
    int stub_out = accelerate(theme_phase(exit,45,395));
    int x1 = -theme_scale(SEAM,THEME_ONE-main_in) - theme_scale(SEAM,main_out) - theme_scale(5,tear);
    int x2 = theme_scale(36,THEME_ONE-stub_in) + theme_scale(98,stub_out) + theme_scale(8,tear);
    int y2 = theme_scale(167,THEME_ONE-stub_in) - theme_scale(32,stub_out);
    theme_reveal(f,0,0,SEAM,TICKET_H,x1,theme_scale(21,main_out));
    theme_reveal(f,SEAM,0,360-SEAM,TICKET_H,x2,y2);
    if(tear && tear < THEME_ONE && stub_in == THEME_ONE){
        int cut = theme_scale(132,tear);
        for(int i = 0; i < 4; ++i){
            int y = 26+cut-i*10;
            if(y >= 26) theme_box(fb,SEAM+x1-i,y,4+i*2,2,GOLD);
        }
        theme_star(fb,SEAM,26+cut,5,WHITE);
    }
    int punch = theme_phase(t,1890,2340);
    if(punch && punch < THEME_ONE && exit <= 0){
        int y = 27 + theme_scale(130,punch);
        theme_disc(fb,SEAM,y,5,NIGHT);
        theme_ring(fb,SEAM,y,5,1,f->card->accent);
        theme_star(fb,SEAM,y,4,WHITE);
    }
    int glint = theme_phase(t,2130,3000);
    if(glint && glint < THEME_ONE && exit <= 0){
        int x = 16 + theme_scale(324,glint);
        int size = theme_scale(9,THEME_ONE-abs(2*glint-THEME_ONE));
        theme_star(fb,x,155,size,WHITE);
        if(x > SEAM) theme_star(fb,305,50,size,GOLD);
    }
    theme_present(f);
}

static void ticket_idle(theme_frame_t *f){
    int ms = f->idle_ms % 8000;
    int head = theme_scale(420,theme_phase(ms,0,6100)) - 10;
    // 分段贴合弧线的包围盒，避免为一个光点反复拷贝整条横幅。
    for(int x = 0; x < 360; x += 90){
        int top = rail_y(x+90)-9;
        fbdraw_fb_t *fb = idle_patch(f,x,top,90,rail_y(x)+10-top);
        if(head >= x-7 && head <= x+125){
            for(int k = 4; k > 0; --k){
                int tail = head-8*k;
                theme_line(fb,tail-x,rail_y(tail)-top,tail+8-x,rail_y(tail+8)-top,
                           k == 1 ? 2 : 1,k > 2 ? TRAIL : f->card->accent);
            }
            theme_disc(fb,head-x,rail_y(head)-top,3,f->card->accent);
            theme_star(fb,head-x,rail_y(head)-top,7,WHITE);
        }
        theme_present(f);
    }
    fbdraw_fb_t *fb = idle_patch(f,271,607,68,12);
    int q = theme_phase(ms,5700,8000);
    int r = theme_scale(5,THEME_ONE-abs(2*q-THEME_ONE));
    if(r) theme_star(fb,3+theme_scale(61,q),5,r,WHITE);
    theme_present(f);
}

const pass_design_t theme_starrail = {
    .accent = 0xff83dbeau,
    .colors = ticket_colors, .color_count = sizeof(ticket_colors)/sizeof(*ticket_colors),
    .prepare = ticket_art, .draw = ticket_draw, .idle = ticket_idle,
};

#define LEAF       0xff93e5dbu
#define BRONZE     0xffbc985eu
#define MOON       0xfffff7ddu
#define LATTICE    0xbaffdd90u
#define ABYSS      0xff112838u
#define LIGHT      0xffe8ffefu

static const uint32_t wind_colors[] = {
    LEAF, BRONZE, MOON, LATTICE, ABYSS, LIGHT, GOLD, SILK, SHADE,
    0x10092032u, 0x20092032u, 0x30092032u, 0x40092032u,
    0x50092032u, 0x60092032u, 0x70092032u, 0x80092032u,
    0x90092032u, 0xa0092032u, 0xb0092032u, 0xc0092032u,
    0xd0092032u, 0xe0092032u, 0xf0092032u
};

static void crystal(fbdraw_fb_t *fb, int cx, int cy, int radius, uint32_t accent){
    int height = radius*3/2;
    for(int y = -height; y <= height; ++y){
        int w = (height-abs(y))*radius/height;
        theme_box(fb,cx-w,cy+y,w+1,1,y < 0 ? LIGHT : accent);
        theme_box(fb,cx+1,cy+y,w,1,y < 0 ? accent : ABYSS);
    }
    diamond(fb,cx,cy,radius+2,height+2,SILK);
}

static const struct { int x,y; } constellation[] = {
    {212,79},{240,39},{264,59},{308,15},{299,69},{338,85}
};

static void wind_sky(pass_card_t *c, const olopinfo_params_t *p){
    fbdraw_fb_t *fb = &c->art;
    const pass_profile_t *info = p->profile;
    theme_line(fb,36,0,36,100,1,LATTICE);
    theme_disc(fb,36,14,2,SILK);
    diamond(fb,36,48,22,29,BRONZE);
    diamond(fb,36,48,26,21,SILK);
    theme_disc(fb,36,48,18,ABYSS);
    theme_ring(fb,36,48,18,1,c->accent);
    crystal(fb,36,48,8,c->accent);
    theme_star(fb,36,90,5,GOLD);
    caption(fb,71,18,130,16,info->group,MOON,THEME_LEFT);
    caption(fb,71,41,130,12,info->role,SILK,THEME_LEFT);
    caption(fb,71,59,130,12,info->tag,WHITE,THEME_LEFT);
    theme_image(fb,p,PASS_LOGO,71,81,92,34);

    for(int i = 1; i < 6; ++i)
        theme_line(fb,constellation[i-1].x,constellation[i-1].y,
                   constellation[i].x,constellation[i].y,1,LATTICE);
    theme_line(fb,264,59,299,69,1,LATTICE);
    for(int i = 0; i < 6; ++i){
        int x = constellation[i].x, y = constellation[i].y;
        if(i == 2 || i == 4) diamond(fb,x,y,8,11,c->accent);
        theme_star(fb,x,y,i%2 ? 5 : 7,SILK);
        theme_disc(fb,x,y,1,WHITE);
    }
    theme_star(fb,282,16,2,MOON);
    theme_star(fb,337,47,3,LEAF);
    theme_star(fb,234,86,3,LEAF);
    theme_star(fb,300,90,2,SILK);
    caption(fb,220,101,122,10,info->code,SILK,THEME_RIGHT);
}

enum { WIND_Y = 460, WIND_H = 180 };

static void dusk(fbdraw_fb_t *fb){
    // C8 的相邻两级按屏幕坐标抖动，浅色背景上也能保住文字的反差。
    const uint32_t *ramp = wind_colors + sizeof(wind_colors)/sizeof(*wind_colors) - 15;
    for(int y = 0; y < S(WIND_H); ++y){
        int density = theme_scale(15*64,theme_ease(theme_phase(y,0,S(135))));
        for(int x = 0; x < S(360); ++x){
            int level = density/64 + (fbdraw_bayer8[y&7][x&7] < density%64);
            if(level) fbdraw_write_px(fb,x,y+S(WIND_Y),ramp[level-1]);
        }
    }
}

static int vine_y(int distance){
    return 497 - (distance-64)*(distance-64)/480;
}

static void windswept_leaf(fbdraw_fb_t *fb, int x, int y, int side, int len, uint32_t color){
    for(int i = 0; i < len; ++i){
        int w = 1 + 7*(len-i)*i/(len*len/4);
        int rise = i*(2*len-i)/(2*len);
        theme_box(fb,x+i*side,y-rise-w/2,1,w,color);
        if(w >= 5) theme_box(fb,x+i*side,y-rise+1,1,1,ABYSS);
    }
}

static void filigree(pass_card_t *c){
    fbdraw_fb_t *fb = &c->art;
    for(int side=-1; side<=1; side+=2){
        for(int d = 20; d < 160; d += 5){
            int x = 180+side*d;
            int y = vine_y(d);
            theme_line(fb,x,y,x+side*5,vine_y(d+5),1,SILK);
            if(d < 145) theme_line(fb,x,y+3+(d-20)/14,x+side*5,vine_y(d+5)+3+(d-15)/14,1,LATTICE);
        }
        for(int i = 0; i < 3; ++i){
            int d = 35+i*20;
            windswept_leaf(fb,180+side*d,vine_y(d)-1,side,23-i*3,i == 1 ? SILK : c->accent);
        }
        diamond(fb,180+side*116,vine_y(116),7,5,BRONZE);
        theme_star(fb,180+side*116,vine_y(116),3,WHITE);
        theme_star(fb,180+side*160,vine_y(160),5,SILK);
        theme_line(fb,180+side*160,vine_y(160)+5,180+side*160,531,1,LATTICE);
        diamond(fb,180+side*160,535,3,6,c->accent);
        theme_line(fb,180+side*50,576,180+side*115,576,1,LATTICE);
        diamond(fb,180+side*122,576,6,3,SILK);
        windswept_leaf(fb,180+side*129,576,side,17,c->accent);
    }
    theme_disc(fb,180,486,23,ABYSS);
    theme_ring(fb,180,486,23,1,GOLD);
    theme_ring(fb,180,486,19,1,c->accent);
    theme_star(fb,180,464,4,MOON);
}

static void wind_art(pass_card_t *c, const olopinfo_params_t *p){
    fbdraw_fb_t *fb = &c->art;
    const pass_profile_t *info = p->profile;
    wind_sky(c,p);
    dusk(fb);
    filigree(c);
    if(!theme_image(fb,p,PASS_ICON,167,473,26,26)){
        diamond(fb,180,486,14,14,c->accent);
        theme_star(fb,180,486,15,MOON);
        theme_line(fb,169,486,191,486,1,SILK);
        theme_disc(fb,180,486,3,ABYSS);
        theme_disc(fb,180,486,2,c->accent);
    }
    caption(fb,37,info->alias[0] ? 516 : 524,286,28,info->name,MOON,THEME_CENTER);
    caption(fb,37,549,286,14,info->alias,SILK,THEME_CENTER);
    if(info->rating){
        for(int i=0; i<info->rating; i++)
            theme_star(fb,180 + (2*i+1-info->rating)*9,576,6,GOLD);
    }else{
        diamond(fb,180,576,24,4,LATTICE);
        theme_star(fb,180,576,5,c->accent);
    }
    caption(fb,15,info->detail[0] ? 590 : 598,330,14,info->quote,WHITE,THEME_CENTER);
    caption(fb,15,612,330,12,info->detail,LIGHT,THEME_CENTER);
}

static void wind_draw(theme_frame_t *f){
    int t = f->ms, exit = f->exit_ms;
    if(f->prev_ms < 1390 || exit >= 0){
        fbdraw_fb_t *fb = theme_region(f,0,0,360,120);
        int drop = theme_ease(theme_phase(t,60,790));
        int fly = accelerate(theme_phase(exit,70,460));
        int y = -theme_scale(120,THEME_ONE-drop+fly);
        theme_reveal(f,0,0,205,120,0,y);
        int sweep = theme_phase(t,160,1260);
        int wipe = theme_phase(exit,0,390);
        int span = theme_scale(155,theme_scale(sweep,THEME_ONE-wipe));
        theme_reveal(f,205,0,span,120,0,0);
        for(int i = 0; i < 6; ++i){
            int x = constellation[i].x;
            int radius = 11-abs(205+span-x);
            if(radius > 0 && x < 205+span) theme_star(fb,x,constellation[i].y,radius,WHITE);
        }
        theme_present(f);
    }
    if(t < 570) return;
    fbdraw_fb_t *fb = theme_region(f,0,WIND_Y,360,WIND_H);
    // 顶部装饰和下方渐变连续共用一条边界，避免退场时在文字上沿露出横切线。
    int half = 0;
    for(int y = 0; y < WIND_H; ++y){
        int delay = LV_MAX(0,y-35)*9;
        int open = theme_ease(theme_phase(t,570+delay,1580+delay));
        int close = accelerate(theme_phase(exit,100-y/2,500-y));
        int w = theme_scale(180,theme_scale(open,THEME_ONE-close));
        if(!y) half = w;
        theme_reveal(f,180-w,y,w*2,1,0,0);
        if(w > 0 && w < 165 && y >= 52 && y%13 == 0){
            theme_star(fb,180-w,y,2,SILK);
            theme_star(fb,180+w,y,2,SILK);
        }
    }
    if(half > 8 && half < 164){
        for(int s=-1; s<=1; s+=2){
            int y = vine_y(half) - WIND_Y;
            theme_star(fb,180+s*half,y,7,WHITE);
            theme_star(fb,180+s*(half+10),y-7,2,f->card->accent);
        }
    }
    int glint = theme_phase(t,2240,3000);
    if(glint && glint < THEME_ONE && exit <= 0){
        int x = 40+theme_scale(280,glint);
        int size = theme_scale(9,THEME_ONE-abs(glint*2-THEME_ONE));
        theme_star(fb,x,116,size,WHITE);
        theme_star(fb,x-15,111,size/3,f->card->accent);
    }
    theme_present(f);
}

static void wind_idle(theme_frame_t *f){
    fbdraw_fb_t *fb = idle_patch(f,204,4,144,94);
    int ms = f->idle_ms % 6000;
    if(ms > 0 && ms < 5400){
        int i = ms/1080;
        int q = theme_phase(ms%1080,0,1080);
        int x0 = constellation[i].x-204, y0 = constellation[i].y-4;
        int dx = constellation[i+1].x-204-x0, dy = constellation[i+1].y-4-y0;
        int x = x0+theme_scale(dx,q), y = y0+theme_scale(dy,q);
        int tail = LV_MAX(0,q-260);
        int r = theme_scale(8,theme_phase(LV_MIN(ms,5400-ms),0,330));
        if(r > 0){
            theme_line(fb,x0+theme_scale(dx,tail),y0+theme_scale(dy,tail),x,y,1,f->card->accent);
            theme_star(fb,x,y,r,WHITE);
        }
    }
    theme_present(f);

    // 仅让左上方的晶体反光，底部由素材包提供的图标保持原样。
    fb = idle_patch(f,20,27,33,43);
    int shine = f->idle_ms % 4000;
    int q = theme_phase(shine,400,3600);
    int r = theme_scale(7,THEME_ONE-abs(2*q-THEME_ONE));
    if(r){
        int x = 16+theme_scale(8,THEME_ONE-abs(2*q-THEME_ONE));
        int y = 9+theme_scale(24,q);
        theme_star(fb,x,y,r,WHITE);
        theme_star(fb,32-x,42-y,r/2,GOLD);
    }
    theme_present(f);
}

const pass_design_t theme_genshin = {
    .accent = LEAF,
    .colors = wind_colors, .color_count = sizeof(wind_colors)/sizeof(*wind_colors),
    .prepare = wind_art, .draw = wind_draw, .idle = wind_idle,
};
