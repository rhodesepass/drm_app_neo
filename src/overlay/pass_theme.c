#include "overlay/pass_theme.h"
#include <stdlib.h>

const pass_design_t *pass_design_for(opinfo_type_t type){
    switch(type){
        case OPINFO_TYPE_BANGDREAM:   return &theme_bangdream;
        case OPINFO_TYPE_STARRAIL:    return &theme_starrail;
        case OPINFO_TYPE_MANOSABA:    return &theme_manosaba;
        case OPINFO_TYPE_GENSHIN:     return &theme_genshin;
        case OPINFO_TYPE_ZZZ:         return &theme_zzz;
        case OPINFO_TYPE_WUWA:        return &theme_wuwa;
        case OPINFO_TYPE_DANGANRONPA: return &theme_danganronpa;
        default: return NULL;
    }
}

int theme_phase(int ms, int begin, int end){
    if(ms <= begin) return 0;
    if(ms >= end) return THEME_ONE;
    return (ms-begin)*THEME_ONE/(end-begin);
}

int theme_scale(int value, int p){
    return value*p/THEME_ONE;
}

int theme_ease(int p){
    int left = THEME_ONE-p;
    return THEME_ONE - theme_scale(left,left);
}

static void fill(fbdraw_fb_t *fb, int x, int y, int w, int h, uint32_t color){
    fbdraw_rect_t rect = {x,y,w,h};
    fbdraw_fill_rect(fb,&rect,color);
}

void theme_box(fbdraw_fb_t *fb, int x, int y, int w, int h, uint32_t color){
    if(w > 0 && h > 0) fill(fb,S(x),S(y),S(w),S(h),color);
}

void theme_line(fbdraw_fb_t *fb, int x1, int y1, int x2, int y2, int width, uint32_t color){
    if(width < 1) return;
    int pen = S(width);
    int x = S(x1), y = S(y1);
    int dx = S(abs(x2-x1)), dy = S(abs(y2-y1));
    int sx = x1 < x2 ? 1 : -1, sy = y1 < y2 ? 1 : -1;
    if(!dx || !dy){
        fill(fb, S(LV_MIN(x1,x2))-pen/2, S(LV_MIN(y1,y2))-pen/2, dx+pen, dy+pen, color);
        return;
    }
    // 用物理像素步进，避免 720 档对角线在放大后出现成对的台阶。
    int error = dx - dy;
    for(;;){
        fill(fb,x-pen/2,y-pen/2,pen,pen,color);
        if(x == S(x2) && y == S(y2)) break;
        int step = error * 2;
        if(step > -dy){ error -= dy; x += sx; }
        if(step < dx){ error += dx; y += sy; }
    }
}

void theme_ring(fbdraw_fb_t *fb, int cx, int cy, int radius, int width, uint32_t color){
    if(radius < 1 || width < 1) return;
    int outer = S(radius), inner = S(LV_MAX(0,radius-width));
    int right = outer, hole = inner;
    for(int dy = 0; dy <= outer; ++dy){
        while(right*right + dy*dy > outer*outer) --right;
        while(hole > 0 && (hole-1)*(hole-1)+dy*dy >= inner*inner) --hole;
        for(int sign = 1; sign >= (dy ? -1 : 1); sign -= 2){
            int y = S(cy) + dy*sign;
            if(!hole) fill(fb,S(cx)-right,y,2*right+1,1,color);
            else{
                fill(fb,S(cx)-right,y,right-hole+1,1,color);
                fill(fb,S(cx)+hole,y,right-hole+1,1,color);
            }
        }
    }
}

void theme_disc(fbdraw_fb_t *fb, int cx, int cy, int radius, uint32_t color){
    theme_ring(fb,cx,cy,radius,radius,color);
}

void theme_star(fbdraw_fb_t *fb, int cx, int cy, int radius, uint32_t color){
    if(radius < 1) return;
    int r = S(radius);
    for(int y = -r; y <= r; ++y){
        int d = r-abs(y), w = d*d/(r*2);
        fill(fb,S(cx)-w,S(cy)+y,2*w+1,1,color);
    }
}
