#include "screen_lockhint.h"

#include <stdio.h>

#include "screen_common.h"
#include "styles.h"
#include "ui/ui_theme.h"
#include "ui_metrics.h"
#include "ui/font_registry.h"
#include "icons.h"

#define BAND_H   100   // 提示条高 (基准单位, 与 config.h 的 UI_LOCKHINT_Y 对应)
#define ARC_SIZE 72
#define ARC_Y    14
#define ARC_X    14
#define TEXT_X   98

static struct {
    lv_obj_t *arc;
    lv_obj_t *icon;
    lv_obj_t *title;
    lv_obj_t *desc;
    char desc_buf[64];
} self;

// 屏未建时先把状态记下来，create 末尾统一应用 (懒建屏)。
static bool     s_notice;
static bool     s_interrupted;
static bool     s_holding;
static uint32_t s_elapsed;
static uint32_t s_hold_ms = 3000;

static void apply_state(void)
{
    int32_t pct = 0;

    if (s_notice) {
        if (self.desc)  lv_label_set_text(self.desc, "长按 KEY1 可解除锁定");
        if (self.title) lv_label_set_text(self.title, "已锁定");
    } else if (s_interrupted) {
        if (self.title) lv_label_set_text(self.title, "解锁中断");
        if (self.desc)  lv_label_set_text(self.desc, "请重新长按 KEY1");
    } else {
        if (self.title) lv_label_set_text(self.title, "按键已锁定");
        if (s_holding) {
            uint32_t e = s_elapsed > s_hold_ms ? s_hold_ms : s_elapsed;
            pct = (int32_t)(e * 100u / (s_hold_ms ? s_hold_ms : 1u));
            snprintf(self.desc_buf, sizeof(self.desc_buf), "按住不放 %.1f / %.1f 秒",
                     (double)e / 1000.0, (double)s_hold_ms / 1000.0);
        } else {
            snprintf(self.desc_buf, sizeof(self.desc_buf), "再次长按 KEY1 解除锁定");
        }
        if (self.desc) lv_label_set_text(self.desc, self.desc_buf);
    }
    if (self.arc) lv_arc_set_value(self.arc, pct);
}

lv_obj_t *screen_lockhint_create(void)
{
    lv_obj_t *root = ui_screen_root();
    add_style_fill(root, UI_SEM_PRIMARY);
    // 只画顶部一条：UI 平面滑到 UI_LOCKHINT_Y 时，露出的正是屏幕下侧这一条。
    lv_obj_set_size(root, S(UI_BASE_WIDTH), S(BAND_H));

    // 圆环 (按下时长) + 环心锁图标
    self.arc = lv_arc_create(root);
    lv_obj_set_pos(self.arc, S(ARC_X), S(ARC_Y));
    lv_obj_set_size(self.arc, S(ARC_SIZE), S(ARC_SIZE));
    lv_arc_set_bg_angles(self.arc, 0, 360);
    lv_arc_set_rotation(self.arc, 0);
    lv_arc_set_range(self.arc, 0, 100);
    lv_arc_set_value(self.arc, 0);
    lv_obj_set_style_arc_width(self.arc, S(8), LV_PART_INDICATOR | LV_STATE_DEFAULT);
    lv_obj_set_style_arc_width(self.arc, S(8), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_set_style_arc_color(self.arc, ui_color(UI_C_ON_ACCENT),
                               LV_PART_INDICATOR | LV_STATE_DEFAULT);
    lv_obj_set_style_arc_color(self.arc, ui_color(UI_C_MUTED),
                               LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_set_style_bg_opa(self.arc, LV_OPA_TRANSP, LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_set_style_border_width(self.arc, 0, LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_remove_style(self.arc, NULL, LV_PART_KNOB);
    lv_obj_remove_flag(self.arc, LV_OBJ_FLAG_CLICKABLE);

    self.icon = lv_label_create(root);
    lv_obj_set_style_text_font(self.icon, font_get(FONT_ICON, 34),
                               LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_label_set_text(self.icon, UI_ICON_LOCK);
    lv_obj_align_to(self.icon, self.arc, LV_ALIGN_CENTER, 0, 0);

    // 文案沿用原版 warning/confirm 的"大字标题 + 小字说明"两行结构
    self.title = lv_label_create(root);
    lv_obj_set_pos(self.title, S(TEXT_X), S(16));
    add_style_label_large(self.title);
    lv_label_set_text(self.title, "按键已锁定");

    self.desc = lv_label_create(root);
    lv_obj_set_pos(self.desc, S(TEXT_X), S(52));
    lv_obj_set_width(self.desc, S(UI_BASE_WIDTH - TEXT_X - 12));
    add_style_label_small(self.desc);
    lv_label_set_text(self.desc, "再次长按 KEY1 解除锁定");

    apply_state();
    return root;
}

void screen_lockhint_set_state(bool holding, uint32_t elapsed_ms, uint32_t hold_ms)
{
    s_notice = false;
    s_interrupted = false;
    s_holding = holding;
    s_elapsed = elapsed_ms;
    if (hold_ms) s_hold_ms = hold_ms;
    if (self.desc) apply_state();
}

void screen_lockhint_set_notice(void)
{
    s_notice = true;
    s_interrupted = false;
    s_holding = false;
    s_elapsed = 0;
    if (self.desc) apply_state();
}

void screen_lockhint_set_interrupted(void)
{
    s_notice = false;
    s_interrupted = true;
    s_holding = false;
    s_elapsed = 0;
    if (self.desc) apply_state();
}
