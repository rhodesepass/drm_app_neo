#include "overlay/pass_cards.h"
#include "overlay/pass_theme.h"
#include "ui/font_registry.h"
#include "ui_metrics.h"
#include <src/misc/lv_math.h>
#include <src/misc/lv_text_private.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ICE 0xff8feeffu
#define SKY 0xff3dbdffu
#define BLUE 0xff1175e4u
#define SUN 0xffffdf16u
#define INK 0xff17191cu
#define WHITE 0xffffffffu

enum { ONE = 1024, END_MS = OPINFO_PASS_DURATION_US / 1000,
       EXIT_MS = UI_LAYER_ANIMATION_DURATION / 1000 };

// 每个区域先在同一块小画布上拼好，再写入单缓冲。坐标以区域左上角为原点。
typedef theme_frame_t paint_t;

static int phase(int t, int from, int to){
    if(t <= from) return 0;
    if(t >= to) return ONE;
    return (t - from) * ONE / (to - from);
}

static int scale(int value, int p){ return value * p / ONE; }

static int ease(int p){
    int tail = ONE - p;
    return ONE - scale(tail, tail);
}

static void box(fbdraw_fb_t *fb, int x, int y, int w, int h, uint32_t color){
    fbdraw_rect_t r = {x, y, w, h};
    fbdraw_fill_rect(fb, &r, color);
}

static void copy(fbdraw_fb_t to, int x, int y, fbdraw_fb_t from, int sx, int sy, int w, int h){
    if(w <= 0 || h <= 0) return;
    fbdraw_rect_t src = {sx, sy, w, h}, dst = {x, y, w, h};
    fbdraw_copy_rect(&from, &to, &src, &dst);
}

static void region(paint_t *p, int x, int y, int w, int h){
    p->x = S(x);
    p->y = S(y);
    p->part.width = S(w);
    p->part.height = S(h);
    memset(p->part.vaddr, 0, (size_t)S(w) * S(h) * OVERLAY_BPP);
}

static void reveal(paint_t *p, int x, int y, int w, int h, int dx, int dy){
    copy(p->part, x + dx, y + dy, p->card->art, p->x + x, p->y + y, w, h);
}

static void present(paint_t *p){
    copy(p->screen, p->x, p->y, p->part, 0, 0, p->part.width, p->part.height);
}

fbdraw_fb_t *theme_region(theme_frame_t *f, int x, int y, int w, int h){
    if(x < 0 || y < 0 || w <= 0 || h <= 0 || w > 360-x || h > 640-y || w*h > 66000){
        f->part.width = f->part.height = 0;
        return &f->part;
    }
    region(f,x,y,w,h);
    return &f->part;
}

void theme_reveal(theme_frame_t *f, int x, int y, int w, int h, int dx, int dy){
    // 条带越界时裁源和目标，避免平移时从相邻区带入字模。
    if(x < 0){ w += x; x = 0; }
    if(y < 0){ h += y; y = 0; }
    int width = LV_MIN(S(w), f->part.width-S(x));
    int height = LV_MIN(S(h), f->part.height-S(y));
    reveal(f,S(x),S(y),width,height,S(dx),S(dy));
}

void theme_present(theme_frame_t *f){
    present(f);
}

static void star(fbdraw_fb_t *fb, int x, int y, int r){
    if(r < 1) return;
    for(int i = -r; i <= r; i++){
        int d = r - abs(i);
        int w = d*d / (r*2);
        box(fb, x-w, y+i, w*2+1, 1, abs(i) > r/2 ? ICE : WHITE);
    }
}

static void shard(fbdraw_fb_t *fb, int x, int y, int r, uint32_t color){
    for(int i = 0; i < r; ++i)
        box(fb, x-i/2, y+i, r-i, 1, color);
}

static void halo(fbdraw_fb_t *fb, int cx, int cy, int radius, int angle, int arc){
    if(radius < S(2) || !arc) return;
    int x = cx, y = cy;
    for(int i = 0; i < arc; ++i){
        int a = (angle - arc + i + 720) % 360;
        int u = radius * lv_trigo_sin(a + 90) / 32768;
        int v = radius * lv_trigo_sin(a) / 98304;
        x = cx + u;
        y = cy + v - u / 4;
        int pen = i < arc / 4 ? S(1) : S(2);
        box(fb, x, y, pen, pen, i < arc / 4 ? SKY : ICE);
    }
    star(fb, x, y, S(5));
}

static void academy_identity(paint_t *p){
    int t = p->ms;
    int out = ease(phase(p->exit_ms, 0, 410));
    region(p, 0, 0, 190, 264);
    int drift = scale(S(205), out);
    // 原图中假名、姓名和社团是连续的字模，斜边只裁像素，不按字符猜测分界。
    for(int y = 0; y < p->part.height; ++y){
        int start = 240 + y / UI_SCALE * 4;
        if(p->card->structured){
            int row = y / UI_SCALE;
            start = row < 69 ? 190 : row < 109 ? 370 : row < 154 ? 540 :
                    row < 180 ? 750 : row < 201 ? 920 : row < 218 ? 1100 : 1250;
        }
        int q = ease(phase(t, start, start + 600));
        int edge = scale(S(204), q) - (y / UI_SCALE % 40) * UI_SCALE / 3;
        int w = LV_MIN(edge, p->part.width);
        int dx = -scale(S(19), ONE-q) - drift;
        reveal(p, 0, y, w, 1, dx, 0);
        if(q && q < ONE && edge < S(152))
            box(&p->part, edge + dx, y, S(3), 1, p->card->structured ? p->card->accent : SKY);
    }
    int grow = ease(phase(t, 0, 640));
    int tail = ONE - phase(t, 740, 1480);
    if(tail && grow){
        halo(&p->part, S(62)-drift, S(101), scale(S(62), grow), t*3/5,
             scale(320, scale(grow,tail)));
        halo(&p->part, S(62)-drift, S(101), scale(S(69), grow), 180+t*3/5,
             scale(146, scale(grow,tail)));
    }
    for(int i = 0; i < 7; ++i){
        int q = phase(t, 220+i*160, 1020+i*160);
        if(!q || q == ONE) continue;
        int r = scale(S(8), ONE - abs(2*q - ONE));
        int x = S(102+i*31%59)-drift + scale(S(12),q);
        int y = S(56+i*26) - scale(S(37),ease(q));
        if(i & 1) star(&p->part,x,y,r);
        else shard(&p->part,x,y,r*2, i%3 ? ICE : BLUE);
    }
    if(out && out < ONE && t > 240)
        halo(&p->part, S(70)-drift/3, S(120), scale(S(65), ONE-out), 360-out/4, 240);
    present(p);
}

static void academy_rail(paint_t *p){
    if(p->card->structured && !p->card->rail_cells) return;
    region(p, 312, 0, 48, 508);
    for(int y = 0; y < p->part.height; ++y){
        int cells = p->card->rail_cells;
        int cell = cells ? y * cells / S(508) : y / S(36);
        int delay = cells ? cell * 1470 / cells : cell * 105;
        int start = 400 + delay;
        int q = ease(phase(p->ms, start, start+480));
        int stagger = cells ? cell * 168 / cells : cell * 12;
        int exit = phase(p->exit_ms, stagger, 310+stagger);
        int x = scale(S(38),ONE-q) + scale(S(48),exit);
        reveal(p,0,y,p->part.width,1,x,0);
    }
    int q = phase(p->ms, 360, 2200);
    if(q && q < ONE){
        int y = scale(S(508),q);
        shard(&p->part,S(22),y,S(9),SKY);
        star(&p->part,S(26),y-S(14),S(4));
    }
    present(p);
}

static void academy_seals(paint_t *p){
    region(p, 0, 508, 360, 132);
    int rise = ease(phase(p->ms, 1320, 2240));
    int stamp = ease(phase(p->ms, 1830, 2650));
    int fall = phase(p->exit_ms, 100, EXIT_MS);
    int left = scale(S(132),ONE-rise) + scale(S(132),scale(fall,fall));
    int right = scale(S(132),ONE-stamp) + scale(S(132),fall);
    reveal(p, 0,0,S(218),S(132),0,left);
    reveal(p, S(218),0,S(142),S(132),0,right);
    int glint = phase(p->ms, 2220, END_MS);
    if(glint && glint < ONE && !fall && p->card->has_logo){
        int x = S(218) + scale(S(132),glint);
        int y = S(126) - scale(S(53),glint);
        int size = scale(S(11),ONE-abs(2*glint-ONE));
        star(&p->part,x,y,size);
        star(&p->part,x-S(17),y-S(12),size/2);
    }
    if(fall && fall < ONE){
        for(int i = 0; i < 8; ++i){
            if(!p->card->has_logo && i >= 5) break;
            int y = S(92 + i*27%36) - scale(S(80),fall);
            shard(&p->part,S(20+i*44),y,scale(S(12),ONE-fall),i%2 ? ICE : SKY);
        }
    }
    present(p);
}

static void academy(paint_t *p){
    if(p->prev_ms < 2000 || p->exit_ms >= 0) academy_identity(p);
    if(p->prev_ms < 2350 || p->exit_ms >= 0) academy_rail(p);
    if(p->ms >= 1320) academy_seals(p);
    if(p->card->structured) return;
    // 非标准布局在中间也可能有墨迹；保留素材中每一个有效像素。
    if(p->ms >= 1500 && (p->prev_ms < 1500 || p->exit_ms >= 0)){
        if(p->exit_ms < 200){
            copy(p->screen,S(190),0,p->card->art,S(190),0,S(122),S(264));
            copy(p->screen,0,S(264),p->card->art,0,S(264),S(312),S(244));
        }else{
            box(&p->screen,S(190),0,S(122),S(264),0);
            box(&p->screen,0,S(264),S(312),S(244),0);
        }
    }
}

static const char *trim(const char *text){
    return text + strspn(text, " \t\r\n");
}

static void text_line(fbdraw_fb_t *fb, int x, int y, int w, const char *s,
                      font_role_t role, int size, int min_size, uint32_t color){
    s = trim(s);
    if(!*s) return;
    if(role == FONT_DISPLAY){
        for(const unsigned char *c = (const unsigned char *)s; *c; ++c){
            if(*c >= 128){ role = FONT_BODY; break; }
        }
    }
    const lv_font_t *font = font_get(role, size);
    while(size > min_size && fbdraw_text_width(s, font, 0) > S(w))
        font = font_get(role, --size);
    fbdraw_rect_t r = {S(x), S(y), S(w), S(size + 3)};
    fbdraw_text(fb, &r, s, font, color, 0, 0);
}

static void fit_image(fbdraw_fb_t *fb, const uint32_t *src, int w, int h,
                      int x, int y, int width, int height){
    if(!src || w <= 0 || h <= 0) return;
    int dw = S(width), dh = S(height);
    if(dw*h > dh*w) dw = dh*w/h;
    else dh = dw*h/w;
    int left = S(x) + (S(width)-dw)/2, top = S(y) + (S(height)-dh)/2;
    for(int j = 0; j < dh; ++j){
        const uint32_t *row = src + (size_t)(j*h/dh)*w;
        for(int i = 0; i < dw; ++i){
            uint32_t pixel = row[i*w/dw];
            fbdraw_blend_px(fb,left+i,top+j,pixel>>16,pixel>>8,pixel,pixel>>24);
        }
    }
}

// 测量和绘制共用同一份替换后的字串，避免一个缺字让后面的字挤在一起。
static void profile_glyphs(char *dst, size_t cap, const char *src, const lv_font_t *font){
    size_t n = 0;
    uint32_t pos = 0;
    while(src[pos]){
        uint32_t first = pos;
        uint32_t cp = lv_text_encoded_next(src, &pos);
        if(pos <= first) break;
        if(cp == 0xfe0e || cp == 0xfe0f || cp == 0x200d) continue;
        lv_font_glyph_dsc_t glyph;
        const char *bytes = src + first;
        size_t len = pos - first;
        if(cp < 32 || cp == 0x3000){
            bytes = " ";
            len = 1;
        }else if(!lv_font_get_glyph_dsc(font, &glyph, cp, 0) || glyph.is_placeholder){
            bytes = "·";
            len = sizeof("·") - 1;
        }
        if(n + len >= cap) break;
        memcpy(dst+n, bytes, len);
        n += len;
    }
    dst[n] = 0;
}

void theme_text(fbdraw_fb_t *fb, int x, int y, int w, int size,
                const char *text, uint32_t color, int align){
    if(!text || !text[0] || w <= 0) return;
    char clean[224];
    const lv_font_t *font = font_get(FONT_BODY, size);
    profile_glyphs(clean, sizeof(clean)-sizeof("…"), text, font);
    int width = fbdraw_text_width(clean, font, 0);
    // 字体按字号常驻缓存，只在固定几档间回退。
    static const int steps[] = {24, 20, 16, 14, 12, 10};
    int px = size;
    for(size_t i = 0; width > S(w) && i < sizeof(steps)/sizeof(steps[0]); i++){
        if(steps[i] >= px) continue;
        px = steps[i];
        font = font_get(FONT_BODY, px);
        width = fbdraw_text_width(clean, font, 0);
    }
    if(width > S(w)){
        int room = S(w) - fbdraw_text_width("…",font,0);
        uint32_t pos = 0;
        int used = 0;
        while(clean[pos]){
            uint32_t first = pos;
            uint32_t cp = lv_text_encoded_next(clean, &pos);
            used += lv_font_get_glyph_width(font, cp, 0);
            if(used > room){
                strcpy(clean+first, "…");
                break;
            }
        }
        width = fbdraw_text_width(clean,font,0);
    }
    int gap = LV_MAX(S(w)-width,0);
    int left = S(x) + (align == THEME_RIGHT ? gap : align == THEME_CENTER ? gap/2 : 0);
    fbdraw_rect_t r = {left, S(y)+(S(size)-S(px))/2, S(w), S(px+3)};
    if(color == WHITE){
        fbdraw_rect_t shadow = r;
        shadow.x += S(1);
        shadow.y += S(1);
        fbdraw_text(fb,&shadow,clean,font,0x80000000,0,0);
    }
    fbdraw_text(fb,&r,clean,font,color,0,0);
}

static void student_rail(pass_card_t *card, const char *name){
    if(!name[0]) return;
    char clean[200];
    profile_glyphs(clean, sizeof(clean), name, font_get(FONT_BODY,12));
    int count = lv_text_get_encoded_length(clean);
    int visible = LV_MIN(count, 32);
    card->rail_cells = LV_MAX(14, visible);
    uint32_t pos = 0;
    for(int i=0; i<visible; ++i){
        uint32_t first = pos;
        lv_text_encoded_next(clean, &pos);
        char glyph[5] = {0};
        if(i == visible-1 && count > visible) strcpy(glyph,"…");
        else memcpy(glyph,clean+first,pos-first);
        int center = (2*i+1)*508 / (2*card->rail_cells);
        theme_text(&card->art,320,center-6,36,12,glyph,WHITE,THEME_CENTER);
    }
}

bool theme_image(fbdraw_fb_t *fb, const olopinfo_params_t *opt, int which,
                 int x, int y, int w, int h){
    if(!opt->elements || which < 0 || which >= opt->element_count ||
       x < 0 || y < 0 || w <= 0 || h <= 0 || S(x+w) > fb->width || S(y+h) > fb->height) return false;
    const olopinfo_element_t *el = &opt->elements[which];
    if(!el->image_addr || el->image_w <= 0 || el->image_h <= 0) return false;
    fit_image(fb, el->image_addr, el->image_w, el->image_h, x,y,w,h);
    return true;
}

static void academy_art(pass_card_t *card, const olopinfo_params_t *opt){
    const academy_profile_t *a = opt->academy;
    fbdraw_fb_t *fb = &card->art;
    card->structured = true;
    card->accent = opt->color | 0xff000000;
    int top = a->family_reading[0] ? 42 : 60;
    if(a->family_reading[0]){
        theme_text(fb,8,top,164,20,a->family_reading,WHITE,THEME_LEFT);
        top += 30;
    }
    if(a->family_name[0]){
        theme_text(fb,7,top,172,36,a->family_name,WHITE,THEME_LEFT);
        top += 40;
    }
    if(a->given_name[0]){
        theme_text(fb,7,top,172,36,a->given_name,WHITE,THEME_LEFT);
        top += 40;
    }
    top += 10;
    if(a->short_name[0]){
        box(fb,S(9),S(top+4),S(7),S(7),card->accent);
        theme_text(fb,21,top,154,14,a->short_name,WHITE,THEME_LEFT);
        top += 20;
    }
    if(a->club[0]){
        int width = fbdraw_text_width(a->club,font_get(FONT_BODY,12),0) / UI_SCALE + 28;
        width = LV_CLAMP(92,width,171);
        for(int i = 0; i < S(17); ++i)
            box(fb,S(8),S(top)+i,S(width)-i/2,1,WHITE);
        theme_text(fb,12,top+2,width-16,12,a->club,INK,THEME_CENTER);
        top += 20;
    }
    char line[112];
    if(a->birthday[0]){
        snprintf(line,sizeof(line),"BIRTHDAY  %s",a->birthday);
        theme_text(fb,8,top,169,10,line,WHITE,THEME_LEFT);
        top += 15;
    }
    if(a->cv[0]){
        snprintf(line,sizeof(line),"CV  %s",a->cv);
        theme_text(fb,8,top,169,14,line,WHITE,THEME_LEFT);
    }
    student_rail(card,a->english_name);
    bool club = theme_image(fb,opt,ACADEMY_CLUB_LOGO,94,576,112,58);
    if(!theme_image(fb,opt,ACADEMY_SCHOOL_LOGO,8,568,80,66) && a->school[0]){
        int y = club ? 545 : 606;
        box(fb,S(9),S(y-6),S(29),S(2),card->accent);
        theme_text(fb,8,y,198,16,a->school,WHITE,THEME_LEFT);
    }
    card->has_logo = theme_image(fb,opt,ACADEMY_LOGO,224,576,132,60);
}

static void stripes(fbdraw_fb_t *fb, int x, int y, int count, int h, uint32_t color){
    for(int i = 0; i < count; ++i)
        for(int j = 0; j < S(h); ++j)
            box(fb,S(x+i*6)+(S(h)-j)/2,S(y)+j,S(3),1,color);
}

static void endfield_art(pass_card_t *card, const olopinfo_params_t *opt){
    fbdraw_fb_t *fb = &card->art;
    for(int y = 0; y < S(34); ++y)
        box(fb,0,S(14)+y,S(154)-y/2,1,0xe0000000);
    stripes(fb,9,23,3,16,SUN);
    text_line(fb,37,19,65,"ENDFIELD",FONT_DISPLAY,20,18,WHITE);
    box(fb,S(100),S(23),S(1),S(16),0x80ffffff);
    text_line(fb,108,24,27,"TALOS-II",FONT_DISPLAY,12,9,SUN);
    if(opt->logo_addr){
        for(int y = 0; y < S(34); ++y)
            box(fb,S(270)-y/2,S(14)+y,S(108),1,0xc0000000);
        fit_image(fb,opt->logo_addr,opt->logo_w,opt->logo_h,271,14,80,34);
    }
    for(int i = 0; i <= 36; ++i){
        int y = S(68 + i*11);
        int len = i%6 ? S(3) : S(9);
        uint32_t c = i%6 ? 0x80ffffff : WHITE;
        box(fb,S(6),y,len,S(1),c);
        box(fb,OVERLAY_WIDTH-S(6)-len,y,len,S(1),c);
        if(i%12 == 0){
            box(fb,S(10),y-S(4),S(1),S(9),SUN);
            box(fb,OVERLAY_WIDTH-S(11),y-S(4),S(1),S(9),SUN);
        }
    }

    // 照片亮度差异大，台词和档案文字共用暗底；黄黑斜纹与素材的主题色各自独立。
    for(int y = 0; y < S(176); ++y){
        // 海报已有印刷标题时，在第一行档案文字之前完全遮住底图。
        int alpha = 32 + (opt->opaque_panel ? scale(223,phase(y,0,S(16))) :
                                              scale(184,phase(y,0,S(95))));
#if OVERLAY_USE_C8
        int step = (255-alpha)*C8PAL_THEME_RAMP_LEVELS;
        int level = step/255;
        int hi = c8pal_find_exact((255u*(C8PAL_THEME_RAMP_LEVELS-level)/C8PAL_THEME_RAMP_LEVELS)<<24);
        int lo = c8pal_find_exact((255u*(C8PAL_THEME_RAMP_LEVELS-level-1)/C8PAL_THEME_RAMP_LEVELS)<<24);
        if(hi >= 0 && lo >= 0){
            uint8_t *row = (uint8_t *)fb->vaddr + (S(464)+y)*OVERLAY_WIDTH;
            for(int x = 0; x < OVERLAY_WIDTH; ++x)
                row[x] = fbdraw_bayer8[y&7][x&7]*4 < step%255 ? lo : hi;
            continue;
        }
#endif
        box(fb,0,S(464)+y,OVERLAY_WIDTH,1,(uint32_t)alpha<<24);
    }
    box(fb,S(16),S(480),S(61),S(14),SUN);
    text_line(fb,21,480,52,"OPERATOR   /   ID",FONT_DISPLAY,12,10,INK);
    text_line(fb,85,480,200,opt->barcode_text,FONT_DISPLAY,12,10,WHITE);
    stripes(fb,301,483,7,7,SUN);
    text_line(fb,16,496,241,opt->operator_name,FONT_DISPLAY,40,22,WHITE);
    box(fb,S(17),S(544),S(4),S(14),card->accent);
    text_line(fb,28,541,234,opt->operator_code,FONT_BODY,16,11,WHITE);
    if(opt->class_addr){
        box(fb,S(282),S(502),S(61),S(58),0xc0000000);
        fit_image(fb,opt->class_addr,opt->class_w,opt->class_h,288,506,49,49);
        box(fb,S(282),S(502),S(12),S(2),SUN);
        box(fb,S(282),S(502),S(2),S(12),SUN);
        box(fb,S(331),S(558),S(12),S(2),SUN);
        box(fb,S(341),S(548),S(2),S(12),SUN);
    }
    box(fb,S(16),S(568),S(327),S(1),0x80ffffff);
    box(fb,S(16),S(568),S(48),S(2),SUN);
    text_line(fb,16,577,327,opt->staff_text,FONT_BODY,14,11,WHITE);
    const char *line = trim(opt->aux_text);
    for(int i=0; i<3 && *line; ++i){
        char text[sizeof(opt->aux_text)];
        size_t len = strcspn(line,"\r\n");
        memcpy(text,line,len);
        text[len] = 0;
        text_line(fb,17,598+11*i,326,text,FONT_BODY,10,10,0xc0ffffff);
        line = trim(line+len);
    }
    box(fb,0,S(635),S(110),S(5),card->accent);
    box(fb,S(113),S(635),S(16),S(5),SUN);
    stripes(fb,267,634,15,6,WHITE);
}

// 退场时各条带向相反方向抽离，按冻结的入场时间重建，避免整张信息牌突然补齐。
static void shutters(paint_t *p, int delay){
    fbdraw_fb_t *fb = &p->part;
    if(p->exit_ms <= delay) return;
    for(int y = 0; y < fb->height; y += S(12)){
        int stripe = y / S(12);
        int q = phase(p->exit_ms,delay+stripe%3*32,EXIT_MS-(2-stripe%3)*25);
        int cut = scale(fb->width,q);
        if(!cut) continue;
        int edge = stripe%2 ? fb->width-cut : cut;
        box(fb,stripe%2 ? edge : 0,y,cut,S(12),0);
        if(q < ONE) box(fb,edge,y,S(2),S(12),SUN);
    }
}

static void endfield(paint_t *p){
    int t = p->ms;
    if(p->prev_ms < 780 || p->exit_ms >= 0){
        region(p,0,0,360,60);
        int a = ease(phase(t,0,560)), b = ease(phase(t,160,780));
        reveal(p,0,0,S(180),S(60),-scale(S(160),ONE-a),0);
        reveal(p,S(180),0,S(180),S(60),scale(S(110),ONE-b),0);
        shutters(p,100);
        present(p);
    }
    if(p->prev_ms < 1450 || p->exit_ms >= 0){
        int h = scale(S(404),ease(phase(t,160,1300)));
        for(int side=0; side<2; ++side){
            region(p,side ? 340 : 0,60,20,404);
            int y = side ? S(404)-h : 0;
            reveal(p,0,y,S(20),h,0,0);
            if(h && t < 1450) box(&p->part,0,side ? y : h-S(3),S(20),S(3),SUN);
            int cover = scale(S(404),phase(p->exit_ms,90,420));
            box(&p->part,0,side ? 0 : S(404)-cover,S(20),cover,0);
            present(p);
        }
    }
    if(t < 460) return;
    region(p,0,464,360,176);
    fbdraw_fb_t *fb = &p->part;
    for(int i = 0; i < 4; ++i){
        static const int cuts[] = {0,32,76,103,111};
        int y = S(cuts[i]), h = S(cuts[i+1]-cuts[i]);
        int q = ease(phase(t,460+i*140,1060+i*140));
        int edge = scale(S(270),q);
        reveal(p,0,y,edge,h,0,0);
        if(q && q<ONE){
            box(fb,edge,y,S(3),h,SUN);
            box(fb,edge+S(5),y,S(1),h,WHITE);
        }
    }
    for(int i = 0; i < 9; ++i){
        int y = S(i*13), h = LV_MIN(S(13),S(111)-y);
        int q = ease(phase(t,980+i*45,1590+i*45));
        int shift = scale(S(90),ONE-q);
        reveal(p,S(270),y,S(90),h,shift,0);
        if(q && q < ONE) box(fb,S(270)+shift,y,S(2),h,SUN);
    }
    int readout = ease(phase(t,1490,2260));
    reveal(p,0,S(111),scale(S(360),readout),S(22),0,0);
    for(int i=0; i<3; ++i){
        int q = ease(phase(t,1850+i*145,2480+i*145));
        reveal(p,0,S(133+i*12),scale(S(360),q),S(12),0,0);
    }
    int meter = phase(t,2040,END_MS);
    int length = scale(S(360),meter);
    reveal(p,0,S(169),length,S(7),0,0);
    if(meter && meter < ONE){
        box(fb,length,S(169),S(7),S(7),SUN);
        for(int i=0;i<3;i++) box(fb,length-i*S(4),S(104),S(2),S(2),SUN);
    }
    shutters(p,0);
    present(p);
}

void pass_card_palette(olopinfo_params_t *p){
#if OVERLAY_USE_C8
    const pass_design_t *design = pass_design_for(p->type);
    if(design){
        uint32_t accent = p->color ? p->color : design->accent;
        c8pal_pool_add_ramp(p->c8_pool, &p->c8_pool_n, C8PAL_DYN_QUOTA, accent, C8PAL_COLOR_RAMP_LEVELS);
        c8pal_pool_add(p->c8_pool, &p->c8_pool_n, C8PAL_DYN_QUOTA, design->colors, design->color_count);
    }else if(p->type == OPINFO_TYPE_BLUEARCHIVE){
        static const uint32_t colors[] = {ICE, SKY, BLUE};
        c8pal_pool_add(p->c8_pool, &p->c8_pool_n, C8PAL_DYN_QUOTA, colors, 3);
        if(p->academy){
            uint32_t extra[] = {INK, p->color | 0xff000000};
            c8pal_pool_add(p->c8_pool, &p->c8_pool_n, C8PAL_DYN_QUOTA, extra, 2);
        }
    }else{
        static const uint32_t colors[] = {SUN, INK};
        c8pal_pool_add(p->c8_pool, &p->c8_pool_n, C8PAL_DYN_QUOTA, colors, 2);
        c8pal_pool_add_ramp(p->c8_pool, &p->c8_pool_n, C8PAL_DYN_QUOTA, 0xff000000, C8PAL_THEME_RAMP_LEVELS);
    }
#endif
}

bool pass_card_prepare(pass_card_t *card, const olopinfo_params_t *params){
    *card = (pass_card_t){.type = params->type, .design = pass_design_for(params->type)};
    if(card->design && !params->profile) return false;
    size_t extra = card->design ? card->design->layer_bytes : 0;
    card->art = (fbdraw_fb_t){calloc(1, OVERLAY_BUF_BYTES + extra), OVERLAY_WIDTH, OVERLAY_HEIGHT, FBDRAW_OVERLAY_FMT};
    if(!card->art.vaddr) return false;
    if(extra) card->layers = (uint8_t *)card->art.vaddr + OVERLAY_BUF_BYTES;
    if(card->design){
        card->accent = params->color ? params->color : card->design->accent;
        card->design->prepare(card, params);
    }else if(params->type == OPINFO_TYPE_ENDFIELD){
        uint32_t rgb = params->color & 0xffffff;
        card->accent = rgb ? 0xff000000 | rgb : SUN;
        endfield_art(card,params);
    }else if(params->academy){
        academy_art(card, params);
    }else{
        const olopinfo_element_t *el = params->elements;
        if(!el || !el->image_addr){
            pass_card_release(card);
            return false;
        }
        fbdraw_fb_t source = {el->image_addr,el->image_w,el->image_h,FBDRAW_FMT_ARGB8888};
        copy(card->art,0,0,source,0,0,source.width,source.height);
        card->has_logo = true;
    }
#if OVERLAY_USE_C8
    // 素材的近白色可能已占用白色所在的 RGB555 桶，特效应与重新加载调色板后的颜色一致。
    c8pal_reset_opaque_cache();
#endif
    return true;
}

void pass_card_release(pass_card_t *card){
    free(card->art.vaddr);
    card->art.vaddr = NULL;
    card->layers = NULL;
}

static void academy_idle(paint_t *p){
    int t = p->idle_ms % 6000;
    int rad = scale(29, ease(phase(t,0,740)));
    int arc = scale(304, scale(phase(t,0,1500), ONE-phase(t,3760,5560)));
    fbdraw_fb_t *fb = theme_region(p,6,0,134,40);
    if(arc) halo(fb,S(39),S(18),S(rad), t*360/3200,arc);
    for(int i=0;i<3;i++){
        int q = phase(t,580+i*1260,2160+i*1260);
        int size = scale(S(6),ONE-abs(2*q-ONE));
        if(size) star(fb,S(77+i*19),S(27)-scale(S(16),q),size);
    }
    // 整图素材的字模位置不固定，原图上的所有非透明像素都应在光点之上。
    for(int y=0; y<fb->height; ++y){
        for(int x=0; x<fb->width; ++x){
            size_t src = (size_t)(p->y+y)*OVERLAY_WIDTH+p->x+x;
            size_t dst = (size_t)y*fb->width+x;
#if OVERLAY_USE_C8
            uint8_t idx = ((uint8_t *)p->card->art.vaddr)[src];
            if(idx) ((uint8_t *)fb->vaddr)[dst] = idx;
#else
            uint32_t pixel = p->card->art.vaddr[src];
            if(pixel >> 24) fb->vaddr[dst] = pixel;
#endif
        }
    }
    present(p);
}

static void endfield_idle(paint_t *p){
    int t = p->idle_ms % 8000;
    for(int side = 0; side < 2; ++side){
        fbdraw_fb_t *fb = theme_region(p,side ? 340 : 0,60,20,404);
        theme_reveal(p,0,0,20,404,0,0);
        int q = phase(t,side*740,6040+side*740);
        if(q && q < ONE){
            int pos = scale(428,q)-12, y = side ? 404-pos : pos;
            for(int i=0; i<3; ++i){
                int span = 15-4*i;
                theme_box(fb,side ? 19-span : 1,y+(side ? 1 : -1)*i*4,span,2,i ? SUN : WHITE);
            }
        }
        present(p);
    }
    fbdraw_fb_t *meter = theme_region(p,0,635,130,5);
    theme_reveal(p,0,0,130,5,0,0);
    int x = (t%4000)*158/4000-26;
    theme_box(meter,x,0,20,5,WHITE);
    theme_box(meter,x-5,0,3,5,SUN);
    present(p);
}

void pass_card_draw(const pass_card_t *card, void *screen, void *scratch, size_t scratch_bytes,
                    uint64_t elapsed_ms, int prev_ms, int exit_ms){
    if(!card->art.vaddr || scratch_bytes < (size_t)66000*UI_SCALE*UI_SCALE*OVERLAY_BPP) return;
    if(exit_ms >= EXIT_MS){
        memset(screen,0,OVERLAY_BUF_BYTES);
        return;
    }
    paint_t p = {
        .card=card, .screen={screen,OVERLAY_WIDTH,OVERLAY_HEIGHT,FBDRAW_OVERLAY_FMT},
        .part={scratch,0,0,FBDRAW_OVERLAY_FMT}, .ms=LV_MIN(elapsed_ms,END_MS),
        .prev_ms=prev_ms, .exit_ms=exit_ms,
        // 所有展示周期整除两分钟，先取模再参与窄整数运算。退场沿用冻结时的相位。
        .idle_ms=elapsed_ms >= END_MS ? (elapsed_ms-END_MS)%120000 : 0,
    };
    if(elapsed_ms >= END_MS && exit_ms <= 0){
        if(prev_ms < END_MS) memcpy(screen,card->art.vaddr,OVERLAY_BUF_BYTES);
        if(card->design){
            if(card->design->idle) card->design->idle(&p);
        }else if(card->type == OPINFO_TYPE_BLUEARCHIVE) academy_idle(&p);
        else endfield_idle(&p);
        return;
    }
    if(prev_ms < 0) memset(screen,0,OVERLAY_BUF_BYTES);
    if(card->design) card->design->draw(&p);
    else if(card->type == OPINFO_TYPE_BLUEARCHIVE) academy(&p);
    else endfield(&p);
}
