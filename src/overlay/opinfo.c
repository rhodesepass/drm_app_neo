
#include "overlay/opinfo.h"
#include "overlay/pass_cards.h"
#include "overlay/pass_theme.h"
#include "overlay/spine.h"
#include "driver/drm_warpper.h"
#include "utils/log.h"
#include "utils/timer.h"
#include "utils/stb_image.h"
#include "utils/misc.h"
#include "config.h"
#include "ui_metrics.h"
#include "render/fbdraw.h"
#include "utils/cacheassets.h"
#include "utils/imgscale.h"
#include "ui/font_registry.h"
#include <src/misc/lv_text_private.h>
#include <src/misc/lv_math.h>
#include <stdint.h>
#include <stdlib.h>
#include <unistd.h>
#include <string.h>

// ============================================================================
// 元素引擎
//
// 所有元素先画进堆上的"影子缓冲"（cached 内存，始终持有当前帧完整画面），
// 再按脏区一次 copy 落盘到显存。重叠的元素在初始化时被归入同一个"重叠组"：
// 组内任一成员动画推进时，整组先清区域、再按 z 序（元素列表顺序）重画。
// 这推广了旧实现里 fade 三角 + logo 手工合成的思路：
//   - fade 反复混合不会累积（每次从透明重画）
//   - 重叠区域每像素每帧只写一次显存，扫描线抓不到中间态
//   - 半透明混合的读操作全部发生在 cached 内存，uncached 显存零回读
// ============================================================================

typedef enum {
    ANIMATION_EINK_FIRST_BLACK,
    ANIMATION_EINK_FIRST_WHITE,
    ANIMATION_EINK_SECOND_BLACK,
    ANIMATION_EINK_SECOND_WHITE,
    ANIMATION_EINK_IDLE,
    ANIMATION_EINK_CONTENT
} opinfo_eink_state_t;

typedef struct {
    fbdraw_rect_t content; // 元素最终落位矩形（绘制与文本裁剪用）
    fbdraw_rect_t bbox;    // 分组/清除范围：move 元素为运动路径并集，其余等于 content
    int group;             // 重叠组代表元素的下标

    // 动画运行态
    int cpidx, cpcnt;             // typewriter/scramble：已稳定/总 codepoint 数
    opinfo_eink_state_t eink;     // eink 闪烁状态机
    int fade_value;               // fade：当前不透明度
    int wipe_value;               // wipe：当前已划入宽/高（物理，随 direction）
    int grow_value;               // grow：当前半径（360 基准）
    int scroll_value;             // scroll：当前偏移（物理）
    int cur_dx, cur_dy;           // move/sway：当前相对落点的偏移（物理）
    int sprite_idx;               // sprite：当前帧下标
    int anim_tick;                // sprite/sway：帧内计数器（不依赖全局帧号，免溢出）

    // image 元素的像素来源（用户图或 cacheasset，show 时解析）
    uint32_t* src_addr;
    int src_w, src_h;
    fbdraw_fmt_t src_fmt;  // cacheasset 与显存同格式；用户图恒 8888（量化后仍是展开像素）

    unsigned int visible : 1;  // 首次绘制后置位，组重画时参与；end_frame 退场后清零
    unsigned int dirty : 1;
    unsigned int done : 1;
    unsigned int blink_on : 1; // blink：当前处于显示相
} opinfo_el_state_t;

// 引擎控制块。timer 回调线程与 worker 线程都会引用它，而 prts_timer_cancel
// 不等待正在运行的回调结束（见 utils/timer.h），所以控制块必须常驻（static）；
// 真正占内存的影子缓冲与元素状态数组在堆上，由 worker 负责回收。
// active 标志用来拦截"清理之后迟到的调度"。
typedef struct {
    overlay_t* overlay;
    olopinfo_params_t* params;

    int curr_frame;
    int count;
    olopinfo_element_t* els; // = params->elements，归 operator entry 所有

    opinfo_el_state_t* st;   // 堆：worker 内回收
    uint32_t* shadow;        // 堆：worker 内回收
    fbdraw_fb_t shadow_fb;

    bool has_loop;           // 存在 scroll 元素 -> 永不自然结束
    bool active;
} opinfo_engine_t;

static opinfo_engine_t s_engine;

static const lv_font_t* el_font(const olopinfo_element_t* el){
    return font_get((font_role_t)el->font_role, el->font_size);
}

static bool rect_intersect(const fbdraw_rect_t* a, const fbdraw_rect_t* b){
    if(a->w <= 0 || a->h <= 0 || b->w <= 0 || b->h <= 0) return false;
    return a->x < b->x + b->w && b->x < a->x + a->w &&
           a->y < b->y + b->h && b->y < a->y + a->h;
}

static void rect_union(fbdraw_rect_t* u, const fbdraw_rect_t* r, bool* set){
    if(r->w <= 0 || r->h <= 0) return;
    if(!*set){
        *u = *r;
        *set = true;
        return;
    }
    int x2 = u->x + u->w > r->x + r->w ? u->x + u->w : r->x + r->w;
    int y2 = u->y + u->h > r->y + r->h ? u->y + u->h : r->y + r->h;
    if(r->x < u->x) u->x = r->x;
    if(r->y < u->y) u->y = r->y;
    u->w = x2 - u->x;
    u->h = y2 - u->y;
}

// a 与 window 的交集写回 a；无交集时 a 的 w/h 置 0
static void rect_clip(fbdraw_rect_t* a, const fbdraw_rect_t* window){
    int x1 = a->x > window->x ? a->x : window->x;
    int y1 = a->y > window->y ? a->y : window->y;
    int x2 = a->x + a->w < window->x + window->w ? a->x + a->w : window->x + window->w;
    int y2 = a->y + a->h < window->y + window->h ? a->y + a->h : window->y + window->h;
    a->x = x1;
    a->y = y1;
    a->w = x2 > x1 ? x2 - x1 : 0;
    a->h = y2 > y1 ? y2 - y1 : 0;
}

// 半透明矩形的 src-over 填充（fbdraw_fill_rect 是裸写，fade 中的 rect 需要混合；
// 只在影子缓冲(cached)上用，逐像素回读没有 uncached 的代价）
static void fill_rect_blend(fbdraw_fb_t* fb, fbdraw_rect_t* rect, uint32_t color){
    uint8_t a = (color >> 24) & 0xFF;
    if(a == 255){
        fbdraw_fill_rect(fb, rect, color);
        return;
    }
    if(a == 0) return;
    fbdraw_rect_t r = *rect;
    fbdraw_rect_t screen = { 0, 0, fb->width, fb->height };
    rect_clip(&r, &screen);
    const uint8_t cr = (color >> 16) & 0xFF, cg = (color >> 8) & 0xFF, cb = color & 0xFF;
    for(int y = r.y; y < r.y + r.h; y++){
        uint32_t* row = fb->vaddr + y * fb->width;
        for(int x = r.x; x < r.x + r.w; x++){
            fbdraw_blend_over_at(&row[x], cr, cg, cb, a);
        }
    }
}

// scramble 的随机字符（xorshift，固件里无时钟/可重复性顾虑）
static uint32_t scramble_rand(void){
    static uint32_t s = 0x9E3779B9u;
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    return s;
}

// 颜色 alpha 乘 opacity/255（fade 用于 text/rect 时走颜色通道）
static uint32_t color_mul_alpha(uint32_t color, int opacity){
    uint32_t a = (color >> 24) & 0xFF;
    a = (a * (uint32_t)opacity + 127u) / 255u;
    return (color & 0x00FFFFFF) | (a << 24);
}

static int bezier_ease(int frame, int total, int target){
    // 与旧实现一致的 cubic-bezier(0.42, 0, 0.58, 1)，每帧现算，不再预计算表
    uint32_t t = lv_map(frame, 0, total, 0, LV_BEZIER_VAL_MAX);
    int32_t step = lv_cubic_bezier(t,
        LV_BEZIER_VAL_FLOAT(0.42), LV_BEZIER_VAL_FLOAT(0),
        LV_BEZIER_VAL_FLOAT(0.58), LV_BEZIER_VAL_FLOAT(1));
    return (int)(((int64_t)step * target) >> LV_BEZIER_VAL_SHIFT);
}

// ---------------------------------------------------------------------------
// 绘制：每个元素都能按"当前动画状态"从头重画（组重组的前提）
// ---------------------------------------------------------------------------

// radius 是 360 基准的逻辑单位；物理上每个逻辑像素画成 UI_SCALE×UI_SCALE 的块，
// 块内共享一个 alpha，保证 720 下渐变的物理尺寸和 360 一致。
static void el_draw_corner_fade(fbdraw_fb_t* fb, int radius, uint32_t color){
    if(radius < 2){
        return;
    }

    // alpha 只依赖逻辑坐标 x+y，先查表算好，省掉每像素一次除法
    uint8_t alpha_lut[radius];
    for(int s = 0; s <= radius - 2; s++){
        alpha_lut[s] = 255 - (s * 255 / radius);
    }

    const uint32_t rgb = color & 0x00FFFFFF;

    for(int py = 0; py < S(radius - 1); py++){
        int ly = py / UI_SCALE;
        int span = S(radius - 1 - ly);   // 本行覆盖的像素数，靠右边缘对齐
        int fby = fb->height - 1 - py;
        uint32_t* row = fb->vaddr + fby * fb->width + (fb->width - span);

        for(int i = 0; i < span; i++){
            int px = span - 1 - i;       // px: 距右边缘的距离
            row[i] = rgb | ((uint32_t)alpha_lut[px / UI_SCALE + ly] << 24);
        }
    }
}

static void el_draw_eink_flash(fbdraw_fb_t* fb, fbdraw_rect_t* r, opinfo_eink_state_t state){
    // FIRST_WHITE / SECOND_WHITE / IDLE 显示白块（IDLE 保持上一次的白），
    // FIRST_BLACK / SECOND_BLACK 显示黑块
    uint32_t c = (state == ANIMATION_EINK_FIRST_BLACK || state == ANIMATION_EINK_SECOND_BLACK)
                     ? 0xFF000000 : 0xFFFFFFFF;
    fbdraw_fill_rect(fb, r, c);
}

// 按方向把 win 收缩成 wipe 已划入的窗口
static void wipe_window(fbdraw_rect_t* win, int dir, int v){
    switch(dir){
    case OPINFO_WIPE_RTL:
        win->x += win->w - v;
        win->w = v;
        break;
    case OPINFO_WIPE_TTB:
        win->h = v;
        break;
    case OPINFO_WIPE_BTT:
        win->y += win->h - v;
        win->h = v;
        break;
    default: // LTR
        win->w = v;
        break;
    }
}

// scramble：前 cpidx 个 codepoint 原样保留，其余换成随机字符（\n 保留，多行结构不变）。
// 随机字符是单字节 ASCII，不会超过原文的字节长度。
static void scramble_build_text(const olopinfo_element_t* el, const opinfo_el_state_t* st,
                                char* out, size_t out_sz){
    static const char charset[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789#$%&*+-/";
    uint32_t ofs = 0;
    size_t o = 0;

    for(int cp = 0; cp < st->cpidx; cp++){
        uint32_t prev = ofs;
        if(lv_text_encoded_next(el->text, &ofs) == 0) break;
        size_t len = ofs - prev;
        if(o + len >= out_sz) break;
        memcpy(out + o, el->text + prev, len);
        o += len;
    }

    uint32_t codepoint;
    while((codepoint = lv_text_encoded_next(el->text, &ofs)) != 0){
        if(o + 1 >= out_sz) break;
        out[o++] = (codepoint == '\n') ? '\n'
                                       : charset[scramble_rand() % (sizeof(charset) - 1)];
    }
    out[o] = '\0';
}

static void el_draw_text_rot90(fbdraw_fb_t* fb, const olopinfo_element_t* el, const fbdraw_rect_t* pos){
    fbdraw_rect_t r = *pos;
    const lv_font_t* font = el_font(el);
    int32_t ls = S(el->letter_space);

    if(el->bold_split){
        // 空格前 faux bold，空格后常规；无空格则整体 faux bold
        fbdraw_rect_t base = { r.x, r.y, S(el->w), r.h };
        const char* space = strchr(el->text, ' ');
        if(space){
            char bold_part[sizeof(el->text)];
            int bold_len = (int)(space - el->text);
            memcpy(bold_part, el->text, bold_len);
            bold_part[bold_len] = '\0';
            const char* reg_part = space + 1;

            int32_t bold_px = fbdraw_text_width(bold_part, font, ls);
            if(bold_px > base.h) bold_px = base.h;
            int32_t space_gap = S(6);

            // Faux bold: 渲染两次，第二次 x+S(1) 偏移加粗笔画
            fbdraw_rect_t rb = { base.x, base.y, base.w, bold_px };
            fbdraw_text_rot90(fb, &rb, bold_part, font, el->color, ls);
            fbdraw_rect_t rb_fb = { base.x + S(1), base.y, base.w, bold_px };
            fbdraw_text_rot90(fb, &rb_fb, bold_part, font, el->color, ls);

            int32_t reg_y = base.y + bold_px + space_gap;
            int32_t reg_h = base.y + base.h - reg_y;
            if(reg_h > 0 && reg_part[0] != '\0'){
                fbdraw_rect_t r2 = { base.x, reg_y, base.w, reg_h };
                fbdraw_text_rot90(fb, &r2, reg_part, font, el->color, ls);
            }
        } else {
            fbdraw_text_rot90(fb, &base, el->text, font, el->color, ls);
            fbdraw_rect_t r_fb = { base.x + S(1), base.y, base.w, base.h };
            fbdraw_text_rot90(fb, &r_fb, el->text, font, el->color, ls);
        }
        return;
    }

    fbdraw_rect_t base = { r.x, r.y, S(el->w), r.h };
    fbdraw_text_rot90(fb, &base, el->text, font, el->color, ls);
    if(el->faux_bold){
        fbdraw_rect_t r_fb = { base.x + S(1), base.y, base.w, base.h };
        fbdraw_text_rot90(fb, &r_fb, el->text, font, el->color, ls);
    }
}

static void el_draw(opinfo_engine_t* d, int i){
    olopinfo_element_t* el = &d->els[i];
    opinfo_el_state_t* st = &d->st[i];
    fbdraw_fb_t* fb = &d->shadow_fb;

    if(el->anim == OPINFO_ANIM_BLINK && !st->blink_on){
        return; // 熄灭相：组重组已清区域，不画即消失
    }

    // move 进行中的当前位置（非 move 时偏移恒为 0）
    fbdraw_rect_t r = st->content;
    r.x += st->cur_dx;
    r.y += st->cur_dy;

    fbdraw_rect_t sr;
    fbdraw_fb_t src;

    switch(el->type){
    case OPINFO_EL_TEXT: {
        if(el->anim == OPINFO_ANIM_TYPEWRITER){
            fbdraw_text_range(fb, &r, el->text, el_font(el), el->color,
                              S(el->line_height), 0, st->cpidx + 1);
            break;
        }
        if(el->anim == OPINFO_ANIM_SCRAMBLE && !st->done){
            char scratch[sizeof(el->text)];
            scramble_build_text(el, st, scratch, sizeof(scratch));
            fbdraw_text(fb, &r, scratch, el_font(el), el->color,
                        S(el->line_height), S(el->letter_space));
            break;
        }
        uint32_t color = el->color;
        if(el->anim == OPINFO_ANIM_FADE){
            color = color_mul_alpha(color, st->fade_value);
        }
        fbdraw_text(fb, &r, el->text, el_font(el), color,
                    S(el->line_height), S(el->letter_space));
        break;
    }

    case OPINFO_EL_TEXT_ROT90:
        el_draw_text_rot90(fb, el, &r);
        break;

    case OPINFO_EL_IMAGE:
        if(el->anim == OPINFO_ANIM_EINK && st->eink != ANIMATION_EINK_CONTENT){
            el_draw_eink_flash(fb, &r, st->eink);
            break;
        }
        if(!st->src_addr){
            break;
        }
        src.vaddr = st->src_addr;
        src.width = st->src_w;
        src.height = st->src_h;
        src.fmt = st->src_fmt;
        sr.x = 0; sr.y = 0; sr.w = st->src_w; sr.h = st->src_h;

        if(el->anim == OPINFO_ANIM_FADE){
            fbdraw_alpha_opacity_rect(&src, fb, &sr, &r, (uint8_t)st->fade_value);
        }
        else if(el->anim == OPINFO_ANIM_WIPE){
            fbdraw_rect_t dr = r;
            wipe_window(&dr, el->wipe_dir, st->wipe_value);
            sr.x = dr.x - r.x;
            sr.y = dr.y - r.y;
            sr.w = dr.w;
            sr.h = dr.h;
            fbdraw_copy_rect(&src, fb, &sr, &dr);
        }
        else if(el->anim == OPINFO_ANIM_SCROLL){
            // 垂直循环滚动：src 从 offset 行起贴到顶部，回绕部分贴到底部
            int off = st->scroll_value;
            if(off < 0) off = 0;
            if(off > st->src_h) off = st->src_h;

            fbdraw_rect_t s1 = { 0, off, st->src_w, st->src_h - off };
            fbdraw_rect_t d1 = { r.x, r.y, st->src_w, st->src_h - off };
            fbdraw_copy_rect(&src, fb, &s1, &d1);

            fbdraw_rect_t s2 = { 0, 0, st->src_w, off };
            fbdraw_rect_t d2 = { r.x, r.y + (st->src_h - off), st->src_w, off };
            fbdraw_copy_rect(&src, fb, &s2, &d2);
        }
        else if(el->anim == OPINFO_ANIM_SPRITE){
            // 横向 strip：按当前帧下标裁一格贴出（bbox 已是单帧大小）
            int fw = el->frames > 1 ? st->src_w / el->frames : st->src_w;
            fbdraw_rect_t ss = { st->sprite_idx * fw, 0, fw, st->src_h };
            fbdraw_rect_t dr = { r.x, r.y, fw, st->src_h };
            fbdraw_copy_rect(&src, fb, &ss, &dr);
        }
        else {
            fbdraw_copy_rect(&src, fb, &sr, &r);
        }
        break;

    case OPINFO_EL_RECT: {
        if(el->anim == OPINFO_ANIM_EINK && st->eink != ANIMATION_EINK_CONTENT){
            el_draw_eink_flash(fb, &r, st->eink);
            break;
        }
        uint32_t color = el->color;
        if(el->anim == OPINFO_ANIM_FADE){
            color = color_mul_alpha(color, st->fade_value);
        }
        fbdraw_rect_t win = r;
        if(el->anim == OPINFO_ANIM_WIPE){
            wipe_window(&win, el->wipe_dir, st->wipe_value);
        }
        if(el->border_width > 0){
            // 空心边框：4 条边（左右不含角，避免 fade 时角上双重混合），与 wipe 窗口求交
            int bw = S(el->border_width);
            fbdraw_rect_t bars[4] = {
                { r.x, r.y, r.w, bw },                         // 上
                { r.x, r.y + r.h - bw, r.w, bw },              // 下
                { r.x, r.y + bw, bw, r.h - 2 * bw },           // 左
                { r.x + r.w - bw, r.y + bw, bw, r.h - 2 * bw } // 右
            };
            for(int b = 0; b < 4; b++){
                rect_clip(&bars[b], &win);
                if(bars[b].w > 0 && bars[b].h > 0){
                    fill_rect_blend(fb, &bars[b], color);
                }
            }
        } else {
            fill_rect_blend(fb, &win, color);
        }
        break;
    }

    case OPINFO_EL_BARCODE:
        if(el->anim == OPINFO_ANIM_EINK && st->eink != ANIMATION_EINK_CONTENT){
            el_draw_eink_flash(fb, &r, st->eink);
            break;
        }
        fbdraw_barcode_rot90(fb, &r, el->text, el_font(el));
        break;

    case OPINFO_EL_CORNER_FADE:
        el_draw_corner_fade(fb, st->grow_value, el->color);
        break;
    }
}

// ---------------------------------------------------------------------------
// 状态推进
// ---------------------------------------------------------------------------

static void el_advance(opinfo_engine_t* d, int i){
    olopinfo_element_t* el = &d->els[i];
    opinfo_el_state_t* st = &d->st[i];
    int frame = d->curr_frame;
    int speed = el->speed > 0 ? el->speed : 1;

    // 退场：到 end_frame 隐藏并计为播放完毕，组重组机制会把区域清掉
    if(el->end_frame > 0 && frame >= el->end_frame){
        if(st->visible || !st->done){
            st->visible = 0;
            st->dirty = 1;
            st->done = 1;
        }
        return;
    }

    if(frame < el->start_frame){
        return;
    }

    switch(el->anim){
    case OPINFO_ANIM_NONE:
        if(!st->done){
            st->dirty = 1;
            st->done = 1;
        }
        break;

    case OPINFO_ANIM_TYPEWRITER:
        if(st->done) break;
        if(st->cpidx >= st->cpcnt){
            st->done = 1;
            break;
        }
        // 与旧实现一致：按全局帧号取模，而不是相对 start_frame
        if(frame % speed == 0){
            st->cpidx++;
            st->dirty = 1;
            if(st->cpidx >= st->cpcnt) st->done = 1;
        }
        break;

    case OPINFO_ANIM_EINK:
        if(st->done) break;
        if(frame % speed == 0){
            st->eink++;
            st->dirty = 1;
            if(st->eink >= ANIMATION_EINK_CONTENT){
                st->eink = ANIMATION_EINK_CONTENT;
                st->done = 1;
            }
        }
        break;

    case OPINFO_ANIM_FADE:
        if(st->done) break;
        st->fade_value += speed;
        if(st->fade_value >= 255){
            st->fade_value = 255;
            st->done = 1;
        }
        st->dirty = 1;
        break;

    case OPINFO_ANIM_WIPE: {
        if(st->done) break;
        int f = frame - el->start_frame;
        int target = (el->wipe_dir == OPINFO_WIPE_TTB || el->wipe_dir == OPINFO_WIPE_BTT)
                         ? st->content.h : st->content.w;
        if(f >= speed){
            st->wipe_value = target;
            st->done = 1;
        } else {
            st->wipe_value = bezier_ease(f, speed, target);
        }
        st->dirty = 1;
        break;
    }

    case OPINFO_ANIM_MOVE: {
        if(st->done) break;
        int f = frame - el->start_frame;
        if(f >= speed){
            st->cur_dx = 0;
            st->cur_dy = 0;
            st->done = 1;
        } else {
            st->cur_dx = S(el->from_dx) - bezier_ease(f, speed, S(el->from_dx));
            st->cur_dy = S(el->from_dy) - bezier_ease(f, speed, S(el->from_dy));
        }
        st->dirty = 1;
        break;
    }

    case OPINFO_ANIM_SCRAMBLE:
        if(st->done) break;
        if(frame % speed == 0 && st->cpidx < st->cpcnt){
            st->cpidx++;
        }
        if(st->cpidx >= st->cpcnt){
            st->done = 1; // 本帧以真实文本收尾
        }
        st->dirty = 1; // 未稳定字符每帧跳变
        break;

    case OPINFO_ANIM_BLINK:
        if((frame - el->start_frame) % speed == 0){
            st->blink_on = !st->blink_on;
            st->dirty = 1;
        }
        break;

    case OPINFO_ANIM_SCROLL:
        st->scroll_value -= S(speed);
        if(st->scroll_value <= 0){
            st->scroll_value = st->src_h;
        }
        st->dirty = 1;
        break;

    case OPINFO_ANIM_GROW:
        if(st->done) break;
        st->grow_value += speed;
        if(st->grow_value >= el->w){
            st->grow_value = el->w;
            st->done = 1;
        }
        st->dirty = 1;
        break;

    case OPINFO_ANIM_SPRITE:
        if(el->frames <= 1) break;
        if(++st->anim_tick >= speed){
            st->anim_tick = 0;
            if(++st->sprite_idx >= el->frames) st->sprite_idx = 0;
            st->dirty = 1;
        }
        break;

    case OPINFO_ANIM_SWAY: {
        // anim_tick 走一整圈 0..speed 映射到 0..360°，from_dx/from_dy 为半摆幅。
        // sin 是简谐运动（端点慢、中间快），比线性往复自然。只在落点变化时标脏，
        // 端点附近相邻帧偏移相同就不触发整组重画，省 uncached 显存带宽。
        if(++st->anim_tick >= speed) st->anim_tick = 0;
        int deg = speed > 0 ? (int)((int64_t)st->anim_tick * 360 / speed) : 0;
        int32_t s = lv_trigo_sin((int16_t)deg); // -32767..32767
        int ndx = (int)(((int64_t)S(el->from_dx) * s) / 32767);
        int ndy = (int)(((int64_t)S(el->from_dy) * s) / 32767);
        if(ndx != st->cur_dx || ndy != st->cur_dy){
            st->cur_dx = ndx;
            st->cur_dy = ndy;
            st->dirty = 1;
        }
        break;
    }
    }

    if(st->dirty){
        st->visible = 1;
    }
}

// ---------------------------------------------------------------------------
// bbox 解析 / 重叠组
// ---------------------------------------------------------------------------

static void el_resolve(opinfo_engine_t* d, int i){
    olopinfo_element_t* el = &d->els[i];
    opinfo_el_state_t* st = &d->st[i];

    st->cpcnt = lv_text_get_encoded_length(el->text);
    st->eink = ANIMATION_EINK_FIRST_BLACK;

    int w_phys = 0, h_phys = 0;

    switch(el->type){
    case OPINFO_EL_IMAGE:
        if(el->cacheasset_id >= 0){
            int aw = 0, ah = 0;
            uint8_t* aa = NULL;
            cacheassets_get_asset_from_global((cacheasset_asset_id_t)el->cacheasset_id, &aw, &ah, &aa);
            st->src_addr = (uint32_t*)aa;
            st->src_w = aw;
            st->src_h = ah;
            st->src_fmt = FBDRAW_OVERLAY_FMT;
        } else {
            st->src_addr = el->image_addr;
            st->src_w = el->image_w;
            st->src_h = el->image_h;
            st->src_fmt = FBDRAW_FMT_ARGB8888;
        }
        if(!st->src_addr){
            st->src_w = 0;
            st->src_h = 0;
        }
        w_phys = st->src_w;
        h_phys = st->src_h;
        if(el->anim == OPINFO_ANIM_SPRITE && el->frames > 1){
            w_phys = st->src_w / el->frames; // 落位/分组按单帧，不是整张 sheet
        }
        break;

    case OPINFO_EL_TEXT: {
        const lv_font_t* font = el_font(el);
        int font_lh = (int)lv_font_get_line_height(font);
        int line_h = el->line_height > 0 ? S(el->line_height) : font_lh;
        int lines = 1;
        for(const char* p = el->text; *p; p++){
            if(*p == '\n') lines++;
        }
        w_phys = el->w > 0 ? S(el->w) : 0; // 缺省宽度在 anchor 解析后补到屏幕右缘
        h_phys = el->h > 0 ? S(el->h) : (lines - 1) * line_h + font_lh;
        break;
    }

    case OPINFO_EL_TEXT_ROT90:
        w_phys = S(el->w) + ((el->faux_bold || el->bold_split) ? S(1) : 0);
        h_phys = S(el->h);
        break;

    case OPINFO_EL_RECT:
    case OPINFO_EL_BARCODE:
        w_phys = S(el->w);
        h_phys = S(el->h);
        break;

    case OPINFO_EL_CORNER_FADE:
        // 覆盖到目标半径的右下角正方形
        w_phys = S(el->w - 1);
        h_phys = S(el->w - 1);
        break;
    }

    int x, y;
    if(el->type == OPINFO_EL_CORNER_FADE){
        x = OVERLAY_WIDTH - w_phys;
        y = OVERLAY_HEIGHT - h_phys;
    } else {
        x = (el->anchor == OPINFO_ANCHOR_TR || el->anchor == OPINFO_ANCHOR_BR)
                ? OVERLAY_WIDTH - S(el->x) - w_phys : S(el->x);
        y = (el->anchor == OPINFO_ANCHOR_BL || el->anchor == OPINFO_ANCHOR_BR)
                ? OVERLAY_HEIGHT - S(el->y) - h_phys : S(el->y);
    }

    if(el->type == OPINFO_EL_TEXT && el->w <= 0){
        w_phys = OVERLAY_WIDTH - x;
    }

    st->content.x = x;
    st->content.y = y;
    st->content.w = w_phys;
    st->content.h = h_phys;

    // 分组/清除范围：move 元素取运动路径（起点∪终点）的并集，其余等于落位矩形
    st->bbox = st->content;
    if(el->anim == OPINFO_ANIM_MOVE){
        fbdraw_rect_t start_rect = st->content;
        start_rect.x += S(el->from_dx);
        start_rect.y += S(el->from_dy);
        bool set = true;
        rect_union(&st->bbox, &start_rect, &set);
        st->cur_dx = S(el->from_dx);
        st->cur_dy = S(el->from_dy);
    } else if(el->anim == OPINFO_ANIM_SWAY){
        // 摆动范围是落点 ±摆幅，两端都并进清除范围，否则拖影
        fbdraw_rect_t a = st->content, b = st->content;
        a.x += S(el->from_dx); a.y += S(el->from_dy);
        b.x -= S(el->from_dx); b.y -= S(el->from_dy);
        bool set = true;
        rect_union(&st->bbox, &a, &set);
        rect_union(&st->bbox, &b, &set);
        // cur_dx/dy 初始 0：相位从 0 起，sin(0)=0，起手在落点
    }

    // 收紧行高的字体(见 font_registry 的 lh_pct)基线上方容不下最高字形，
    // fbdraw 文本不再裁 rect 上缘，墨迹最多越出 content 上缘 S(3) px。
    // 清除/落盘范围随之上扩，否则动画重画会留拖影、增量落盘会漏拷顶部几行。
    if(el->type == OPINFO_EL_TEXT){
        st->bbox.y -= S(3);
        st->bbox.h += S(3);
    }
}

static int group_find(opinfo_engine_t* d, int i){
    while(d->st[i].group != i){
        d->st[i].group = d->st[d->st[i].group].group;
        i = d->st[i].group;
    }
    return i;
}

static void build_groups(opinfo_engine_t* d){
    for(int i = 0; i < d->count; i++){
        d->st[i].group = i;
    }
    for(int i = 0; i < d->count; i++){
        for(int j = i + 1; j < d->count; j++){
            if(!rect_intersect(&d->st[i].bbox, &d->st[j].bbox)) continue;
            int ri = group_find(d, i);
            int rj = group_find(d, j);
            if(ri == rj) continue;
            // 代表取小下标，保证组代表在成员之前被遍历到
            if(ri < rj) d->st[rj].group = ri;
            else        d->st[ri].group = rj;
        }
    }
    for(int i = 0; i < d->count; i++){
        d->st[i].group = group_find(d, i);
    }
}

// ---------------------------------------------------------------------------
// 每帧合成：推进状态 -> 组重组/增量绘制（影子缓冲）-> 脏区落盘
// 返回 true 表示全部元素播放完毕（无循环元素时）
// ---------------------------------------------------------------------------

static bool engine_compose(opinfo_engine_t* d){
    fbdraw_fb_t vram_fb;
    vram_fb.vaddr = (uint32_t*)d->overlay->overlay_buf.vaddr;
    vram_fb.width = OVERLAY_WIDTH;
    vram_fb.height = OVERLAY_HEIGHT;
    vram_fb.fmt = FBDRAW_OVERLAY_FMT; // shadow 恒 8888,落盘 copy_rect 自动量化

    for(int i = 0; i < d->count; i++){
        el_advance(d, i);
    }

    for(int g = 0; g < d->count; g++){
        if(d->st[g].group != g) continue; // 只从组代表进入

        bool dirty = false;
        int members = 0;
        for(int i = 0; i < d->count; i++){
            if(d->st[i].group != g) continue;
            members++;
            dirty |= d->st[i].dirty;
        }
        if(!dirty) continue;

        // 独占的打字机文本：字形只增不减，直接增量画新 codepoint，
        // 免去整段文本的逐帧重排。（end_frame 退场时 visible=0，落入下面的
        // 完整重组路径清区域）
        if(members == 1 && d->els[g].anim == OPINFO_ANIM_TYPEWRITER && d->st[g].visible){
            opinfo_el_state_t* st = &d->st[g];
            fbdraw_text_range(&d->shadow_fb, &st->content, d->els[g].text,
                              el_font(&d->els[g]), d->els[g].color,
                              S(d->els[g].line_height), st->cpidx, st->cpidx + 1);
            // 按 bbox 落盘：字形墨迹可越出 content 上缘（见 el_resolve 的 bbox 上扩）
            fbdraw_copy_rect(&d->shadow_fb, &vram_fb, &st->bbox, &st->bbox);
            st->dirty = 0;
            continue;
        }

        // 组重组：清成员区域 -> 按 z 序重画 -> 并集一次落盘
        fbdraw_rect_t u = {0, 0, 0, 0};
        bool u_set = false;
        for(int i = 0; i < d->count; i++){
            if(d->st[i].group != g) continue;
            fbdraw_fill_rect(&d->shadow_fb, &d->st[i].bbox, 0x00000000);
            rect_union(&u, &d->st[i].bbox, &u_set);
        }
        for(int i = 0; i < d->count; i++){
            if(d->st[i].group != g) continue;
            if(d->st[i].visible){
                el_draw(d, i);
            }
            d->st[i].dirty = 0;
        }
        if(u_set){
            fbdraw_copy_rect(&d->shadow_fb, &vram_fb, &u, &u);
        }
    }

    d->curr_frame++;

    if(d->has_loop){
        return false;
    }
    for(int i = 0; i < d->count; i++){
        if(!d->st[i].done) return false;
    }
    return true;
}

// 清理只在 worker 内做（timer 回调与 worker 是两个线程，别处 free 会 UAF），
// 且必须把 overlay_timer_handle 归零，否则 overlay_abort() 会一直等。
static void engine_cleanup(opinfo_engine_t* d, bool keep_final_state){
    overlay_t* overlay = d->overlay;
    d->active = false;
    prts_timer_cancel(overlay->overlay_timer_handle);
    if(!keep_final_state){
        free(d->st);
        d->st = NULL;
    }
    free(d->shadow);
    d->shadow = NULL;
    d->shadow_fb.vaddr = NULL;
    overlay->overlay_timer_handle = 0;
}

static void engine_worker(void* userdata, int skipped_frames){
    (void)skipped_frames; // 与旧 arknights worker 一致：不处理跳帧
    opinfo_engine_t* d = (opinfo_engine_t*)userdata;

    if(!d->active){
        // 清理之后迟到的调度（timer cancel 不等在途回调），资源已释放，直接忽略
        return;
    }

    if(d->overlay->request_abort){
        log_debug("opinfo engine worker: request abort");
        engine_cleanup(d, false);
        return;
    }
    if(d->overlay->ui_owned) return;

    if(engine_compose(d)){
        log_debug("opinfo engine worker: all elements finished");
        engine_cleanup(d, true);
    }
}

// 定时器回调。来自普瑞塞斯的 rt 启动的 sigev_thread 线程，只做 schedule。
static void engine_timer_cb(void* userdata, bool is_last){
    (void)is_last;
    opinfo_engine_t* d = (opinfo_engine_t*)userdata;
    overlay_worker_schedule(d->overlay, engine_worker, d);
}

static bool apply_opinfo_palette(olopinfo_params_t *params){
#if OVERLAY_USE_C8
    c8pal_restore_baked();
    c8pal_write_range(params->type == OPINFO_TYPE_IMAGE ? C8PAL_IMAGE_BASE : C8PAL_DYN_BASE,
                      params->c8_pool, params->c8_pool_n);
    return c8pal_commit();
#else
    (void)params;
    return true;
#endif
}

static bool show_elements(overlay_t* overlay, olopinfo_params_t* params, bool handoff){
    log_info("overlay_opinfo_show_elements: type=%d element_count=%d",
             params->type, params->element_count);

    if(params->element_count <= 0 || params->elements == NULL){
        log_error("overlay_opinfo_show_elements: 元素列表为空，跳过显示");
        return true;
    }

    opinfo_engine_t* d = &s_engine;
    if(d->active){
        // 正常流程 overlay_abort 已等 worker 清理完；防御式拦一下
        log_error("overlay_opinfo_show_elements: 上一个 opinfo 尚未清理，跳过显示");
        return false;
    }

    memset(d, 0, sizeof(*d));
    d->overlay = overlay;
    d->params = params;
    d->count = params->element_count;
    d->els = params->elements;

    d->st = calloc(d->count, sizeof(opinfo_el_state_t));
    d->shadow = calloc((size_t)OVERLAY_WIDTH * OVERLAY_HEIGHT, 4);
    if(!d->st || !d->shadow){
        log_error("overlay_opinfo_show_elements: 内存分配失败");
        free(d->st);
        d->st = NULL;
        free(d->shadow);
        d->shadow = NULL;
        return false;
    }
    d->shadow_fb.vaddr = d->shadow;
    d->shadow_fb.width = OVERLAY_WIDTH;
    d->shadow_fb.height = OVERLAY_HEIGHT;
    d->shadow_fb.fmt = FBDRAW_FMT_ARGB8888;

    for(int i = 0; i < d->count; i++){
        el_resolve(d, i);
        // 循环动画让引擎永不自然结束；带 end_frame 的循环元素会退场，不算
        opinfo_anim_t a = d->els[i].anim;
        if((a == OPINFO_ANIM_SCROLL || a == OPINFO_ANIM_BLINK ||
            a == OPINFO_ANIM_SPRITE || a == OPINFO_ANIM_SWAY)
           && d->els[i].end_frame == 0){
            d->has_loop = true;
        }
    }
    build_groups(d);

    // 先把图层挪到屏外再直绘单 buffer，绘制过程不可见
    if(!handoff){
        drm_warpper_set_layer_alpha(overlay->drm_warpper, DRM_WARPPER_LAYER_OVERLAY, 255);
        drm_warpper_set_layer_coord(overlay->drm_warpper, DRM_WARPPER_LAYER_OVERLAY, 0, OVERLAY_HEIGHT);
    }
    if(!apply_opinfo_palette(params) && handoff){
        free(d->st);
        free(d->shadow);
        d->st = NULL;
        d->shadow = NULL;
        d->shadow_fb.vaddr = NULL;
        return false;
    }

    memset(overlay->overlay_buf.vaddr, 0, OVERLAY_BUF_BYTES);

    overlay->request_abort = 0;
    overlay->overlay_used = 1;
    d->active = true;

    // 第 0 帧（静态模板部分）同步画好再入场，与旧 init_template 语义一致
    engine_compose(d);

    prts_timer_create(
        &overlay->overlay_timer_handle,
        OVERLAY_ANIMATION_STEP_TIME,
        OVERLAY_ANIMATION_STEP_TIME,
        -1,
        engine_timer_cb,
        d
    );

    if(handoff) return overlay_handoff_reveal_locked(overlay);
    int duration = params->duration > 0 ? params->duration : 1000 * 1000;
    layer_animation_ease_in_out_move(
        overlay->layer_animation,
        DRM_WARPPER_LAYER_OVERLAY,
        0, OVERLAY_HEIGHT,
        0, 0,
        duration, 0
    );
    return true;
}

// ============================================================================
// 元素列表构建（image）
// ============================================================================

void overlay_opinfo_element_init(olopinfo_element_t* el){
    memset(el, 0, sizeof(*el));
    el->cacheasset_id = -1;
    el->color = 0xFFFFFFFF;
    el->font_role = FONT_BODY;
    el->font_size = 14;
}

int overlay_opinfo_build_image_elements(olopinfo_params_t* params){
    olopinfo_element_t* el = malloc(sizeof(*el));
    if(!el){
        log_error("build_image_elements: malloc failed");
        params->elements = NULL;
        params->element_count = 0;
        return -1;
    }
    overlay_opinfo_element_init(el);
    el->type = OPINFO_EL_IMAGE;
    el->anim = OPINFO_ANIM_NONE;
    safe_strcpy(el->image_path, sizeof(el->image_path), params->image_path);

    params->elements = el;
    params->element_count = 1;
    return 0;
}

// 内置通行证的各段按同一条 3 秒时间线取样。菜单归还前景和丢帧都可直接重建当前画面。
enum {
    PASS_END_MS = OPINFO_PASS_DURATION_US / 1000,
    PASS_STEP_US = 1000000 / 30,
    ARK_LEFT_W = S(97), ARK_LEFT_H = S(416),
    ARK_RIGHT_W = S(64), ARK_RIGHT_H = S(446),
    ARK_X = OVERLAY_ARKNIGHTS_BTM_INFO_OFFSET_X,
    ARK_Y = OVERLAY_ARKNIGHTS_OPNAME_OFFSET_Y - S(5),
    ARK_W = OVERLAY_WIDTH - ARK_X, ARK_H = OVERLAY_HEIGHT - ARK_Y,
    ARK_BAR_W = OVERLAY_ARKNIGHTS_BARCODE_WIDTH,
    ARK_BAR_H = OVERLAY_ARKNIGHTS_BARCODE_HEIGHT,
    ARK_ONE = 1024,
    ARK_LEFT_END = 840, ARK_RIGHT_END = 630,
    ARK_BARCODE_END = 1440
};

#if OVERLAY_USE_C8
typedef uint8_t ark_pixel_t;
#else
typedef uint32_t ark_pixel_t;
#endif

typedef struct {
    overlay_t *overlay;
    olopinfo_params_t *params;
    uint64_t start_us, elapsed_us;
    unsigned exit_generation;
    pass_card_t card;
    int name_w, staff_w, code_length;
    uint32_t accent;
    ark_pixel_t ramp[C8PAL_THEME_RAMP_LEVELS + 1];
    // 竖排字和条码需要旋转，按干员缓存，避免在定时器每次唤醒时重新排版。
    ark_pixel_t left[ARK_LEFT_H][ARK_LEFT_W];
    ark_pixel_t right[ARK_RIGHT_H][ARK_RIGHT_W];
    ark_pixel_t barcode[ARK_BAR_H][ARK_BAR_W];
} pass_scan_t;

static pass_scan_t *current_pass;
// 前景锁保护这块局部画布。先合成再写单缓冲显存，防止扫描线读到清空后的中间帧。
static ark_pixel_t ark_panel[ARK_H][ARK_W];

static bool is_pass_template(opinfo_type_t type){
    return type == OPINFO_TYPE_ARKNIGHTS || type == OPINFO_TYPE_BLUEARCHIVE ||
           type == OPINFO_TYPE_ENDFIELD || pass_design_for(type);
}

static int ark_phase(int ms, int begin, int end){
    if(ms <= begin) return 0;
    if(ms >= end) return ARK_ONE;
    return (ms - begin) * ARK_ONE / (end - begin);
}

static int ark_out(int p){
    int rest = ARK_ONE - p;
    return ARK_ONE - rest * rest / ARK_ONE;
}

static int ark_scale(int size, int p){
    return size * p / ARK_ONE;
}

static fbdraw_fb_t ark_surface(void *pixels, int w, int h){
    return (fbdraw_fb_t){pixels, w, h, FBDRAW_OVERLAY_FMT};
}

static fbdraw_fb_t ark_asset(cacheasset_asset_id_t id){
    uint8_t *pixels;
    int w, h;
    cacheassets_get_asset_from_global(id, &w, &h, &pixels);
    return ark_surface(pixels, w, h);
}

static void ark_copy(fbdraw_fb_t *to, int x, int y, fbdraw_fb_t from, int sy, int h){
    if(!from.vaddr || h <= 0) return;
    fbdraw_rect_t src = {0, sy, from.width, h}, dst = {x, y, from.width, h};
    fbdraw_copy_rect(&from, to, &src, &dst);
}

static void ark_box(fbdraw_fb_t *fb, int x, int y, int w, int h, uint32_t color){
    fbdraw_rect_t r = {x, y, w, h};
    fbdraw_fill_rect(fb, &r, color);
}

static int ark_text_width(const char *text, const lv_font_t *font){
    int width = fbdraw_text_width(text, font, 0) + S(3);
    return LV_MIN(ARK_W, width);
}

static void ark_prepare(pass_scan_t *a){
    const olopinfo_params_t *p = a->params;
    fbdraw_fb_t left = ark_surface(a->left, ARK_LEFT_W, ARK_LEFT_H);
    fbdraw_fb_t right = ark_surface(a->right, ARK_RIGHT_W, ARK_RIGHT_H);
    ark_copy(&left, OVERLAY_ARKNIGHTS_RECT_OFFSET_X, 0, ark_asset(CACHE_ASSETS_TOP_LEFT_RECT), 0, left.height);
    if(p->rhodes_text[0]){
        fbdraw_rect_t r = {0, S(5), S(67), OVERLAY_ARKNIGHTS_OPNAME_OFFSET_Y - S(5)};
        fbdraw_text_rot90(&left, &r, p->rhodes_text, font_get(FONT_DISPLAY, 72), 0xffffffff, 0);
    }else{
        ark_copy(&left, 0, 0, ark_asset(CACHE_ASSETS_TOP_LEFT_RHODES), 0, left.height);
    }
    ark_copy(&right, 0, 0, ark_asset(CACHE_ASSETS_TOP_RIGHT_BAR), 0, right.height);
    if(p->top_right_bar_text[0]){
        olopinfo_element_t label = {.w = 10, .font_role = FONT_DISPLAY, .font_size = 10,
            .letter_space = 2, .bold_split = true, .color = 0xffffffff};
        safe_strcpy(label.text, sizeof(label.text), p->top_right_bar_text);
        fbdraw_rect_t r = {S(42), S(314), S(10), S(102)};
        fbdraw_fill_rect(&right, &r, 0xff000000);
        el_draw_text_rot90(&right, &label, &r);
    }
    if(p->barcode_text[0]){
        fbdraw_fb_t fb = ark_surface(a->barcode, ARK_BAR_W, ARK_BAR_H);
        fbdraw_rect_t r = {0, 0, ARK_BAR_W, ARK_BAR_H};
        fbdraw_barcode_rot90(&fb, &r, p->barcode_text, font_get(FONT_BODY, 14));
    }
    if(p->operator_name[0]) a->name_w = ark_text_width(p->operator_name, font_get(FONT_DISPLAY, 40));
    if(p->staff_text[0]) a->staff_w = ark_text_width(p->staff_text, font_get(FONT_BODY, 14));
    a->code_length = lv_text_get_encoded_length(p->operator_code);
    a->accent = 0xff000000u | p->color;
#if OVERLAY_USE_C8
    for(int i = 0; i < C8PAL_THEME_RAMP_LEVELS; ++i){
        unsigned alpha = 255u * (C8PAL_THEME_RAMP_LEVELS - i) / C8PAL_THEME_RAMP_LEVELS;
        uint32_t argb = (alpha << 24) | (p->color & 0xffffff);
        int slot = c8pal_find_exact(argb);
        a->ramp[i] = slot < 0 ? c8pal_index(argb) : slot;
    }
#endif
}

static void ark_edges(pass_scan_t *a, fbdraw_fb_t *fb, int ms, int prev){
    if(prev < ARK_LEFT_END){
        // 斜切边只向下移动，已经扫过的行无需再写。恢复时 prev = -1。
        int edge = ark_scale(ARK_LEFT_H + S(48), ark_out(ark_phase(ms, 0, ARK_LEFT_END)));
        int old = ark_scale(ARK_LEFT_H + S(48), ark_out(ark_phase(prev, 0, ARK_LEFT_END)));
        int first = LV_MAX(0, old - S(50));
        int last = LV_MIN(ARK_LEFT_H, edge + S(2));
        for(int y = first; y < last; ++y){
            int w = LV_CLAMP(0, (edge - y) * 2 + S(4), ARK_LEFT_W);
            if(y < S(39)) w = ARK_LEFT_W;
            ark_pixel_t *line = (ark_pixel_t *)fb->vaddr + y * OVERLAY_WIDTH;
            memcpy(line, a->left[y], w * sizeof(*line));
            if(w > 0 && w < S(58)) ark_box(fb, w - S(2), y, S(2), 1, a->accent);
        }
    }
    int right_h = ark_scale(ARK_RIGHT_H, ark_out(ark_phase(ms, 0, ARK_RIGHT_END)));
    if(prev < ARK_RIGHT_END){
        int x = OVERLAY_WIDTH - ARK_RIGHT_W;
        int old = ark_scale(ARK_RIGHT_H, ark_out(ark_phase(prev, 0, ARK_RIGHT_END)));
        int first = LV_MAX(0, old - S(2));
        ark_copy(fb, x, first, ark_surface(a->right, ARK_RIGHT_W, ARK_RIGHT_H), first, right_h - first);
        if(right_h > 0 && right_h < ARK_RIGHT_H)
            ark_box(fb, OVERLAY_WIDTH - S(20), right_h - S(2), S(20), S(2), a->accent);
    }

    fbdraw_fb_t arrows = ark_asset(CACHE_ASSETS_TOP_RIGHT_ARROW);
    int y = OVERLAY_ARKNIGHTS_TOP_RIGHT_ARROW_OFFSET_Y;
    if(arrows.height <= 0 || right_h <= y) return;
    int x = OVERLAY_WIDTH - arrows.width;
    int offset = (a->elapsed_us / PASS_STEP_US) % arrows.height;
    int h = LV_MIN(arrows.height, right_h - y);
    ark_copy(fb, x, y, arrows, arrows.height - offset, LV_MIN(h, offset));
    ark_copy(fb, x, y + offset, arrows, 0, h - offset);
}

static void ark_barcode(pass_scan_t *a, fbdraw_fb_t *fb, int ms){
    fbdraw_fb_t bar = ark_asset(CACHE_ASSETS_BTM_LEFT_BAR);
    int h = ark_scale(bar.height, ark_out(ark_phase(ms, 120, 760)));
    if(!h || h > ARK_H || bar.width > ARK_W) return;
    fbdraw_fb_t strip = ark_surface(ark_panel, bar.width, h);
    ark_copy(&strip, 0, 0, bar, bar.height - h, h);
    if(h < bar.height) ark_box(&strip, 0, 0, bar.width, S(2), a->accent);
    int phase = ark_phase(ms, 530, ARK_BARCODE_END);
    if(phase && a->params->barcode_text[0]){
        int scan = ark_scale(ARK_BAR_H, phase);
        int top = OVERLAY_ARKNIGHTS_BARCODE_OFFSET_Y - (OVERLAY_HEIGHT - h);
        ark_copy(&strip, S(1), top, ark_surface(a->barcode, ARK_BAR_W, ARK_BAR_H), 0, scan);
        if(phase < ARK_ONE){
            int y = top + scan;
            for(int i = S(3); i < LV_MIN(scan, S(20)); i += S(3))
                ark_box(&strip, S(1), y - i, ARK_BAR_W, 1, a->accent);
            ark_box(&strip, 0, y - S(2), ARK_BAR_W + S(6), S(3), a->accent);
            ark_box(&strip, 0, y - S(2), ARK_BAR_W + S(6), S(1), 0xffffffff);
            for(int i = 0; i < S(4); i++)
                ark_box(&strip, bar.width - 1 - i, y - i, 1, i * 2 + 1, a->accent);
        }
    }
    ark_copy(fb, 0, OVERLAY_HEIGHT - h, strip, 0, h);
}

static void ark_corner(const pass_scan_t *a, int ms){
    const olopinfo_params_t *p = a->params;
    int radius = ark_scale(OVERLAY_ARKNIGHTS_CORNER_RADIUS, ark_phase(ms, 1200, 2220));
    if(radius < 2) return;
    int beam = ark_scale(S(OVERLAY_ARKNIGHTS_CORNER_RADIUS + 20), ark_phase(ms, 1550, PASS_END_MS));
    int logo_x = ARK_W - S(10) - p->logo_w, logo_y = ARK_H - S(10) - p->logo_h;
    // 同一对角线共用透明度，纯渐变走精确色阶，扫光置于标志和文字下层。
    uint32_t gradient[OVERLAY_ARKNIGHTS_CORNER_RADIUS];
#if OVERLAY_USE_C8
    struct { uint8_t index[2], threshold; } ramp[OVERLAY_ARKNIGHTS_CORNER_RADIUS];
#endif
    for(int i = 0; i < radius; ++i){
        int fade = i * 255 / radius;
        gradient[i] = ((uint32_t)(255-fade) << 24) | (p->color & 0xffffff);
#if OVERLAY_USE_C8
        int value = fade * C8PAL_THEME_RAMP_LEVELS;
        ramp[i].index[0] = a->ramp[value/255];
        ramp[i].index[1] = a->ramp[value/255+1];
        ramp[i].threshold = value % 255;
#endif
    }
    for(int dy = 0; dy < S(radius - 1); ++dy){
        int y = ARK_H - 1 - dy;
        int span = S(radius - 1 - dy / UI_SCALE);
#if OVERLAY_USE_C8
        const uint8_t *bayer = fbdraw_bayer8[(ARK_Y+y) & 7];
#endif
        for(int dx = 0; dx < span; ++dx){
            int x = ARK_W - 1 - dx;
            int k = dx / UI_SCALE + dy / UI_SCALE;
#if OVERLAY_USE_C8
            ark_panel[y][x] = ramp[k].index[bayer[(ARK_X+x)&7]*4 < ramp[k].threshold];
#else
            ark_panel[y][x] = gradient[k];
#endif
        }
        // 只有扫光经过的窄条和已露出的标志需要额外混色。
        int edge = beam - dy;
        if(edge < 0) continue;
        int v = y - logo_y;
        const uint32_t *logo_row = p->logo_addr && v >= 0 && v < p->logo_h ?
                                   p->logo_addr + v*p->logo_w : NULL;
        int first = LV_MAX(0,edge-S(20)+1);
        if(logo_row) first = LV_MIN(first,S(10));
        for(int dx = first; dx < span && dx <= edge; ++dx){
            int x = ARK_W - 1 - dx;
            int distance = edge - dx;
            bool lit = beam && (distance < S(6) || (distance >= S(8) && distance < S(9)) ||
                       (distance >= S(12) && distance < S(20) && x % S(8) < S(1)));
            int u = x - logo_x;
            uint32_t logo = logo_row && u >= 0 && u < p->logo_w ? logo_row[u] : 0;
            if(!lit && !(logo >> 24)) continue;
            uint32_t pixel = lit ? (distance < S(1) ? 0xffffffff : a->accent) :
                             gradient[dx / UI_SCALE + dy / UI_SCALE];
            if(logo >> 24) fbdraw_blend_over_at(&pixel, logo >> 16, logo >> 8, logo, logo >> 24);
#if OVERLAY_USE_C8
            ark_panel[y][x] = c8pal_index(pixel);
#else
            ark_panel[y][x] = pixel;
#endif
        }
    }
}

static void ark_rule(fbdraw_fb_t *fb, int y, int phase, uint32_t accent){
    if(!phase) return;
    int end = ark_scale(OVERLAY_ARKNIGHTS_LINE_WIDTH, ark_out(phase));
    ark_box(fb, 0, y, end, S(1), 0xffffffff);
    if(phase == ARK_ONE) return;
    int trail = ark_scale(S(22), ARK_ONE - abs(2 * phase - ARK_ONE));
    ark_box(fb, end - trail, y, trail, S(2), accent);
    ark_box(fb, end - S(1), y - S(2), S(3), S(5), 0xffffffff);
    ark_box(fb, end + S(3), y, S(2), S(2), accent);
}

static void ark_text(fbdraw_fb_t *fb, int y, const char *text, int width, const lv_font_t *font){
    if(width <= 0 || !text[0]) return;
    fbdraw_rect_t r = {0, y - ARK_Y, width, ARK_H};
    fbdraw_text(fb, &r, text, font, 0xffffffff, 0, 0);
}

static void ark_identity(const pass_scan_t *a, fbdraw_fb_t *fb, int ms){
    const olopinfo_params_t *p = a->params;
    int name = ark_out(ark_phase(ms, ARK_RIGHT_END, 1290));
    if(name && a->name_w){
        int edge = ark_scale(a->name_w + S(12), name) - S(6);
        ark_text(fb, OVERLAY_ARKNIGHTS_OPNAME_OFFSET_Y, p->operator_name, a->name_w, font_get(FONT_DISPLAY, 40));
        if(name < ARK_ONE){
            for(int y = 0; y < OVERLAY_ARKNIGHTS_UPPERLINE_OFFSET_Y - ARK_Y; ++y){
                int x = edge + S(6) - y / 4;
                ark_box(fb, x, y, a->name_w - x, 1, 0);
                if(x > 0 && x < a->name_w) ark_box(fb, x, y, S(3), 1, a->accent);
            }
            int x = a->name_w + S(1) + ark_scale(S(10), ARK_ONE - name);
            int y = OVERLAY_ARKNIGHTS_UPPERLINE_OFFSET_Y - ARK_Y - S(5);
            ark_box(fb, 0, 0, S(9), S(1), a->accent);
            ark_box(fb, 0, 0, S(1), S(8), a->accent);
            ark_box(fb, x - S(8), y, S(9), S(1), a->accent);
            ark_box(fb, x, y - S(7), S(1), S(8), a->accent);
        }
    }
    ark_rule(fb, OVERLAY_ARKNIGHTS_UPPERLINE_OFFSET_Y - ARK_Y, ark_phase(ms, 710, 1390), a->accent);
    ark_rule(fb, OVERLAY_ARKNIGHTS_LOWERLINE_OFFSET_Y - ARK_Y, ark_phase(ms, 880, 1550), a->accent);

    int code = ark_phase(ms, 910, 1720);
    if(code && p->operator_code[0]){
        const char *text = p->operator_code;
        char buf[sizeof(p->operator_code)];
        if(code < ARK_ONE){
            int fixed = ark_scale(a->code_length, code);
            uint32_t pos = 0;
            for(int i = 0; i < fixed; i++) lv_text_encoded_next(text, &pos);
            memcpy(buf, text, pos);
            size_t out = pos;
            for(int i = 0; i < 3 && out + 1 < sizeof(buf); i++){
                uint32_t cp = lv_text_encoded_next(text, &pos);
                if(!cp) break;
                buf[out++] = cp == ' ' ? ' ' : '0' + (ms / 33 + 7 * i) % 10;
            }
            buf[out] = 0;
            text = buf;
        }
        ark_text(fb, OVERLAY_ARKNIGHTS_OPCODE_OFFSET_Y, text, ARK_W, font_get(FONT_BODY, 14));
    }
    int staff = ark_out(ark_phase(ms, 1130, 1830));
    if(staff && a->staff_w){
        ark_text(fb, OVERLAY_ARKNIGHTS_STAFF_TEXT_OFFSET_Y, p->staff_text,
                 ark_scale(a->staff_w, staff), font_get(FONT_BODY, 14));
    }
}

static void ark_class(const pass_scan_t *a, fbdraw_fb_t *fb, int ms){
    const olopinfo_params_t *p = a->params;
    int lock = ark_phase(ms, 1250, 1990);
    if(!lock || !p->class_addr || p->class_w <= 0 || p->class_h <= 0) return;
    int x = 0, y = OVERLAY_ARKNIGHTS_CLASS_ICON_OFFSET_Y - ARK_Y;
    int w = LV_MIN(p->class_w, ARK_W), h = LV_MIN(p->class_h, ARK_H - y);
    int scan = ark_scale(h, ark_phase(ms, 1370, 1930));
    fbdraw_fb_t src = {p->class_addr, p->class_w, p->class_h, FBDRAW_FMT_ARGB8888};
    ark_copy(fb, x, y, src, 0, scan);
    if(lock == ARK_ONE) return;
    int gap = S(2) + ark_scale(S(10), ARK_ONE - ark_out(lock)) + ark_scale(S(5), ark_phase(ms, 1890, 1990));
    for(int i = 0; i < 2; i++) for(int j = 0; j < 2; j++){
        int cx = i ? w + gap : 0, cy = y + (j ? h + gap : -gap);
        ark_box(fb, cx - (i ? S(7) : 0), cy, S(8), S(1), a->accent);
        ark_box(fb, cx, cy - (j ? S(7) : 0), S(1), S(8), a->accent);
    }
    if(scan > 0 && scan < h){
        for(int i = S(2); i < LV_MIN(scan, S(9)); i += S(2))
            ark_box(fb, x, y + scan - i, w, S(1), 0xff000000);
        ark_box(fb, x, y + scan, w, S(2), a->accent);
    }
}

static void ark_footer(const pass_scan_t *a, fbdraw_fb_t *fb, int ms){
    int sweep = ark_out(ark_phase(ms, 1540, 2250));
    if(sweep){
        fbdraw_fb_t bar = ark_asset(CACHE_ASSETS_AK_BAR);
        int w = ark_scale(bar.width, sweep);
        int y = OVERLAY_ARKNIGHTS_AK_BAR_OFFSET_Y - ARK_Y;
        fbdraw_rect_t src = {0, 0, w, bar.height}, dst = {0, y, w, bar.height};
        if(w > 0 && bar.vaddr) fbdraw_copy_rect(&bar, fb, &src, &dst);
        if(sweep < ARK_ONE) ark_box(fb, w, y, S(2), bar.height, a->accent);
    }
    const char *line = a->params->aux_text;
    if(!line[0] || ms < 1720) return;
    const lv_font_t *font = font_get(FONT_BODY, 14);
    for(int i = 0; *line; ++i){
        int y = OVERLAY_ARKNIGHTS_AUX_TEXT_OFFSET_Y + i * S(14);
        if(y >= OVERLAY_HEIGHT + S(4)) break;
        int start = 1720 + i * 240;
        int reveal = ark_out(ark_phase(ms, start, LV_MIN(start + 800, PASS_END_MS)));
        if(!reveal) break;
        const char *end = strchr(line, '\n');
        size_t n = end ? (size_t)(end - line) : strlen(line);
        char text[sizeof(a->params->aux_text)];
        memcpy(text, line, n);
        text[n] = 0;
        int width = reveal == ARK_ONE ? ARK_W : ark_text_width(text, font);
        ark_text(fb, y, text, ark_scale(width, reveal), font);
        if(!end) break;
        line = end + 1;
    }
}

static void pass_draw(pass_scan_t *a, int prev){
    fbdraw_fb_t fb = ark_surface(a->overlay->overlay_buf.vaddr, OVERLAY_WIDTH, OVERLAY_HEIGHT);
    int ms = LV_MIN(a->elapsed_us / 1000, PASS_END_MS);
    if(a->card.art.vaddr){
        pass_card_draw(&a->card, fb.vaddr, ark_panel, sizeof(ark_panel), a->elapsed_us/1000, prev, -1);
        return;
    }
    if(prev < 0) memset(fb.vaddr, 0, OVERLAY_BUF_BYTES);
#if OVERLAY_USE_C8
    if(prev < PASS_END_MS){
        // 扫光会改变 Logo 边缘的混色与命中顺序。每帧使用相同起点，菜单返回时颜色才一致。
        c8pal_reset_opaque_cache();
        c8pal_index(0xffffffff);
        c8pal_index(0xff000000);
        c8pal_index(a->accent);
    }
#endif
    ark_edges(a, &fb, ms, prev);
    if(prev < ARK_BARCODE_END) ark_barcode(a, &fb, ms);
    if(ms < ARK_RIGHT_END || prev >= PASS_END_MS) return;

    fbdraw_fb_t panel = ark_surface(ark_panel, ARK_W, ARK_H);
    memset(ark_panel, 0, sizeof(ark_panel));
    ark_copy(&panel, ARK_W - ARK_RIGHT_W, 0, ark_surface(a->right, ARK_RIGHT_W, ARK_RIGHT_H),
             ARK_Y, ARK_RIGHT_H - ARK_Y);
    ark_corner(a, ms);
    ark_identity(a, &panel, ms);
    ark_class(a, &panel, ms);
    ark_footer(a, &panel, ms);
    ark_copy(&fb, ARK_X, ARK_Y, panel, 0, ARK_H);
}

// 退场冻结已显示的时间点，之后只使用通行证自身缓存，素材图片可以立即卸载。
static void pass_draw_exit(pass_scan_t *a, int ms){
    fbdraw_fb_t fb = ark_surface(a->overlay->overlay_buf.vaddr, OVERLAY_WIDTH, OVERLAY_HEIGHT);
    int entered = LV_MIN(a->elapsed_us / 1000, PASS_END_MS);
    if(a->card.art.vaddr){
        pass_card_draw(&a->card, fb.vaddr, ark_panel, sizeof(ark_panel), a->elapsed_us/1000, entered, ms);
        return;
    }
    int sweep = ark_phase(ms, 0, 335);
    int edge = ark_scale(ARK_W + ARK_H / 3, ARK_ONE - sweep);
    if(sweep){
        for(int y = 0; y < ARK_H; ++y){
            int x = edge - y / 3;
            if(x >= ARK_W) continue;
            int cut = ARK_X + LV_MAX(0, x);
            ark_box(&fb, cut, ARK_Y + y, OVERLAY_WIDTH - cut, 1, 0);
            if(x <= 0 || entered < 1290) continue;
            ark_box(&fb, cut, ARK_Y + y, S(2), 1, a->accent);
            ark_box(&fb, cut + S(3), ARK_Y + y, S(1), 1, 0xffffffff);
            if(y % S(8) < S(1)) ark_box(&fb, cut + S(6), ARK_Y + y, S(4), 1, a->accent);
        }
    }

    int drop = ark_phase(ms, 80, 410);
    if(drop){
        int y = ARK_LEFT_H + ark_scale(OVERLAY_HEIGHT - ARK_LEFT_H, drop);
        ark_box(&fb, 0, ARK_LEFT_H, ARK_X, y - ARK_LEFT_H, 0);
        if(drop < ARK_ONE && entered >= 760){
            ark_box(&fb, 0, y - S(3), ARK_BAR_W + S(7), S(3), a->accent);
            ark_box(&fb, 0, y - S(1), ARK_BAR_W + S(7), S(1), 0xffffffff);
        }
    }

    int right = ark_phase(ms, 95, 425);
    if(right){
        int y = ark_scale(ARK_Y, ARK_ONE - right);
        ark_box(&fb, OVERLAY_WIDTH - ARK_RIGHT_W, y, ARK_RIGHT_W, ARK_Y - y, 0);
        if(y && entered >= ARK_RIGHT_END) ark_box(&fb, OVERLAY_WIDTH - S(22), y, S(22), S(2), a->accent);
    }
    int left = ark_phase(ms, 155, UI_LAYER_ANIMATION_DURATION / 1000);
    if(left){
        int y = ark_scale(ARK_LEFT_H + S(32), ARK_ONE - left);
        int first = LV_MAX(0, y - S(32));
        for(int row = first; row < LV_MIN(y, ARK_LEFT_H); ++row){
            int x = (y - row) * 2;
            int end = row < ARK_Y ? ARK_LEFT_W : ARK_X;
            ark_box(&fb, x, row, end - x, 1, 0);
            if(entered >= ARK_LEFT_END) ark_box(&fb, x, row, S(2), 1, a->accent);
        }
        if(y < ARK_LEFT_H) ark_box(&fb, 0, y, ARK_X, ARK_LEFT_H - y, 0);
        if(y < ARK_Y) ark_box(&fb, ARK_X, y, ARK_LEFT_W - ARK_X, ARK_Y - y, 0);
    }
}

static void pass_timer_cb(void *userdata, bool is_last);

static bool pass_start_timer_locked(overlay_t *overlay){
    prts_timer_handle_t timer;
    if(prts_timer_create(&timer, 0, PASS_STEP_US, -1, pass_timer_cb, overlay) != 0)
        return false;
    overlay->overlay_timer_handle = timer;
    return true;
}

bool overlay_opinfo_start_exit(overlay_t *overlay){
    pthread_mutex_lock(&overlay->foreground_lock);
    pass_scan_t *a = current_pass;
    bool start = a && a->overlay == overlay && a->params && overlay->opinfo == a->params &&
                 !overlay->ui_owned && !overlay->request_abort;
    if(start && !overlay->overlay_timer_handle)
        start = pass_start_timer_locked(overlay);
    if(start){
        overlay->opinfo = NULL;
        a->params = NULL;
        a->start_us = get_mono_us();
        a->exit_generation = overlay->foreground_generation;
    }
    pthread_mutex_unlock(&overlay->foreground_lock);
    return start;
}

static void pass_stop_locked(overlay_t *overlay){
    prts_timer_cancel(overlay->overlay_timer_handle);
    overlay->overlay_timer_handle = 0;
    overlay->overlay_used = 0;
    pass_card_release(&current_pass->card);
    current_pass = NULL;
    pthread_cond_broadcast(&overlay->worker_done);
}

static void pass_finish_exit_locked(pass_scan_t *a){
    overlay_t *overlay = a->overlay;
    if(!overlay->ui_owned && a->exit_generation == overlay->foreground_generation){
        memset(overlay->overlay_buf.vaddr, 0, OVERLAY_BUF_BYTES);
        drm_warpper_set_layer_coord(overlay->drm_warpper, DRM_WARPPER_LAYER_OVERLAY, 0, OVERLAY_HEIGHT);
    }
    pass_stop_locked(overlay);
}

void overlay_opinfo_finish_exit(overlay_t *overlay){
    pthread_mutex_lock(&overlay->foreground_lock);
    // 转场与最后一次绘制定时器可同时到期，先收掉旧 worker 才能复用显存和调色板。
    if(current_pass && current_pass->overlay == overlay && !current_pass->params)
        pass_finish_exit_locked(current_pass);
    pthread_mutex_unlock(&overlay->foreground_lock);
}

static void pass_worker(void *userdata, int skipped_frames){
    overlay_t *overlay = userdata;
    pass_scan_t *a = current_pass;
    if(!a || a->overlay != overlay) return;
    if(overlay->request_abort){
        pass_stop_locked(overlay);
        return;
    }
    if(!a->params){
        uint64_t elapsed = get_mono_us() - a->start_us;
        if(overlay->ui_owned || a->exit_generation != overlay->foreground_generation ||
           elapsed >= UI_LAYER_ANIMATION_DURATION)
            pass_finish_exit_locked(a);
        else
            pass_draw_exit(a, elapsed / 1000);
        return;
    }
    if(overlay->ui_owned) return;
    int prev = LV_MIN(a->elapsed_us / 1000, PASS_END_MS);
    a->elapsed_us = get_mono_us() - a->start_us;
    pass_draw(a, prev);
}

static void pass_timer_cb(void *userdata, bool is_last){
    // 通行证按绝对时间取样，偶发超时只需保留最新一次唤醒。
    overlay_worker_schedule_latest(userdata, pass_worker, userdata);
}

static bool show_pass(overlay_t *overlay, olopinfo_params_t *params, bool handoff){
    static pass_scan_t scan;
    const int plane = DRM_WARPPER_LAYER_OVERLAY;
    if(!handoff){
        layer_animation_invalidate(overlay->layer_animation, plane);
        drm_warpper_set_layer_coord(overlay->drm_warpper, plane, 0, OVERLAY_HEIGHT);
    }
    if(!apply_opinfo_palette(params)) return false;
    memset(&scan, 0, sizeof(scan));
    scan.overlay = overlay;
    scan.params = params;
    if(params->type == OPINFO_TYPE_ARKNIGHTS){
        ark_prepare(&scan);
    }else if(!pass_card_prepare(&scan.card, params)){
        log_warn("通行证素材不可用或画布分配失败");
        return true;
    }else if(params->type == OPINFO_TYPE_BLUEARCHIVE || params->profile){
        // 后续逐帧绘制、菜单恢复和退场都只依赖已缓存的索引图。
        overlay_opinfo_free_image(params);
    }
    current_pass = &scan;
    overlay->request_abort = 0;
    overlay->overlay_used = 1;
    if(!pass_start_timer_locked(overlay)){
        overlay->overlay_timer_handle = 0;
        scan.elapsed_us = OPINFO_PASS_DURATION_US;
        log_warn("通行证定时器创建失败，直接显示完整信息");
    }
    pass_draw(&scan, -1);
    bool ok = handoff ? overlay_handoff_reveal_locked(overlay)
                      : drm_warpper_set_layer_pose(overlay->drm_warpper, plane, 0, 0, 255, false) == 0;
    scan.start_us = get_mono_us() - scan.elapsed_us;
    return ok;
}

void overlay_opinfo_forget_locked(overlay_t *overlay){
    overlay->opinfo = NULL;
    if(current_pass && !overlay->overlay_timer_handle){
        pass_card_release(&current_pass->card);
        current_pass = NULL;
    }
    if(!s_engine.active){
        free(s_engine.st);
        s_engine.st = NULL;
    }
}

void overlay_opinfo_show(overlay_t *overlay, olopinfo_params_t *params){
    static olopinfo_params_t current_params;
    pthread_mutex_lock(&overlay->foreground_lock);
    // 干员目录允许原地重排；元素/图片本体到 overlay_abort 完成才会被释放。
    current_params = *params;
    params = &current_params;
    overlay->opinfo = params;
    if(params->type == OPINFO_TYPE_SPINE){
        overlay_spine_show(overlay, params);
    } else if(!overlay->ui_owned){
        if(is_pass_template(params->type)) show_pass(overlay, params, false);
        else if(params->type != OPINFO_TYPE_NONE) show_elements(overlay, params, false);
    }
    pthread_mutex_unlock(&overlay->foreground_lock);
}

bool overlay_opinfo_restore_locked(overlay_t *overlay){
    olopinfo_params_t *params = overlay->opinfo;
    if(!params || params->type == OPINFO_TYPE_NONE) return true;
    if(params->type == OPINFO_TYPE_SPINE){
        return overlay_spine_restore_locked(overlay);
    }
    if(is_pass_template(params->type) && !current_pass){
        return show_pass(overlay, params, true);
    }
    opinfo_engine_t *d = &s_engine;
    if(!is_pass_template(params->type) && !d->st){
        return show_elements(overlay, params, true);
    }
    if(!apply_opinfo_palette(params)) return false;
    fbdraw_fb_t dst = { (uint32_t *)overlay->overlay_buf.vaddr, OVERLAY_WIDTH, OVERLAY_HEIGHT, FBDRAW_OVERLAY_FMT };
    fbdraw_rect_t full = {0, 0, OVERLAY_WIDTH, OVERLAY_HEIGHT};
    if(is_pass_template(params->type)){
        pass_draw(current_pass, -1);
        bool ok = overlay_handoff_reveal_locked(overlay);
        current_pass->start_us = get_mono_us() - current_pass->elapsed_us;
        return ok;
    } else if(d->shadow){
        fbdraw_copy_rect(&d->shadow_fb, &dst, &full, &full);
    } else if(params->type == OPINFO_TYPE_IMAGE){
        fbdraw_fb_t src = {d->st[0].src_addr, d->st[0].src_w, d->st[0].src_h, d->st[0].src_fmt};
        fbdraw_rect_t area = {0, 0, src.width, src.height};
        fbdraw_copy_rect(&src, &dst, &area, &d->st[0].content);
    } else {
        // 一次性 custom 已释放画布，只保留最终元素状态，重建完成便交还临时内存。
        d->shadow_fb.vaddr = calloc((size_t)OVERLAY_WIDTH * OVERLAY_HEIGHT, sizeof(uint32_t));
        if(!d->shadow_fb.vaddr) return false;
        for(int i = 0; i < d->count; i++)
            if(d->st[i].visible) el_draw(d, i);
        fbdraw_copy_rect(&d->shadow_fb, &dst, &full, &full);
        free(d->shadow_fb.vaddr);
        d->shadow_fb.vaddr = NULL;
    }
    return overlay_handoff_reveal_locked(overlay);
}

// ============================================================================
// 用户图片加载/释放
// ============================================================================

#if OVERLAY_USE_C8
// 用户图量化进颜色池(就地改写像素为量化展开,绘制路径不感知)。
// 只在 load 阶段调用,绝不上传——旧 overlay 可能还在播退场动画,
// 上传统一推迟到 show 入口(层已离屏)。
static void pool_quantize_image(olopinfo_params_t* params, int pool_cap,
                                const char* path, uint32_t* px, int w, int h, int quota)
{
    if(!px) return;
    int remain = pool_cap - params->c8_pool_n;
    if(quota > remain) quota = remain;
    if(quota < 2){
        log_warn("opinfo c8 pool exhausted, %s falls back to LUT nearest", path);
        return;
    }
    uint32_t tmp[254];
    int n = c8pal_load_or_quantize(path, px, w, h, quota, tmp);
    if(n > 0)
        c8pal_pool_add(params->c8_pool, &params->c8_pool_n, pool_cap, tmp, n);
}
#endif

void overlay_opinfo_load_image(olopinfo_params_t* params){
    params->c8_pool_n = 0;
    if(params->type == OPINFO_TYPE_BLUEARCHIVE || params->type == OPINFO_TYPE_ENDFIELD || params->profile)
        pass_card_palette(params);
    if(params->type == OPINFO_TYPE_ARKNIGHTS || params->type == OPINFO_TYPE_ENDFIELD){
        load_img_assets(params->class_path, &params->class_addr, &params->class_w, &params->class_h);
        load_img_assets(params->logo_path, &params->logo_addr, &params->logo_w, &params->logo_h);
        // class/logo 也是用户图，旧素材同样按基准放大
        if(params->class_addr){
            imgscale_rescale_nn_rgba(&params->class_addr, &params->class_w, &params->class_h, params->src_upscale, params->src_downscale);
        }
        if(params->logo_addr){
            imgscale_rescale_nn_rgba(&params->logo_addr, &params->logo_w, &params->logo_h, params->src_upscale, params->src_downscale);
        }
#if OVERLAY_USE_C8
        // theme ramp 先入池(corner fade 的半透明落点),再量化两张用户图
        c8pal_pool_add_ramp(params->c8_pool, &params->c8_pool_n, C8PAL_DYN_QUOTA,
                            params->color | 0xFF000000, C8PAL_THEME_RAMP_LEVELS);
        pool_quantize_image(params, C8PAL_DYN_QUOTA, params->class_path,
                            params->class_addr, params->class_w, params->class_h,
                            C8PAL_QUOTA_CLASS);
        pool_quantize_image(params, C8PAL_DYN_QUOTA, params->logo_path,
                            params->logo_addr, params->logo_w, params->logo_h,
                            C8PAL_QUOTA_AKLOGO);
#endif
        log_debug("loaded class: %s, w: %d, h: %d", params->class_path, params->class_w, params->class_h);
        log_debug("loaded logo: %s, w: %d, h: %d", params->logo_path, params->logo_w, params->logo_h);
        return;
    }

#if OVERLAY_USE_C8
    const int pool_cap = (params->type == OPINFO_TYPE_IMAGE) ? C8PAL_IMAGE_QUOTA
                                                             : C8PAL_DYN_QUOTA;
    // custom: 元素色先入池(数量小,保色相优先)。前几个唯一色带 alpha ramp
    // (文字 AA/FADE 的半透明落点),其余只写 opaque;黑/白烘焙段已有,跳过
    if(params->type == OPINFO_TYPE_CUSTOM){
        int ramps = 0;
        for(int i = 0; i < params->element_count; i++){
            uint32_t c = params->elements[i].color | 0xFF000000;
            if(c == 0xFFFFFFFF || c == 0xFF000000) continue;
            int known = 0;
            for(int j = 0; j < params->c8_pool_n; j++){
                if(params->c8_pool[j] == c){ known = 1; break; }
            }
            if(known) continue;
            if(ramps < C8PAL_COLOR_RAMPS_MAX){
                c8pal_pool_add_ramp(params->c8_pool, &params->c8_pool_n, pool_cap,
                                    c, C8PAL_COLOR_RAMP_LEVELS);
                ramps++;
            } else {
                c8pal_pool_add(params->c8_pool, &params->c8_pool_n, pool_cap, &c, 1);
            }
        }
    }
#endif

    for(int i = 0; i < params->element_count; i++){
        olopinfo_element_t* el = &params->elements[i];
        if(el->type != OPINFO_EL_IMAGE || el->cacheasset_id >= 0 || !el->image_path[0]){
            continue;
        }
        load_img_assets(el->image_path, &el->image_addr, &el->image_w, &el->image_h);
        if(el->image_addr){
            imgscale_rescale_nn_rgba(&el->image_addr, &el->image_w, &el->image_h, params->src_upscale, params->src_downscale);
        }
#if OVERLAY_USE_C8
        pool_quantize_image(params, pool_cap, el->image_path,
                            el->image_addr, el->image_w, el->image_h,
                            (params->type == OPINFO_TYPE_CUSTOM || params->academy || params->profile) ?
                            C8PAL_QUOTA_CUSTOM_IMG : pool_cap);
#endif
        log_debug("loaded opinfo image: %s, w: %d, h: %d", el->image_path, el->image_w, el->image_h);
    }
}

void overlay_opinfo_free_image(olopinfo_params_t* params){
    if(params->type == OPINFO_TYPE_ARKNIGHTS || params->type == OPINFO_TYPE_ENDFIELD){
        if(params->class_addr){
            free(params->class_addr);
            params->class_addr = NULL;
            log_debug("freed class: %s", params->class_path);
        }
        if(params->logo_addr){
            free(params->logo_addr);
            params->logo_addr = NULL;
            log_debug("freed logo: %s", params->logo_path);
        }
        return;
    }
    for(int i = 0; i < params->element_count; i++){
        olopinfo_element_t* el = &params->elements[i];
        if(el->image_addr){
            free(el->image_addr);
            el->image_addr = NULL;
            log_debug("freed opinfo image: %s", el->image_path);
        }
    }
}

void overlay_opinfo_free_elements(olopinfo_params_t* params){
    overlay_opinfo_free_image(params);
    free(params->academy);
    params->academy = NULL;
    free(params->profile);
    params->profile = NULL;
    free(params->elements);
    params->elements = NULL;
    params->element_count = 0;
}
