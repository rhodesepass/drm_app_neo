#include "overlay/pass_theme.h"
#include <src/misc/lv_math.h>
#include <stdlib.h>

#define WHITE 0xffffffffu
#define NIGHT 0xff181530u
#define VELVET 0xff302550u
#define LILAC 0xffddd5feu
#define AQUA 0xff73f3eeu
#define SHADE 0x60000000u
#define GROOVE 0xff614488u
#define IRIS 0xff936dccu

enum { BEAM_START = 8, BEAM_STEPS = 9 };

static const uint32_t stage_colors[] = {
    NIGHT, VELVET, LILAC, AQUA, SHADE, 0xe8181530u, GROOVE, IRIS,
    0x0aff72bcu, 0x14ff72bcu, 0x21ff72bcu, 0x2fff72bcu, 0x3fff72bcu,
    0x52ff72bcu, 0x68ff72bcu, 0x82ff72bcu, 0xa3ff72bcu,
    0x0a73f3eeu, 0x1473f3eeu, 0x2173f3eeu, 0x2f73f3eeu, 0x3f73f3eeu,
    0x5273f3eeu, 0x6873f3eeu, 0x8273f3eeu, 0xa373f3eeu,
};

static uint32_t contrasting_ink(uint32_t color){
    int light = 3*((color >> 16)&255) + 6*((color >> 8)&255) + (color&255);
    return light >= 1250 ? NIGHT : WHITE;
}

static int beat(int t, int period){
    return abs(lv_trigo_sin(t*360/period)) * THEME_ONE / 32768;
}

static int bar_rest(int i){
    return 2 + (i*19+i*i*7)%13;
}

static uint32_t bar_ink(int i, uint32_t accent){
    return i%9 < 3 ? AQUA : i%9 == 4 ? WHITE : accent;
}

static void waveform(fbdraw_fb_t *fb, int y, int t, int height, int pulse, uint32_t accent){
    for(int i = 0; i < 65; ++i){
        int dynamic = beat(t + 23*i, 496) + beat(t + 87*i, 780);
        int rest = bar_rest(i);
        int h = theme_scale(rest + theme_scale(dynamic/82-rest, pulse), height);
        int x = 18 + i*5;
        if(h > 0) theme_box(fb,x,y-h,3,h,bar_ink(i,accent));
        if(h > 6) theme_box(fb,x,y-h-3,3,1,WHITE);
    }
}

static void vinyl_gloss(fbdraw_fb_t *fb, int cx, int cy, int end, int span){
    for(int i = 0; i < span; ++i){
        int a = (end-i)%360;
        int x = lv_trigo_sin(a+90), y = lv_trigo_sin(a);
        uint32_t tone = i < 4 ? IRIS : i < 13 ? GROOVE : VELVET;
        for(int sign = -1; sign <= 1; sign += 2){
            theme_line(fb,cx+sign*34*x/32768,cy+sign*34*y/32768,
                        cx+sign*58*x/32768,cy+sign*58*y/32768,1,tone);
        }
    }
}

static void vinyl_surface(fbdraw_fb_t *fb, int cx, int cy, int angle){
    for(int r = 34; r < 59; r += 4) theme_ring(fb,cx,cy,r,1,VELVET);
    vinyl_gloss(fb,cx,cy,angle,24);
    theme_star(fb,cx-41,cy-30,6,AQUA);
    theme_star(fb,cx-33,cy-37,3,WHITE);
}

static void stage_art(pass_card_t *card, const olopinfo_params_t *opt){
    const pass_profile_t *p = opt->profile;
    fbdraw_fb_t *fb = &card->art;
    uint32_t color = card->accent, ink = contrasting_ink(color);
    for(int y = 0; y < 31; ++y){
        int x = 23-y/3;
        theme_box(fb,x,17+y,222,1,0xe8181530u);
        theme_box(fb,x,17+y,52,1,color);
        theme_box(fb,x+224,17+y,4,1,AQUA);
        theme_box(fb,x+230,17+y,2,1,WHITE);
    }
    theme_disc(fb,30,32,3,ink);
    theme_text(fb,39,25,31,13,"LIVE",ink,THEME_LEFT);
    theme_text(fb,79,25,149,14,p->group[0] ? p->group : "LIVE SESSION",WHITE,THEME_LEFT);
    if(!theme_image(fb,opt,PASS_LOGO,261,9,86,44)){
        for(int i = 0; i < 15; ++i){
            int h = 4+beat(i*90,960)/55;
            theme_box(fb,270+i*5,32-h/2,3,h,SHADE);
            theme_box(fb,269+i*5,31-h/2,3,h,i < 8 ? AQUA : color);
        }
    }

    waveform(fb,493,0,THEME_ONE,0,color);
    theme_disc(fb,77,562,62,SHADE);
    theme_disc(fb,74,559,62,NIGHT);
    theme_ring(fb,74,559,62,2,color);
    vinyl_surface(fb,74,559,156);
    theme_disc(fb,74,559,30,color);
    theme_ring(fb,74,559,27,1,ink);
    if(!theme_image(fb,opt,PASS_ICON,58,538,32,26)){
        theme_disc(fb,74,550,7,ink);
        theme_disc(fb,74,550,3,color);
    }
    theme_text(fb,52,564,44,10,p->code[0] ? p->code : "SIDE A",ink,THEME_CENTER);

    for(int y = 0; y < 128; ++y){
        int bevel = LV_MAX(0,y-113);
        theme_box(fb,145,499+y,203-bevel,1,SHADE);
        theme_box(fb,142,496+y,203-bevel,1,y < 77 ? NIGHT : VELVET);
        theme_box(fb,340-bevel,496+y,5,1,color);
    }
    for(int y = 0; y < 18; y++)
        theme_box(fb,142,496+y,89-y/2,1,color);
    theme_text(fb,148,498,73,12,p->tag[0] ? p->tag : "ARTIST",ink,THEME_LEFT);
    theme_text(fb,234,499,98,12,p->role,LILAC,THEME_RIGHT);
    theme_text(fb,151,p->alias[0] ? 518 : 528,182,32,p->name,WHITE,THEME_LEFT);
    theme_text(fb,152,553,179,12,p->alias,AQUA,THEME_LEFT);
    theme_text(fb,152,p->detail[0] ? 578 : 589,179,14,p->quote,WHITE,THEME_LEFT);
    theme_text(fb,152,p->quote[0] ? 600 : 589,p->rating ? 127 : 172,12,p->detail,LILAC,THEME_LEFT);
    for(int i = 0; i < p->rating; ++i) theme_star(fb,322-i*8,607,3,AQUA);
}

static void spotlights(theme_frame_t *f, fbdraw_fb_t *fb){
    int t = f->ms;
    int power = theme_scale(theme_phase(t,0,360),THEME_ONE-theme_phase(t,1370,2200));
    power = theme_scale(power,THEME_ONE-theme_phase(f->exit_ms,0,260));
    int length = theme_scale(96,power);
    if(!length) return;
    for(int i = 0; i < 4; ++i){
        int x = i*90+45;
        int tilt = lv_trigo_sin((t/4+96*i)%360) * 84 / 32768;
        const uint32_t *tones = &stage_colors[BEAM_START + (i%2)*BEAM_STEPS];
        for(int y = 0; y < length; ++y){
            int level = BEAM_STEPS-1-y*(BEAM_STEPS-1)/length;
            int mid = x + tilt*y/96, r = 3+y/4;
            theme_box(fb,mid-r,54+y,2*r,1,tones[level-1]);
            theme_box(fb,mid-r/2,54+y,r,1,tones[level]);
        }
        int glint = theme_scale(10,power);
        if(glint) theme_star(fb,x,57,glint,WHITE);
    }
}

static void stage_draw(theme_frame_t *f){
    int t = f->ms, exit = f->exit_ms;
    if(f->prev_ms < 2200 || exit >= 0){
        fbdraw_fb_t *head = theme_region(f,0,0,360,150);
        spotlights(f,head);
        int slide = theme_ease(theme_phase(t,140,660));
        int leave = theme_phase(exit,10,345);
        int offset = theme_scale(260,THEME_ONE-slide) + theme_scale(260,leave);
        theme_reveal(f,0,8,255,47,-offset,0);
        int logo = theme_ease(theme_phase(t,370,820));
        theme_reveal(f,255,8,105,47,theme_scale(106,THEME_ONE-logo+leave),0);
        theme_present(f);
    }

    fbdraw_fb_t *ticket = theme_region(f,0,460,360,180);
    int intro = theme_ease(theme_phase(t,530,1220));
    int fall = theme_phase(exit,100,500);
    int dy = theme_scale(147,THEME_ONE-intro) + theme_scale(146,theme_scale(fall,fall));
    int bounce = THEME_ONE - abs(2*theme_phase(t,1060,1410)-THEME_ONE);
    dy -= theme_scale(6,bounce);
    int vinyl = theme_ease(theme_phase(t,340,1000));
    int split = theme_ease(theme_phase(exit,0,380));
    int dx = -theme_scale(142,THEME_ONE-vinyl+split);
    theme_reveal(f,0,36,141,144,dx,0);
    theme_reveal(f,141,36,219,144,0,dy);
    if(vinyl && t < 2820){
        int spin = theme_ease(theme_phase(t,340,2820));
        int end = 456 + theme_scale(780,spin);
        int span = theme_scale(28,THEME_ONE-theme_phase(t,2200,2820));
        vinyl_gloss(ticket,74+dx,99,end,span);
    }
    int height = theme_scale(theme_phase(t,300,850),THEME_ONE-theme_phase(exit,0,260));
    int pulse = THEME_ONE-theme_phase(t,2240,3000);
    waveform(ticket,33,t,height,pulse,f->card->accent);
    theme_present(f);
}

static void stage_idle(theme_frame_t *f){
    int t = f->idle_ms % 4000;
    int pulse = beat(t,8000);
    fbdraw_fb_t *fb = theme_region(f,18,465,323,28);
    theme_reveal(f,0,0,323,28,0,0);
    for(int i = 0; i < 65; ++i){
        int mix = (beat(t+23*i,1000) + beat(t+87*i,1600)) / 2;
        int rise = theme_scale(11,theme_scale(mix,pulse));
        if(!rise) continue;
        int x = 5*i, y = 28-bar_rest(i);
        theme_box(fb,x,y-3,3,1,0);
        theme_box(fb,x,y-rise,3,rise,bar_ink(i,f->card->accent));
        if(y-rise < 22) theme_box(fb,x,y-rise-3,3,1,WHITE);
    }
    theme_present(f);

    fb = theme_region(f,14,499,121,121);
    theme_reveal(f,0,0,121,121,0,0);
    int turn = (f->idle_ms % 12000)*360/12000;
    if(turn){
        // 只重绘唱片沟槽所在的环带，中央的包内图标和编号保持原位。
        theme_ring(fb,60,60,59,27,NIGHT);
        vinyl_surface(fb,60,60,156+turn);
    }
    theme_present(f);
}

const pass_design_t theme_bangdream = {
    .accent = 0xffff478cu, .colors = stage_colors,
    .color_count = sizeof(stage_colors)/sizeof(stage_colors[0]),
    .prepare = stage_art, .draw = stage_draw, .idle = stage_idle
};

#define WINE 0xff56152cu
#define GILT 0xffcb9856u
#define IVORY 0xfffff1d4u
#define FIBRE 0xffedd9b6u
#define EDGE 0xffa78461u
#define INK 0xff332027u
#define COPPER 0xff916445u

static const uint32_t file_colors[] = {
    WINE, GILT, IVORY, FIBRE, EDGE, INK, COPPER, NIGHT, SHADE
};

static void diamond(fbdraw_fb_t *fb, int x, int y, int r, uint32_t ink){
    for(int j = -r; j <= r; ++j){
        int w = r-abs(j);
        theme_box(fb,x-w,y+j,2*w+1,1,ink);
    }
}

static void bookmark(fbdraw_fb_t *fb, const olopinfo_params_t *opt){
    for(int y = 0; y < 35; ++y){
        int span = 178+abs(17-y);
        theme_box(fb,0,19+y,span,1,WINE);
        theme_box(fb,span-7,19+y,2,1,GILT);
    }
    theme_box(fb,0,22,184,1,GILT);
    theme_box(fb,0,50,184,1,GILT);
    theme_box(fb,0,57,145,1,GILT);
    diamond(fb,145,57,3,GILT);
    diamond(fb,154,57,2,IVORY);
    diamond(fb,161,57,1,GILT);
    diamond(fb,20,36,9,GILT);
    diamond(fb,20,36,7,WINE);
    theme_star(fb,20,36,5,IVORY);
    const char *group = opt->profile->group;
    theme_text(fb,37,28,128,14,group[0] ? group : "ARCHIVE",IVORY,THEME_LEFT);

    for(int x = 0; x < 48; ++x){
        int h = 71+abs(x-24)*2/3;
        theme_box(fb,290+x,0,1,h,WINE);
        theme_box(fb,290+x,h-5,1,2,GILT);
    }
    theme_box(fb,293,0,1,80,GILT);
    theme_box(fb,334,0,1,80,GILT);
    if(!theme_image(fb,opt,PASS_LOGO,298,18,32,42)){
        theme_line(fb,314,0,314,18,1,GILT);
        diamond(fb,314,39,21,GILT);
        diamond(fb,314,39,19,WINE);
        theme_ring(fb,314,39,12,1,GILT);
        theme_star(fb,314,39,10,IVORY);
        theme_disc(fb,314,39,2,WINE);
        theme_disc(fb,314,65,2,IVORY);
    }
}

static void seal(pass_card_t *card, const olopinfo_params_t *opt){
    fbdraw_fb_t *fb = &card->art;
    const int cx = 286, cy = 557;
    uint32_t ink = contrasting_ink(card->accent);
    theme_disc(fb,cx+1,cy+2,39,EDGE);
    theme_disc(fb,cx,cy,39,WINE);
    theme_disc(fb,cx,cy,36,card->accent);
    theme_ring(fb,cx,cy,33,1,ink);
    theme_ring(fb,cx,cy,30,1,ink);
    for(int i = 0; i < 20; ++i){
        int deg = i*18;
        int x = cx + 32*lv_trigo_sin(deg+90)/32768;
        int y = cy + 32*lv_trigo_sin(deg)/32768;
        theme_disc(fb,x,y,1,ink);
    }
    if(!theme_image(fb,opt,PASS_ICON,cx-10,cy-26,20,19)){
        theme_star(fb,cx,cy-17,7,ink);
        theme_star(fb,cx-12,cy-14,3,ink);
        theme_star(fb,cx+12,cy-14,3,ink);
    }
    theme_box(fb,cx-42,cy-7,84,20,WINE);
    theme_box(fb,cx-41,cy-5,82,1,GILT);
    theme_box(fb,cx-41,cy+10,82,1,GILT);
    const char *tag = opt->profile->tag;
    theme_text(fb,cx-38,cy-3,76,12,tag[0] ? tag : "FILED",IVORY,THEME_CENTER);
    diamond(fb,cx,cy+21,4,ink);
    theme_box(fb,cx-12,cy+21,25,1,ink);
}

static void file_art(pass_card_t *card, const olopinfo_params_t *opt){
    const pass_profile_t *p = opt->profile;
    fbdraw_fb_t *fb = &card->art;
    bookmark(fb,opt);
    theme_box(fb,15,486,335,147,SHADE);
    theme_box(fb,11,482,335,147,WINE);
    for(int i = 0; i < 14; ++i)
        theme_box(fb,27+i,468+i,103-2*i,1,WINE);
    theme_text(fb,39,469,78,10,"CASE FILE",IVORY,THEME_CENTER);
    // 纤维纹理只在准备完成帧时生成，重绘和切换时保持一致。
    unsigned grain = 1707;
    int tear = 3;
    for(int x = 0; x < 325; ++x){
        grain = grain*1664525u + 1013904223u;
        tear = LV_CLAMP(0,tear+(int)(grain%3)-1,6);
        int rough = 1 + (int)((grain>>8)%3);
        theme_box(fb,16+x,484,1,134+tear,IVORY);
        theme_box(fb,16+x,618+tear-rough,1,rough,FIBRE);
    }
    for(int i = 0; i < 140; ++i)
        theme_box(fb,18+(i*97)%319,488+(i*31+i*i*7)%125,1+i%3,1,FIBRE);
    theme_box(fb,23,484,2,136,EDGE);
    theme_box(fb,27,484,1,136,FIBRE);
    for(int i = 0; i < 4; ++i){
        int y = 499+i*34;
        theme_disc(fb,22,y,4,COPPER);
        theme_box(fb,7,y-2,17,5,INK);
        theme_box(fb,8,y-1,14,2,GILT);
    }
    theme_text(fb,38,p->alias[0] ? 490 : 501,197,32,p->name,INK,THEME_LEFT);
    theme_text(fb,39,527,200,12,p->alias,WINE,THEME_LEFT);
    theme_text(fb,240,493,87,13,p->code,WINE,THEME_RIGHT);
    theme_box(fb,39,547,190,1,EDGE);
    diamond(fb,229,547,3,COPPER);
    if(p->role[0]){
        diamond(fb,43,563,4,WINE);
        theme_text(fb,54,554,179,14,p->role,WINE,THEME_LEFT);
    }
    theme_text(fb,39,575,196,14,p->quote,INK,THEME_LEFT);
    theme_text(fb,39,599,198,11,p->detail,COPPER,THEME_LEFT);
    for(int i = 0; i < p->rating; ++i) diamond(fb,286+(2*i-p->rating+1)*6,607,3,WINE);
    seal(card,opt);
}

static void file_draw(theme_frame_t *f){
    int t = f->ms, exit = f->exit_ms;
    if(f->prev_ms < 1010 || exit >= 0){
        theme_region(f,0,0,360,112);
        int group = theme_ease(theme_phase(t,130,755));
        int retreat = theme_ease(theme_phase(exit,85,480));
        theme_reveal(f,0,0,204,112,-theme_scale(204,THEME_ONE-group+retreat),0);
        int mark = theme_ease(theme_phase(t,0,680));
        int sway = THEME_ONE-abs(2*theme_phase(t,580,1010)-THEME_ONE);
        int lift = theme_ease(theme_phase(exit,0,340));
        theme_reveal(f,279,0,81,112,theme_scale(4,sway),-theme_scale(90,THEME_ONE-mark+lift));
        theme_present(f);
    }
    fbdraw_fb_t *fb = theme_region(f,0,460,360,180);
    int unfold = theme_ease(theme_phase(t,360,1580));
    int close = theme_scale(180,theme_ease(theme_phase(exit,0,480)));
    int edge = theme_scale(180,unfold)-close;
    if(edge > 0){
        theme_reveal(f,0,0,360,edge,0,0);
        // 盖章前用纸色盖住预绘印迹，折页也必须裁掉尚未展开的部分。
        if(t < 1940 && edge > 55)
            theme_box(fb,242,55,89,LV_MIN(86,edge-55),IVORY);
        if(edge > 86 && t < 1890){
            int x = 39+theme_scale(190,theme_phase(t,1330,1890));
            theme_box(fb,x,84,233-x,7,IVORY);
        }
        if(edge < 170){
            theme_box(fb,15,edge-6,329,7,EDGE);
            theme_box(fb,15,edge-7,329,5,FIBRE);
            theme_box(fb,15,edge-6,329,2,IVORY);
        }
    }
    if(exit <= 0){
        int pen = theme_phase(t,1330,1890);
        if(pen && pen < THEME_ONE){
            int x = 39 + theme_scale(190,pen);
            theme_line(fb,x,87,x+14,65,2,WINE);
            theme_line(fb,x+6,77,x+14,65,4,GILT);
        }
        int hit = theme_phase(t,1760,1940);
        if(hit && hit < THEME_ONE){
            int r = 39+theme_scale(27,THEME_ONE-hit);
            theme_ring(fb,286,97,r,2,WINE);
            theme_ring(fb,286,97,r-5,1,GILT);
        }
        int spread = theme_phase(t,1940,2620);
        if(spread && spread < THEME_ONE){
            int r = 41+theme_scale(24,theme_ease(spread));
            for(int i = 0; i < 10; ++i){
                int x = 286 + r*lv_trigo_sin(90+36*i)/32768;
                int y = 97 + r*lv_trigo_sin(36*i)/32768;
                int radius = theme_scale(5,THEME_ONE-spread);
                if(radius) theme_star(fb,x,y,radius,i%2 ? WINE : GILT);
            }
        }
        int flash = theme_phase(t,2350,3000);
        int glint = theme_scale(7,THEME_ONE-abs(2*flash-THEME_ONE));
        if(glint) theme_star(fb,259+theme_scale(54,flash),78-theme_scale(12,flash),glint,WHITE);
    }
    theme_present(f);
}

static void file_idle(theme_frame_t *f){
    int t = f->idle_ms % 8000;
    fbdraw_fb_t *fb = theme_region(f,246,516,80,34);
    theme_reveal(f,0,0,80,34,0,0);
    int q = theme_phase(t,0,5600);
    if(q && q < THEME_ONE){
        int angle = 205 + theme_scale(130,q);
        int size = theme_scale(5,beat(t,11200));
        for(int i = 0; i < size*3; ++i){
            int x = 40+34*lv_trigo_sin(angle-i+90)/32768;
            int y = 41+34*lv_trigo_sin(angle-i)/32768;
            if(!i) theme_star(fb,x,y,size,IVORY);
            else theme_box(fb,x,y,1,1,i < 5 ? IVORY : GILT);
        }
    }
    theme_present(f);

    fb = theme_region(f,285,62,58,28);
    theme_reveal(f,0,0,58,28,0,0);
    int fold = theme_phase(t,4100,8000);
    if(fold){
        int x = theme_scale(47,fold);
        int size = theme_scale(4,beat(t-4100,7800));
        theme_star(fb,5+x,5+abs(x-24)*2/3,size,IVORY);
    }
    theme_present(f);
}

const pass_design_t theme_manosaba = {
    .accent = 0xffb32649u, .colors = file_colors,
    .color_count = sizeof(file_colors)/sizeof(file_colors[0]),
    .prepare = file_art, .draw = file_draw, .idle = file_idle
};
