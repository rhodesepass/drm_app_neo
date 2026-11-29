#pragma once
#include "ui_screens/handoff.h"
#include "ui_screens/screen_manager.h"
#include "ui/font_registry.h"
#include "ui_metrics.h"

static inline lv_obj_t *dialog_icon(lv_obj_t *panel, const char *glyph)
{
    lv_obj_t *icon = hf_label(panel, 14, 13, 38, 26, glyph);
    lv_obj_set_style_text_font(icon, font_get(FONT_ICON, 24), 0);
    lv_obj_set_style_text_color(icon, hf_color(UI_C_ACCENT), 0);
    return icon;
}

static inline int dialog_choices_top(int count)
{
    int height = count ? (count - 1) * UI_MENU_ROW_STEP + UI_MENU_ROW_HEIGHT : 0;
    return UI_TOUCH_TOP + (UI_TOUCH_HEIGHT - height) / 2;
}

static inline void dialog_show(screen_id_t id, lv_obj_t *panel, void (*focus_choices)(void))
{
    // 收起动画期间同类请求可能重用仍在显示的根对象，LVGL 此时不会再发 LOAD_START。
    bool already_loaded = panel && lv_obj_get_screen(panel) == lv_screen_active();
    screen_show(id);
    if (already_loaded) focus_choices();
}

static inline void dialog_choice_focus(lv_event_t *event)
{
    hf_menu_item_t *item = lv_event_get_user_data(event);
    if (item->row == lv_event_get_target(event))
        hf_menu_item_select(item, lv_event_get_code(event) == LV_EVENT_FOCUSED);
}

static inline void dialog_choice_create(hf_menu_item_t *item, lv_obj_t *root,
                                        const char *text, lv_event_cb_t cb, void *data)
{
    hf_menu_item_create(item, root, UI_MENU_X, text);
    lv_obj_add_flag(item->row, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(item->row, dialog_choice_focus, LV_EVENT_FOCUSED, item);
    lv_obj_add_event_cb(item->row, dialog_choice_focus, LV_EVENT_DEFOCUSED, item);
    lv_obj_add_event_cb(item->row, cb, LV_EVENT_PRESSED, data);
}
