#include "screen_confirm.h"

#include <string.h>

#include "app_leave.h"
#include "config.h"
#include "screen_common.h"
#include "screen_manager.h"
#include "styles.h"
#include "ui_metrics.h"
#include "ui_screens/ui_plane.h"
#include "icons.h"
#include "dialog_controls.h"

enum { RAIL_X = 296, RAIL_Y = 112, RAIL_W = 48, RAIL_H = 240 };

static struct {
    lv_obj_t *panel;
    lv_obj_t *head;
    lv_obj_t *title;
    lv_obj_t *slide_root, *track, *fill;
    hf_menu_item_t cancel, proceed;
    bool shutdown;
    int slide;
    char h[64];
    char t[128];
    bool t_large;   // 第二行字号 (show_impl 记录,create 懒建时也要按它应用)
    void (*on_proceed)(void);
    void (*on_cancel)(void);
} self;
static bool s_touch;
static bool s_buttons = true;
static bool slide_returning;
static bool slide_committed;

static lv_obj_t *plain(lv_obj_t *parent, int x, int y, int w, int h)
{
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(obj, S(x), S(y));
    lv_obj_set_size(obj, S(w), S(h));
    return obj;
}

static void apply_slide(int progress)
{
    if (progress < 0) progress = 0;
    if (progress > 255) progress = 255;
    if (progress == self.slide && self.fill) return;
    self.slide = progress;
    if (self.fill) lv_obj_set_height(self.fill, S(RAIL_H) * progress / 255);
    ui_plane_dim(progress);
}

static void slide_exec(void *var, int32_t value)
{
    (void)var;
    apply_slide((int)value);
}

static void slide_done(lv_anim_t *anim)
{
    (void)anim;
    slide_returning = false;
}

static void update_layout(void)
{
    if (!self.title) return;
    lv_label_set_text(self.head, self.h);
    lv_label_set_text(self.title, self.t);
    lv_obj_set_style_text_font(self.title, font_get(FONT_BODY, self.t_large ? UI_FONT_BODY : UI_FONT_UI), 0);
    bool slide = self.shutdown && s_touch;
    lv_obj_set_flag(self.cancel.row, LV_OBJ_FLAG_HIDDEN, self.shutdown);
    lv_obj_set_flag(self.proceed.row, LV_OBJ_FLAG_HIDDEN, self.shutdown);
    lv_obj_set_flag(self.panel, LV_OBJ_FLAG_HIDDEN, slide);
    if (self.slide_root) lv_obj_set_flag(self.slide_root, LV_OBJ_FLAG_HIDDEN, !slide);
    if (self.shutdown) {
        lv_group_remove_obj(self.cancel.row);
        lv_group_remove_obj(self.proceed.row);
    }
    lv_obj_update_layout(self.head);
    int desc_y = LV_MAX(S(46), S(15) + lv_obj_get_height(self.head) + S(9));
    lv_obj_set_y(self.title, desc_y);
    lv_obj_update_layout(self.title);
    int height = LV_MAX(S(78), desc_y + lv_obj_get_height(self.title) + S(15));
    int first = S(dialog_choices_top(2));
    int below = first + S(UI_MENU_ROW_STEP + UI_MENU_ROW_HEIGHT + 12);
    // 常规标题和说明贴在选项上方；很长的站点或账户使用下方更大的空间。
    int y = first - S(12) - height;
    if (self.shutdown) {
        height = S(216);
        y = S(408);
    } else if (y < S(40)) {
        y = below;
        height = LV_MIN(height, S(UI_BASE_HEIGHT - 16) - y);
    }
    lv_obj_set_y(self.panel, y);
    lv_obj_set_height(self.panel, height);
}

static void update_shutdown_text(void)
{
    if (!s_touch)
        lv_strlcpy(self.t, s_buttons ? "按3确认关机\n按电源键取消" : "按电源键取消", sizeof(self.t));
    update_layout();
}

static void focus_choices(void)
{
    lv_group_t *g = screens_group();
    if (!g) return;
    lv_group_remove_all_objs(g);
    lv_group_set_editing(g, false);
    if (!self.shutdown) {
        lv_group_add_obj(g, self.cancel.row);
        lv_group_add_obj(g, self.proceed.row);
        lv_group_focus_obj(self.cancel.row);
    }
}

static void focus_cb(lv_event_t *e)
{
    (void)e;
    focus_choices();
}

static void reset_slide(void)
{
    lv_anim_delete(&self, slide_exec);
    slide_returning = false;
    slide_committed = false;
    self.slide = 0;
    if (self.fill) lv_obj_set_height(self.fill, 0);
}

static void dismiss_cancel(void)
{
    void (*cb)(void) = self.on_cancel;
    bool restore = self.shutdown;
    reset_slide();
    if (restore) ui_plane_dim(0);
    self.on_cancel = NULL;
    self.on_proceed = NULL;
    self.shutdown = false;
    screen_show(SCREEN_SPINNER);
    if (cb) cb();
}

static void on_cancel(lv_event_t *e)
{
    (void)e;
    if (self.shutdown) return;
    dismiss_cancel();
}
static void on_proceed(lv_event_t *e)
{
    (void)e;
    if (self.shutdown) return;
    void (*cb)(void) = self.on_proceed;
    self.on_cancel = NULL;
    self.on_proceed = NULL;
    screen_show(SCREEN_SPINNER);
    if (cb) cb();
}

lv_obj_t *screen_confirm_create(void)
{
    lv_obj_t *root = ui_screen_root_bare();
    lv_obj_add_event_cb(root, focus_cb, LV_EVENT_SCREEN_LOAD_START, NULL);
    self.panel = hf_panel(root, 16, 0, 332, 120, 241);
    dialog_icon(self.panel, UI_ICON_TRIANGLE_EXCLAMATION);
    self.head = hf_label(self.panel, 56, 15, 260, UI_FONT_HEAD, self.h);
    self.title = hf_label(self.panel, 15, 46, 300, UI_FONT_UI, self.t);
    lv_label_set_long_mode(self.title, LV_LABEL_LONG_WRAP);
    dialog_choice_create(&self.cancel, root, "取消", on_cancel, NULL);
    dialog_choice_create(&self.proceed, root, "确定", on_proceed, NULL);
    self.slide_root = plain(root, 0, 0, UI_BASE_WIDTH, UI_BASE_HEIGHT);
    self.track = plain(self.slide_root, RAIL_X, RAIL_Y, RAIL_W, RAIL_H);
    lv_obj_set_style_bg_color(self.track, ui_color(UI_C_SURFACE), 0);
    lv_obj_set_style_bg_opa(self.track, 180, 0);
    lv_obj_set_style_border_width(self.track, S(1), 0);
    lv_obj_set_style_border_color(self.track, ui_color(UI_C_NEUTRAL), 0);
    self.fill = plain(self.track, 0, 0, RAIL_W, 0);
    lv_obj_set_style_bg_color(self.fill, ui_color(UI_C_ACCENT), 0);
    lv_obj_set_style_bg_opa(self.fill, LV_OPA_COVER, 0);
    lv_obj_t *mark = hf_label_unclipped(self.track, 0, 0, RAIL_W, UI_FONT_TITLE, "下\n滑\n关\n机");
    lv_obj_set_style_text_align(mark, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_line_space(mark, lv_obj_get_style_text_line_space(mark, 0) + S(16), 0);
    lv_obj_align(mark, LV_ALIGN_CENTER, 0, 0);
    lv_obj_add_flag(self.slide_root, LV_OBJ_FLAG_HIDDEN);
    int first = dialog_choices_top(2);
    hf_menu_item_place(&self.cancel, first, 1);
    hf_menu_item_place(&self.proceed, first + UI_MENU_ROW_STEP, 2);
    update_layout();

    return root;
}

void screen_confirm_show(const char *title, void (*proceed)(void))
{
    screen_confirm_show2("=PRTS二次确认=", title ? title : "确认操作?", proceed, NULL);
}

static void show_impl(const char *head, const char *desc,
                      void (*proceed)(void), void (*cancel)(void), bool desc_large)
{
    if (screen_confirm_is_shutdown()) return;
    self.shutdown = false;
    lv_strlcpy(self.h, head ? head : "=PRTS二次确认=", sizeof(self.h));
    lv_strlcpy(self.t, desc ? desc : "确认操作?", sizeof(self.t));
    self.t_large = desc_large;
    self.on_proceed = proceed;
    self.on_cancel = cancel;
    update_layout();
    dialog_show(SCREEN_CONFIRM, self.panel, focus_choices);
}

void screen_confirm_show2(const char *head, const char *desc,
                          void (*proceed)(void), void (*cancel)(void))
{
    show_impl(head, desc, proceed, cancel, true);
}

void screen_confirm_show_uix(const char *head, const char *desc,
                             void (*proceed)(void), void (*cancel)(void))
{
    show_impl(head, desc, proceed, cancel, false);
}

void screen_confirm_escape(void)
{
    if (self.shutdown) return;
    dismiss_cancel();
}

bool screen_confirm_is_shutdown(void)
{
    return self.shutdown && screens_current() == SCREEN_CONFIRM;
}

void screen_confirm_show_shutdown(void (*proceed)(void), void (*cancel)(void))
{
    if (screen_confirm_is_shutdown()) return;
    reset_slide();
    self.shutdown = true;
    self.t_large = false;
    self.on_proceed = proceed;
    self.on_cancel = cancel;
    lv_strlcpy(self.h, "确定要关机吗？", sizeof(self.h));
    update_shutdown_text();
    screen_show(SCREEN_CONFIRM);
    if (screens_group()) lv_group_remove_all_objs(screens_group());
}

void screen_confirm_set_input_sources(bool touch, bool buttons)
{
    if (s_touch == touch && s_buttons == buttons) return;
    s_touch = touch;
    s_buttons = buttons;
    if (self.shutdown) update_shutdown_text();
}

void screen_confirm_shutdown_proceed(void)
{
    if (!screen_confirm_is_shutdown() || slide_committed) return;
    slide_committed = true;
    lv_anim_delete(&self, slide_exec);
    slide_returning = false;
    if (!s_touch && self.title) lv_label_set_text(self.title, "正在关机");
    app_leave(self.slide < 0 ? 0 : self.slide, EXITCODE_SHUTDOWN);
}

void screen_confirm_shutdown_slide(int progress)
{
    if (!screen_confirm_is_shutdown() || slide_committed) return;
    if (progress < 0) progress = 0;
    if (progress > 255) progress = 255;
    if (progress == 0) {
        if (self.slide == 0 || slide_returning) return;
        slide_returning = true;
        lv_anim_t anim;
        lv_anim_init(&anim);
        lv_anim_set_var(&anim, &self);
        lv_anim_set_exec_cb(&anim, slide_exec);
        lv_anim_set_values(&anim, self.slide, 0);
        lv_anim_set_duration(&anim, 160);
        lv_anim_set_path_cb(&anim, lv_anim_path_ease_out);
        lv_anim_set_completed_cb(&anim, slide_done);
        lv_anim_start(&anim);
        return;
    }
    if (slide_returning) {
        slide_returning = false;
        lv_anim_delete(&self, slide_exec);
    }
    apply_slide(progress);
}

void screen_confirm_shutdown_cancel(void)
{
    if (slide_committed) return;
    if (screen_confirm_is_shutdown()) dismiss_cancel();
}
