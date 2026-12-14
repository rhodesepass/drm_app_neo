#include "overlay/pass_theme.h"
#include <src/misc/lv_math.h>
#include <stdlib.h>

#define PAPER   0xfff9f9ecu
#define VINYL   0xff111217u
#define RUBBER  0xff272932u
#define STEEL   0xff9b9eabu
#define LIME    0xffc4ff3du
#define VERMILION 0xffff642eu
#define EMBER   0xffb0482bu
#define OXIDE   0xff853629u
#define WHITE   0xffffffffu

static int sine(int angle, int amplitude){
    return lv_trigo_sin(angle) * amplitude / LV_TRIGO_SIN_MAX;
}

static uint32_t ink_on(uint32_t bg){
    int luma = ((bg >> 16) & 255) * 3 + ((bg >> 8) & 255) * 6 + (bg & 255);
    return luma > 1350 ? VINYL : WHITE;
}

static void sticker(fbdraw_fb_t *fb, int x, int y, int w, int h, int slope, uint32_t color){
    for(int i = 0; i < S(h); ++i){
        int dx = S(slope) * (S(h)-i) / S(h);
        fbdraw_rect_t row = {S(x)+dx, S(y)+i, S(w), 1};
        fbdraw_fill_rect(fb, &row, color);
    }
}

static void play_triangle(fbdraw_fb_t *fb, int x, int y, uint32_t color){
    for(int i = 0; i < 13; ++i)
        theme_box(fb,x,y+i,12-abs(i-6)*2,1,color);
}

static void spindle(fbdraw_fb_t *fb, int x, int y, int angle, uint32_t accent){
    theme_disc(fb,x,y,16,VINYL);
    theme_ring(fb,x,y,14,1,STEEL);
    theme_disc(fb,x,y,10,PAPER);
    theme_disc(fb,x,y,5,VINYL);
    for(int i = 0; i < 6; ++i){
        int a = angle + 60*i;
        theme_disc(fb,x+sine(a+90,8),y+sine(a,8),2,i ? VINYL : VERMILION);
    }
    theme_line(fb,x+sine(angle+90,12),y+sine(angle,12),
               x+sine(angle+90,15),y+sine(angle,15),2,accent);
}

static void tape_window(fbdraw_fb_t *fb, int x, int y, int t, uint32_t tint){
    theme_box(fb,x,y,93,38,VINYL);
    theme_box(fb,x+28,y+11,35,15,RUBBER);
    for(int j = 0; j < 5; ++j) theme_box(fb,x+34+j*6,y+12,1,5,STEEL);
    theme_box(fb,x+34,y+21,24,2,STEEL);
    theme_box(fb,x+48+sine(t%8000*360/8000,6),y+18,3,7,VERMILION);
    spindle(fb,x+19,y+19,30+t%6000*360/6000,tint);
    spindle(fb,x+74,y+19,90+t%4000*360/4000,tint);
}

static void tape_art(pass_card_t *card, const olopinfo_params_t *params){
    const pass_profile_t *p = params->profile;
    fbdraw_fb_t *fb = &card->art;
    uint32_t tint = card->accent;
    uint32_t ink = ink_on(tint);

    sticker(fb,7,18,167,26,8,VINYL);
    sticker(fb,5,15,69,26,8,tint);
    play_triangle(fb,18,21,ink);
    theme_text(fb,33,22,37,14,"PLAY",ink,THEME_LEFT);
    theme_text(fb,85,24,74,12,p->code[0] ? p->code : "SP  /  01",PAPER,THEME_LEFT);
    theme_disc(fb,166,29,4,VERMILION);
    card->has_logo = theme_image(fb,params,PASS_LOGO,241,12,109,38);
    if(!card->has_logo){
        for(int i = 0; i < 5; ++i)
            sticker(fb,300+9*i,22,5,14,5,i == 4 ? VERMILION : PAPER);
    }

    sticker(fb,10,475,169,24,8,VINYL);
    theme_box(fb,23,483,5,7,VERMILION);
    theme_text(fb,34,480,136,13,p->group[0] ? p->group : "VIDEO ARCHIVE",PAPER,THEME_LEFT);
    sticker(fb,200,477,138,21,7,VERMILION);
    theme_text(fb,211,482,120,12,p->role[0] ? p->role : "SIDE  A",VINYL,THEME_CENTER);

    theme_box(fb,9,496,342,125,VINYL);
    theme_box(fb,15,501,331,58,RUBBER);
    sticker(fb,1,499,228,57,18,VERMILION);
    sticker(fb,-2,496,226,56,18,tint);
    theme_text(fb,26,p->alias[0] ? 501 : 509,187,32,p->name,ink,THEME_LEFT);
    if(p->alias[0])
        theme_text(fb,26,535,187,13,p->alias,ink,THEME_LEFT);
    sticker(fb,218,497,4,54,18,VINYL);
    sticker(fb,225,497,3,54,18,VINYL);

    tape_window(fb,247,505,0,tint);
    for(int i = 0; i < 5; ++i)
        sticker(fb,258+14*i,548,10,5,2,i < p->rating ? tint : STEEL);

    if(p->tag[0]){
        sticker(fb,16,565,95,16,5,PAPER);
        theme_text(fb,24,568,81,12,p->tag,VINYL,THEME_CENTER);
    }
    int start = p->tag[0] ? 122 : 19;
    theme_box(fb,start,571,332-start,3,STEEL);
    theme_box(fb,start,571,46,3,VERMILION);
    theme_box(fb,start+46,569,4,7,tint);
    bool icon = theme_image(fb,params,PASS_ICON,304,580,35,35);
    int w = icon ? 279 : 316;
    theme_text(fb,19,586,w,14,p->quote,PAPER,THEME_LEFT);
    theme_text(fb,19,605,w,11,p->detail,STEEL,THEME_LEFT);
    theme_box(fb,11,621,336,4,PAPER);
    theme_box(fb,11,621,145,4,tint);
    for(int j = 0; j < 8; ++j) sticker(fb,281+j*8,621,4,4,2,VINYL);
    sticker(fb,346,621,8,4,2,VERMILION);
}

// 回卷从冻结帧上下合拢，再将残留的一道亮线收进画面中央。
static void tape_off(theme_frame_t *f, fbdraw_fb_t *fb){
    int shut = theme_ease(theme_phase(f->exit_ms,25,300));
    if(!shut) return;
    int cut = theme_scale(88,shut);
    theme_box(fb,0,0,360,cut,0);
    theme_box(fb,0,176-cut,360,cut,0);
    int half = theme_scale(177,THEME_ONE-theme_ease(theme_phase(f->exit_ms,290,490)));
    if(half > 0){
        theme_box(fb,180-half,cut,2*half,1,PAPER);
        theme_box(fb,180-half,175-cut,2*half,1,f->card->accent);
    }
}

static void tape_frame(theme_frame_t *f){
    int t = f->ms;
    int eject = theme_ease(theme_phase(f->exit_ms,0,265));
    uint32_t tint = f->card->accent;
    if(f->prev_ms < 760 || f->exit_ms >= 0){
        fbdraw_fb_t *top = theme_region(f,0,0,360,56);
        int a = theme_ease(theme_phase(t,0,410));
        int b = theme_ease(theme_phase(t,270,745));
        theme_reveal(f,0,0,192,56,theme_scale(192,a-eject-THEME_ONE),0);
        theme_reveal(f,228,0,132,56,theme_scale(132,THEME_ONE-b+eject),0);
        if(!eject && t > 410 && t < 720 && (t / 80) % 2)
            theme_disc(top,166,29,4,VINYL);
        theme_present(f);
    }
    if(t < 260) return;
    fbdraw_fb_t *fb = theme_region(f,0,464,360,176);
    int tag = theme_ease(theme_phase(t,260,800));
    int role = theme_ease(theme_phase(t,450,930));
    theme_reveal(f,0,0,194,32,theme_scale(194,tag-THEME_ONE),0);
    theme_reveal(f,194,0,166,32,theme_scale(166,THEME_ONE-role),0);

    int body = theme_ease(theme_phase(t,590,1300));
    int shift = theme_scale(360,body-THEME_ONE);
    for(int i = 0; i < 8; ++i){
        int jitter = 0;
        if(t > 820 && t < 1270 && (i+t/43)%4 == 1)
            jitter = (i & 1) ? -13 : 9;
        theme_reveal(f,0,32+i*8,360,8,shift+jitter,0);
        if(jitter) theme_box(fb,360+shift-17*i,33+i*8,22,2,i & 1 ? tint : VERMILION);
    }
    if(t >= 1300 && t < 2920){
        int spin = theme_ease(theme_phase(t,1300,2920));
        spindle(fb,266,60,30+theme_scale(720,spin),tint);
        spindle(fb,321,60,90+theme_scale(1080,spin),tint);
    }
    int track = theme_ease(theme_phase(t,1030,1710));
    int edge = theme_scale(360,track);
    theme_reveal(f,0,96,edge,21,0,0);
    if(track && track < THEME_ONE) theme_box(fb,edge,96,4,21,tint);
    int words = theme_ease(theme_phase(t,1380,2180));
    int detail = theme_ease(theme_phase(t,1600,2490));
    int tail = theme_ease(theme_phase(t,1880,2660));
    theme_reveal(f,0,117,theme_scale(360,words),20,0,0);
    theme_reveal(f,0,137,theme_scale(360,detail),20,0,0);
    theme_reveal(f,0,157,360,19,theme_scale(360,THEME_ONE-tail),0);
    if(t >= 2080 && t < 3000){
        int x = theme_scale(388,theme_phase(t,2080,3000))-28;
        sticker(fb,x,157,18,4,2,WHITE);
    }
    tape_off(f,fb);
    theme_present(f);
}

static void tape_idle(theme_frame_t *f){
    int t = f->idle_ms;
    fbdraw_fb_t *lamp = theme_region(f,161,24,11,11);
    theme_reveal(f,0,0,11,11,0,0);
    int level = sine(90+t%2400*360/2400,100);
    if(level < 45) theme_disc(lamp,5,5,4,level < -65 ? OXIDE : EMBER);
    theme_present(f);

    fbdraw_fb_t *deck = theme_region(f,247,505,93,38);
    tape_window(deck,0,0,t,f->card->accent);
    theme_present(f);
}

static const uint32_t tape_palette[] = {PAPER, VINYL, RUBBER, STEEL, LIME, VERMILION, EMBER, OXIDE};
const pass_design_t theme_zzz = {
    .accent = LIME,
    .colors = tape_palette, .color_count = sizeof(tape_palette)/sizeof(*tape_palette),
    .prepare = tape_art, .draw = tape_frame, .idle = tape_idle
};

#define AQUA    0xff7bf4f1u
#define MIST    0xffc1e3ebu
#define PEARL   0xffeffcfeu
#define ABYSS   0xff0a1f32u
#define WAKE    0xa84ad5e9u
#define RIPPLE  0x605cd5f0u
#define DEPTH   0x8c0a1f32u
#define SILVER  0xaac5e4efu

enum { TIDE_TOP = 148, TIDE_BOTTOM = 472, TIDE_AXIS = 512, TIDE_TEXT = 548 };

// 只在完成帧生成时为文字铺底。使用色阶间的有序抖动，避免 C8 的暗色横带。
static const uint32_t tide_palette[] = {
    0x00000000u, 0x200a1f32u, 0x400a1f32u, 0x600a1f32u,
    0x800a1f32u, 0xa00a1f32u, 0xc00a1f32u, 0xe00a1f32u,
    AQUA, MIST, PEARL, ABYSS, WAKE, RIPPLE, DEPTH, SILVER
};

static void tide_shade(fbdraw_fb_t *fb, int start, int height, bool rising){
    for(int y = 0; y < S(height); ++y){
        int row = S(start) + y;
        int dist = rising ? y : S(height)-y;
        int shade = theme_scale(7*64,theme_ease(theme_phase(dist,0,S(height))));
        for(int x = 0; x < S(360); ++x){
            int slot = shade/64 + (fbdraw_bayer8[row&7][x&7] < shade%64);
            fbdraw_write_px(fb,x,row,tide_palette[slot]);
        }
    }
}

static void tide_dial(fbdraw_fb_t *fb, const olopinfo_params_t *params, uint32_t accent){
    int cx = 301, cy = 57;
    theme_disc(fb,cx,cy,32,DEPTH);
    theme_ring(fb,cx,cy,33,1,SILVER);
    theme_ring(fb,cx,cy,24,1,RIPPLE);
    for(int i = 0; i < 36; ++i){
        int a = i*10+5;
        int x = cx+sine(a+90,37), y = cy+sine(a,37);
        if(i%6 == 0){
            theme_line(fb,x,y,cx+sine(a+90,41),cy+sine(a,41),1,accent);
        }else theme_box(fb,x,y,1,1,MIST);
    }
    if(!theme_image(fb,params,PASS_ICON,cx-16,cy-16,32,32)){
        for(int i=-6; i<=6; ++i){
            int height = 3 + abs(sine(90+32*i,14-abs(i)));
            theme_box(fb,cx+i*3,cy-height,1,height*2+1,i%3 ? accent : WHITE);
        }
    }
}

// 各条声波共享一个包络。以物理像素为步长取相位，让 720 档的波峰保留细线。
static void tide_wave(fbdraw_fb_t *fb, int axis, uint32_t accent, int spin, int spread){
    if(!spread) return;
    int radius = theme_scale(S(158),spread);
    int last = 0, echo = 0;
    for(int dx = -radius; dx <= radius; ++dx){
        int u = abs(dx);
        int center = LV_MAX(0,S(56)-u);
        int side = LV_MAX(0,S(32)-abs(u-S(81)));
        int envelope = S(2) + center/2 + side/3;
        int angle = dx*7/UI_SCALE + spin;
        int y = sine(angle,envelope) + sine(angle*2 + 60,envelope/5);
        int e = sine(dx*5/UI_SCALE-spin+165,envelope*2/3);
        int x = S(180)+dx;
        if(dx == -radius){
            last = y;
            echo = e;
        }
        if(dx%S(4) == 0){
            int h = envelope/2 + abs(y)/3;
            fbdraw_rect_t bar = {x,S(axis)-h,1,h*2+1};
            fbdraw_fill_rect(fb,&bar,RIPPLE);
        }
        fbdraw_rect_t reflected = {x,S(axis)+LV_MIN(e,echo),1,abs(e-echo)+1};
        fbdraw_rect_t trace = {x,S(axis)+LV_MIN(y,last),1,abs(y-last)+S(1)};
        fbdraw_fill_rect(fb,&reflected,WAKE);
        fbdraw_fill_rect(fb,&trace,abs(y) > S(12) ? PEARL : accent);
        last = y;
        echo = e;
    }
    int r = radius / UI_SCALE;
    int size = spread == THEME_ONE ? 2 : 5;
    theme_star(fb,180-r,axis,size,PEARL);
    theme_star(fb,180+r,axis,size,PEARL);
}

static void tide_art(pass_card_t *card, const olopinfo_params_t *params){
    fbdraw_fb_t *fb = &card->art;
    const pass_profile_t *p = params->profile;
    uint32_t accent = card->accent;
    tide_shade(fb,0,TIDE_TOP,false);
    tide_shade(fb,TIDE_TEXT,640-TIDE_TEXT,true);
    theme_star(fb,23,23,5,accent);
    theme_box(fb,34,23,21,1,accent);
    theme_text(fb,62,16,179,12,p->code[0] ? p->code : "RESONANCE",MIST,THEME_LEFT);
    theme_text(fb,19,36,222,32,p->name,PEARL,THEME_LEFT);
    theme_text(fb,21,76,219,14,p->alias,accent,THEME_LEFT);
    theme_text(fb,21,99,217,12,p->group,MIST,THEME_LEFT);
    tide_dial(fb,params,accent);
    theme_text(fb,255,103,92,12,p->tag,PEARL,THEME_CENTER);
    theme_box(fb,22,124,315,1,SILVER);
    theme_box(fb,22,124,36,1,accent);
    theme_star(fb,260,124,4,PEARL);

    tide_wave(fb,TIDE_AXIS,accent,0,THEME_ONE);
    theme_text(fb,18,553,324,16,p->quote,PEARL,THEME_CENTER);
    theme_box(fb,21,587,2,37,accent);
    card->has_logo = theme_image(fb,params,PASS_LOGO,254,584,84,43);
    int width = card->has_logo ? 206 : 302;
    int marks = 12*p->rating;
    for(int i = 0; i < p->rating; ++i)
        theme_star(fb,36+i*12,595,4,accent);
    theme_text(fb,32+marks,588,width-marks,13,p->role,PEARL,THEME_LEFT);
    theme_text(fb,32,609,width,11,p->detail,MIST,THEME_LEFT);
}

static void tide_frame(theme_frame_t *f){
    int t = f->ms;
    int close = theme_ease(theme_phase(f->exit_ms,0,465));
    uint32_t accent = f->card->accent;
    if(f->prev_ms < 1760 || f->exit_ms >= 0){
        fbdraw_fb_t *top = theme_region(f,0,0,360,TIDE_TOP);
        int sweep = theme_ease(theme_phase(t,200,1720));
        int edge = theme_scale(250,sweep);
        int iris = theme_ease(theme_phase(t,0,910));
        int open = theme_scale(110,iris);
        // 用相反的波前展开姓名和谐振盘。首尾位移归零，收尾时避免留下细缝。
        int swell = theme_scale(15,THEME_ONE-abs(2*sweep-THEME_ONE));
        int crest = theme_scale(11,THEME_ONE-abs(2*iris-THEME_ONE));
        for(int y = 0; y < TIDE_TOP; ++y){
            int left = edge + sine((y-124)*3,swell);
            int right = open - sine((y-124)*3,crest);
            theme_reveal(f,0,y,left,1,0,0);
            theme_reveal(f,360-right,y,right,1,0,0);
        }
        if(edge > 0 && sweep < THEME_ONE) theme_star(top,edge,124,5,PEARL);
        int pulse = theme_phase(t,180,1620);
        if(pulse && pulse < THEME_ONE){
            int angle = theme_scale(540,pulse);
            int r = theme_scale(7,THEME_ONE-pulse);
            theme_star(top,301+sine(angle+90,33),57+sine(angle,33),r,PEARL);
        }
        int cut = theme_scale(360,close);
        theme_box(top,0,0,cut,TIDE_TOP,0);
        if(cut && cut < 354) theme_star(top,cut,124,5,accent);
        theme_present(f);
    }
    if(t < 630) return;
    fbdraw_fb_t *bottom = theme_region(f,0,TIDE_BOTTOM,360,640-TIDE_BOTTOM);
    int spread = theme_ease(theme_phase(t,630,2150));
    int recede = theme_phase(f->exit_ms,70,495);
    int spin = theme_scale(675,THEME_ONE-theme_ease(theme_phase(t,630,3000)));
    tide_wave(bottom,TIDE_AXIS-TIDE_BOTTOM,accent,spin,theme_scale(spread,THEME_ONE-recede));

    int reveal = theme_ease(theme_phase(t,1210,2280));
    int half = theme_scale(180,theme_scale(reveal,THEME_ONE-close));
    int y = TIDE_TEXT-TIDE_BOTTOM;
    theme_reveal(f,180-half,y,2*half,580-TIDE_TEXT,0,0);
    int depth = theme_ease(theme_phase(t,1600,2790));
    int slide = theme_scale(60,THEME_ONE-depth+close);
    theme_reveal(f,0,580-TIDE_BOTTOM,360,60,0,slide);
    theme_present(f);
}

static void tide_idle(theme_frame_t *f){
    int t = f->idle_ms;
    int phase = t%8000*360/8000;
    // 波形带只有透明底，直接重画两道谐波；表盘则须保留包内图标。
    fbdraw_fb_t *wave = theme_region(f,0,TIDE_BOTTOM,360,TIDE_TEXT-TIDE_BOTTOM);
    tide_wave(wave,TIDE_AXIS-TIDE_BOTTOM,f->card->accent,-phase,THEME_ONE);
    theme_present(f);

    fbdraw_fb_t *dial = theme_region(f,263,19,77,77);
    theme_reveal(f,0,0,77,77,0,0);
    int turn = t%10000*360/10000;
    int size = sine(turn/2,4);
    if(size){
        for(int i = 1; i <= size*4; ++i)
            theme_box(dial,38+sine(turn+90-i,33),38+sine(turn-i,33),1,1,f->card->accent);
        theme_star(dial,38+sine(turn+90,33),38+sine(turn,33),size,PEARL);
    }
    theme_present(f);
}

const pass_design_t theme_wuwa = {
    .accent = AQUA,
    .colors = tide_palette, .color_count = sizeof(tide_palette)/sizeof(*tide_palette),
    .prepare = tide_art, .draw = tide_frame, .idle = tide_idle
};
