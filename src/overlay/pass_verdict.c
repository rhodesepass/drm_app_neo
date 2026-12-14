#include "overlay/pass_theme.h"
#include "ui/font_registry.h"
#include <src/misc/lv_math.h>
#include <src/misc/lv_text_private.h>
#include <stdlib.h>
#include <string.h>

#define INK    0xff13101cu
#define DARK   0xff272039u
#define PAPER  0xfffff9edu
#define PINK   0xffff2084u
#define AQUA   0xff43f4e3u
#define LEMON  0xffffe477u
#define SMOKE  0xc012101cu

static const uint32_t colors[] = {INK, DARK, PAPER, PINK, AQUA, LEMON, SMOKE};

#if OVERLAY_USE_C8
typedef uint8_t pixel_t;
#else
typedef uint32_t pixel_t;
#endif

enum { N = THEME_ONE, HEAD_H = 88, FOOT_Y = 460, FOOT_H = 640-FOOT_Y,
       NAME_W = 236, MAX_LETTERS = 24 };

// 文字与包内图标只栅格化一次。退场时原素材可能已释放，所有运动仅依赖这些独立图层。
typedef struct {
    pixel_t group[S(30)][S(196)];
    pixel_t number[S(20)][S(86)];
    pixel_t status[S(20)][S(104)];
    pixel_t logo[S(48)][S(82)];
    pixel_t name[S(46)][S(NAME_W)];
    pixel_t alias[S(18)][S(220)];
    pixel_t role[S(26)][S(238)];
    pixel_t badge[S(52)][S(52)];
    pixel_t quote[S(21)][S(320)];
    pixel_t detail[S(16)][S(320)];
    struct { int x, w; } letters[MAX_LETTERS];
    int count, rating;
    bool has_status, has_alias, has_detail, has_quote;
} verdict_layers_t;

#define SURFACE(buf) ((fbdraw_fb_t){(uint32_t *)(buf), sizeof((buf)[0])/sizeof(pixel_t), \
                                    sizeof(buf)/sizeof((buf)[0]), FBDRAW_OVERLAY_FMT})

static int contrast(uint32_t c){
    return 3*((c>>16)&255) + 6*((c>>8)&255) + (c&255) > 1350;
}

static void prepare_name(verdict_layers_t *l, const char *name, uint32_t accent){
    static const int sizes[] = {36, 28, 20, 14, 12};
    const lv_font_t *font = NULL;
    uint32_t pos = 0, cp[MAX_LETTERS + 1];
    int count = 0;
    while(name[pos] && count < MAX_LETTERS){
        uint32_t c = lv_text_encoded_next(name,&pos);
        if(c && c != 0xfe0f && c != 0x200d) cp[count++] = c;
    }
    if(count && name[pos]) cp[count-1] = 0x2026;
    int size = 0;
    for(size_t i = 0; i < sizeof(sizes)/sizeof(*sizes); ++i){
        size = sizes[i];
        font = font_get(FONT_TITLE,size);
        int width = 0;
        for(int j=0;j<count;j++){
            int w = lv_font_get_glyph_width(font,cp[j],0);
            width += (w ? w : S(size)) + S(2);
        }
        if(width <= S(NAME_W)) break;
    }
    fbdraw_fb_t fb = SURFACE(l->name);
    int x = 0;
    for(int i=0; i<count; ++i){
        lv_font_glyph_dsc_t glyph;
        const lv_font_t *face = font;
        uint32_t c = cp[i];
        if(!lv_font_get_glyph_dsc(face,&glyph,c,0) || glyph.is_placeholder){
            face = font_get(FONT_BODY,size);
            if(!lv_font_get_glyph_dsc(face,&glyph,c,0) || glyph.is_placeholder) c = 0xb7;
        }
        int w = lv_font_get_glyph_width(face,c,0)+S(2);
        if(x + w + (i+1<count ? S(size) : 0) > fb.width){
            c = 0x2026;
            w = lv_font_get_glyph_width(face,c,0)+S(2);
            count = i+1;
        }
        if(x+w > fb.width) break;
        if(c != ' ' && c != 0x3000){
            uint32_t encoded = lv_text_unicode_to_encoded(c);
            char word[5] = {0};
            memcpy(word,&encoded,sizeof(encoded));
            int slot = l->count++;
            l->letters[slot].x = x;
            l->letters[slot].w = w;
            fbdraw_rect_t r = {x+S(1),S(46-size)/2,w-S(1),S(size+5)};
            fbdraw_text(&fb,&r,word,face,slot == 0 ? accent : PAPER,0,0);
        }
        x += w;
    }
}

static void prepare_layers(pass_card_t *card, const olopinfo_params_t *params){
    const pass_profile_t *p = params->profile;
    verdict_layers_t *l = card->layers;
    uint32_t hot = card->accent;
    fbdraw_fb_t fb = SURFACE(l->group);
    theme_box(&fb,0,0,196,30,INK);
    theme_box(&fb,3,3,45,24,hot);
    theme_text(&fb,4,7,43,14,"FILE",contrast(hot)?INK:PAPER,THEME_CENTER);
    theme_text(&fb,55,7,134,14,p->group[0]?p->group:"CLASS RECORD",PAPER,THEME_LEFT);
    fb = SURFACE(l->number);
    theme_box(&fb,0,0,86,20,LEMON);
    theme_text(&fb,3,3,80,13,p->code[0]?p->code:"NO. 03",INK,THEME_CENTER);
    if((l->has_status = p->tag[0] != 0)){
        fb = SURFACE(l->status);
        theme_box(&fb,0,0,104,20,SMOKE);
        theme_text(&fb,4,3,96,12,p->tag,PAPER,THEME_CENTER);
    }
    fb = SURFACE(l->logo);
    card->has_logo = theme_image(&fb,params,PASS_LOGO,0,0,82,48);
    prepare_name(l,p->name,contrast(hot) ? hot : AQUA);
    l->has_alias = p->alias[0] != 0;
    fb = SURFACE(l->alias);
    theme_text(&fb,3,3,212,13,p->alias,INK,THEME_LEFT);
    fb = SURFACE(l->role);
    theme_text(&fb,3,4,230,18,p->role[0]?p->role:"TALENT  /  UNKNOWN",INK,THEME_LEFT);
    fb = SURFACE(l->badge);
    if(!theme_image(&fb,params,PASS_ICON,7,7,38,38)){
        const char *end = p->code+strlen(p->code), *digits = end;
        while(digits > p->code && digits[-1] >= '0' && digits[-1] <= '9') --digits;
        theme_text(&fb,2,10,48,26,digits<end && end-digits<=3 ? digits : "03",PAPER,THEME_CENTER);
        theme_box(&fb,16,41,20,2,hot);
    }
    l->has_detail = p->detail[0] != 0;
    l->has_quote = p->quote[0] != 0;
    l->rating = p->rating;
    fb = SURFACE(l->quote);
    theme_text(&fb,1,2,318,15,p->quote,PAPER,THEME_LEFT);
    fb = SURFACE(l->detail);
    theme_text(&fb,1,1,318-l->rating*11,12,p->detail,LEMON,THEME_LEFT);
    for(int i=0;i<l->rating;i++) theme_star(&fb,314-11*i,8,4,LEMON);
}

// 逆向取样整件图层，字形的旋转轴放在自身中心。只遍历变换后与局部画布相交的包围盒。
static void place(fbdraw_fb_t *dst, fbdraw_fb_t src, int sx, int width,
                  int cx, int cy, int angle, int zoom){
    if(zoom <= 0) return;
    int co = lv_trigo_sin(angle+90), si = lv_trigo_sin(angle);
    int rx = ((width*abs(co)+src.height*abs(si))/32768+2)*zoom/(2*N)+2;
    int ry = ((width*abs(si)+src.height*abs(co))/32768+2)*zoom/(2*N)+2;
    int left = LV_MAX(0,cx-rx), right = LV_MIN(dst->width,cx+rx);
    int top = LV_MAX(0,cy-ry), bottom = LV_MIN(dst->height,cy+ry);
    if(left >= right || top >= bottom) return;
    int du = co*128/zoom, dv = si*128/zoom;
#if OVERLAY_USE_C8
    // 抗锯齿字缘常反复落在同一底色上。缓存限于本次绘制，调色板变更后不会误用。
    uint16_t blended[256] = {0};
#endif
    for(int y=top; y<bottom; ++y){
        int u = width*2048 + (left-cx)*du + (y-cy)*dv;
        int v = src.height*2048 + (y-cy)*du - (left-cx)*dv;
        pixel_t *to = (pixel_t *)dst->vaddr + y*dst->width;
        for(int x=left; x<right; ++x, u+=du, v-=dv){
            int ix = u>>12, iy = v>>12;
            if((unsigned)ix >= (unsigned)width || (unsigned)iy >= (unsigned)src.height) continue;
            pixel_t px = ((pixel_t *)src.vaddr)[iy*src.width + sx + ix];
            if(!px) continue;
            if(!to[x]){ to[x] = px; continue; }
#if OVERLAY_USE_C8
            uint8_t bg = to[x];
            if((blended[px] >> 8) == bg){
                to[x] = (uint8_t)blended[px];
                continue;
            }
            uint32_t color = c8pal_color(px);
#else
            uint32_t color = px;
#endif
            // 半透明字缘应压在色带上，直接写索引会在白色纸带上露出底层视频。
            if((color >> 24) == 255) to[x] = px;
            else fbdraw_blend_px(dst,x,y,color>>16,color>>8,color,color>>24);
#if OVERLAY_USE_C8
            blended[px] = (bg << 8) | to[x];
#endif
        }
    }
}

#define STAMP(fb,buf,x,y,angle,zoom) \
    place(fb,SURFACE(buf),0,sizeof((buf)[0])/sizeof(pixel_t),S(x),S(y),angle,zoom)

static int enter(int ms, int at, int duration){
    return theme_ease(theme_phase(ms,at,at+duration));
}

static int leave(int ms, int at, int end){
    int p = theme_phase(ms,at,end);
    return theme_scale(p,p);
}

static void header(fbdraw_fb_t *fb, const pass_card_t *c, int t, int out){
    const verdict_layers_t *l = c->layers;
    int base = enter(t,0,370), strip = enter(t,130,430), id = enter(t,350,380);
    int lift = leave(out,80,430), depart = leave(out,0,350);
    if(base){
        int start = theme_scale(240,N-base+lift);
        for(int i=0; i<14; ++i){
            int x = 7+i*9-start;
            theme_box(fb,x,3,9,8,i%2 ? INK : PAPER);
        }
        theme_line(fb,-start,12,221-start,12,3,c->accent);
    }
    int x = 105-theme_scale(217,N-strip+lift);
    STAMP(fb,l->group,x,29,-theme_scale(10,N-strip),N);
    if(strip)
        for(int i=0;i<3;++i) theme_line(fb,x+100+i*8,42,x+114+i*8,16,3,i==1 ? PAPER : c->accent);
    STAMP(fb,l->number,65,57-theme_scale(80,depart),-theme_scale(23,N-id),id);
    if(l->has_status)
        STAMP(fb,l->status,164+theme_scale(220,depart),57,0,enter(t,490,360));
    if(c->has_logo)
        STAMP(fb,l->logo,309,34-theme_scale(70,N-enter(t,240,480)+lift),0,N);
}

static void dial(fbdraw_fb_t *fb, int cx, int cy, int radius, int turn, uint32_t tint){
    if(radius<4) return;
    theme_disc(fb,cx,cy,radius,INK);
    theme_ring(fb,cx,cy,radius,2,PAPER);
    theme_ring(fb,cx,cy,radius-4,3,tint);
    theme_ring(fb,cx,cy,radius-9,1,PAPER);
    for(int i=0;i<36;i++){
        int angle = turn+10*i;
        int co = lv_trigo_sin(angle+90), si = lv_trigo_sin(angle);
        int start = radius - (i%3 ? 6 : 9);
        theme_line(fb,cx+start*co/32768,cy+start*si/32768,
                   cx+radius*co/32768,cy+radius*si/32768,1,i%3 ? INK : PAPER);
        if(i%6==0){
            int r=radius*66/100, dot=radius*19/100;
            int x=cx+r*co/32768, y=cy+r*si/32768;
            theme_disc(fb,x,y,dot,tint);
            theme_ring(fb,x,y,dot,1,PAPER);
            theme_disc(fb,x,y,dot/2,DARK);
        }
    }
}

static int ribbon_y(int x){ return 38 + x*123/1000; }

// 反解斜带的台阶，得到首个满足 floor(x * 123 / 1000) >= rise 的物理列。
static int ribbon_x(int rise){
    return rise <= 0 ? 0 : (rise*1000+122)/123;
}

static void ribbon(fbdraw_fb_t *fb, int offset, int h, int from, int to, uint32_t color){
    int left = S(LV_MAX(0,from)), right = S(LV_MIN(360,to));
    if(left >= right) return;
    int base = S(38+offset);
    int end = base + (right-1)*123/1000 + S(h);
    for(int y = base + left*123/1000; y < end; ++y){
        int x = LV_MAX(left,ribbon_x(y-base-S(h)+1));
        int limit = LV_MIN(right,ribbon_x(y-base+1));
        fbdraw_rect_t r={x,y,limit-x,1};
        fbdraw_fill_rect(fb,&r,color);
    }
}

static int reel_angle(int idle_ms){
    return 420 + (idle_ms%12000)*360/12000;
}

static void lower(fbdraw_fb_t *fb, const pass_card_t *c, int t, int out, int idle_ms){
    const verdict_layers_t *l = c->layers;
#if OVERLAY_USE_C8
    // 旋转的半透明字缘每帧混出不同颜色，先固定纸张和墨色所在的 RGB555 桶。
    c8pal_reset_opaque_cache();
    c8pal_index(INK);
    c8pal_index(PAPER);
    c8pal_index(c->accent);
    c8pal_index(AQUA);
    c8pal_index(LEMON);
#endif
    int open = enter(t,60,790);
    int shrink = leave(out,120,490);
    int radius = theme_scale(81,theme_scale(open,N-shrink));
    const int cx = 280, cy = 83;
    if(radius){
        int turn = reel_angle(idle_ms)-theme_scale(240,N-open)+theme_scale(140,shrink);
        dial(fb,cx,cy,radius,turn,c->accent);
        if(open < N || shrink){
            int r = radius+7;
            theme_ring(fb,cx,cy,r,1,c->accent);
            for(int i=0;i<7;i++){
                int a = turn + i*51;
                int x = lv_trigo_sin(a+90), y = lv_trigo_sin(a);
                theme_line(fb,cx+x*r/32768,cy+y*r/32768,cx+x*(r+11)/32768,cy+y*(r+11)/32768,2,PAPER);
            }
        }
    }

    // 色线、底带、姓名字牌和才能栏有不同的起点，互相穿插时按这个顺序遮盖。
    int start = theme_scale(393,leave(out,165,465));
    int ends = theme_scale(394,enter(t,250,550));
    ribbon(fb,-32,3,start,ends,AQUA);
    ribbon(fb,-28,6,start,ends-20,c->accent);
    int black = enter(t,420,530);
    int limit = 360-theme_scale(380,leave(out,140,450));
    ribbon(fb,-20,44,360-theme_scale(365,black),limit,INK);
    int fontline = enter(t,870,490);
    int retreat = leave(out,40,370);
    int bar = theme_scale(385,fontline)-theme_scale(390,retreat);
    ribbon(fb,24,28,0,bar,PAPER);
    ribbon(fb,52,2,0,bar,c->accent);
    ribbon(fb,56,1,0,bar-24,INK);

    if(l->has_alias){
        int a = enter(t,580,490);
        int x = 129-theme_scale(256,N-a+leave(out,40,365));
        if(a){
            ribbon(fb,-38,18,0,x+116,contrast(c->accent)?c->accent:AQUA);
            STAMP(fb,l->alias,x,ribbon_y(x)-29,7,N);
        }
    }

    for(int i=0; i<l->count; ++i){
        int delay = 670 + (l->count > 1 ? i*615/(l->count-1) : 0);
        int progress = theme_phase(t,delay,delay+390);
        int retreat_at = 50 + (l->count-1-i)*112/l->count;
        int release = leave(out,retreat_at,retreat_at+228);
        if(!progress || release == N) continue;
        int incoming = N-theme_ease(LV_MIN(N,progress*4/3));
        int bounce = lv_trigo_sin(theme_scale(180,theme_phase(progress,768,N)));
        int lift = theme_scale(40,incoming) + theme_scale(108,release);
        int x = S(19)+l->letters[i].x+l->letters[i].w/2;
        int y = S(39)+x*123/1000;
        int sign = i&1 ? -1 : 1;
        y += sign*S(lift) - S(3)*bounce/32768;
        int angle = 7 + (i%3-1)*3 + sign*theme_scale(36,incoming+release);
        int zoom = N-theme_scale(675,incoming)-theme_scale(775,release)+bounce/350;
        place(fb,SURFACE(l->name),l->letters[i].x,l->letters[i].w,x,y,angle,zoom);
    }
    int role = enter(t,1190,560);
    if(role && retreat<N){
        int x = 136+theme_scale(245,N-role)-theme_scale(275,retreat);
        STAMP(fb,l->role,x,ribbon_y(x)+38,7,N);
    }
    int lock = enter(t,1490,540);
    int dial_zoom = theme_scale(lock,N-leave(out,80,340));
    if(dial_zoom){
        int r = theme_scale(32,dial_zoom);
        int y = ribbon_y(294);
        theme_disc(fb,294,y,r,c->accent);
        theme_disc(fb,294,y,r-2,INK);
        theme_ring(fb,294,y,r-4,1,PAPER);
        STAMP(fb,l->badge,294,y,theme_scale(-130,N-dial_zoom),dial_zoom);
        int impact = theme_phase(t,1790,2240);
        if(impact && impact<N && out<=0){
            int ring = 33 + theme_scale(24,impact);
            theme_ring(fb,294,y,ring,1,LEMON);
            theme_star(fb,294+ring,y,theme_scale(8,N-impact),PAPER);
        }
    }

    int base = enter(t,1670,480);
    int down = leave(out,0,295);
    int line_y = 134 + theme_scale(52,N-base+down);
    theme_box(fb,0,line_y,360,46,INK);
    theme_box(fb,0,line_y,360,2,c->accent);
    for(int i=0;i<3;i++) theme_line(fb,1,line_y+13+i*8,12,line_y+2+i*8,2,AQUA);
    if(l->has_quote){
        int q = enter(t,1900,480);
        STAMP(fb,l->quote,179-theme_scale(355,N-q+down),line_y+(l->has_detail || l->rating?14:23),0,N);
    }
    if(l->has_detail || l->rating){
        int q = enter(t,2130,520);
        STAMP(fb,l->detail,179+theme_scale(345,N-q+down),line_y+(l->has_quote?33:23),0,N);
    }
    int shine = theme_phase(t,2240,3000);
    if(shine && shine < N && out<=0){
        int x = theme_scale(404,shine)-20;
        theme_star(fb,x,ribbon_y(x)+54,theme_scale(6,N-abs(2*shine-N)),LEMON);
    }
}

static void verdict_art(pass_card_t *c, const olopinfo_params_t *params){
    prepare_layers(c,params);
    fbdraw_fb_t fb = c->art;
    fb.height = S(HEAD_H);
    header(&fb,c,3000,-1);
    fb.vaddr = (uint32_t *)((pixel_t *)fb.vaddr + S(FOOT_Y)*OVERLAY_WIDTH);
    fb.height = S(FOOT_H);
    lower(&fb,c,3000,-1,0);
}

static void verdict_draw(theme_frame_t *f){
    if(f->prev_ms<900 || f->exit_ms>=0){
        fbdraw_fb_t *fb = theme_region(f,0,0,360,HEAD_H);
        header(fb,f->card,f->ms,f->exit_ms);
        theme_present(f);
    }
    fbdraw_fb_t *fb = theme_region(f,0,FOOT_Y,360,FOOT_H);
    lower(fb,f->card,f->ms,f->exit_ms,f->idle_ms);
    theme_present(f);
}

static void verdict_idle(theme_frame_t *f){
    const verdict_layers_t *l = f->card->layers;
    enum { LEFT=194, WIDTH=360-LEFT, HEIGHT=134 };
    fbdraw_fb_t *fb = theme_region(f,LEFT,FOOT_Y,WIDTH,HEIGHT);
    dial(fb,280-LEFT,83,81,reel_angle(f->idle_ms),f->card->accent);
    // 只露出斜带上下的转盘弧面。文字、徽标和编号都取自静止的前景。
    for(int y=0; y<S(HEIGHT); ++y){
        pixel_t *dst = (pixel_t *)fb->vaddr + y*S(WIDTH);
        const pixel_t *art = (const pixel_t *)f->card->art.vaddr + (S(FOOT_Y)+y)*OVERLAY_WIDTH+S(LEFT);
        int left = LV_MAX(S(LEFT),ribbon_x(y-S(95)+1));
        int right = ribbon_x(y-S(6)+1);
        if(l->has_alias) right = LV_MAX(right,LV_MIN(S(245),ribbon_x(y+1)));
        right = LV_MIN(S(360),right);
        if(left < right)
            memcpy(dst+(left-S(LEFT)),art+(left-S(LEFT)),(right-left)*sizeof(pixel_t));
    }
    theme_present(f);
    fb = theme_region(f,0,594,360,2);
    theme_reveal(f,0,0,360,2,0,0);
    int x = (f->idle_ms%4000)*410/4000-30;
    theme_box(fb,x,0,22,2,AQUA);
    theme_box(fb,x+24,0,5,2,PAPER);
    theme_present(f);
}

const pass_design_t theme_danganronpa = {
    .accent = PINK, .colors = colors, .color_count = sizeof(colors)/sizeof(colors[0]),
    .prepare = verdict_art, .draw = verdict_draw, .idle = verdict_idle,
    .layer_bytes = sizeof(verdict_layers_t)
};
