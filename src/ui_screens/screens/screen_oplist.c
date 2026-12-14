#include "screen_oplist.h"
#include "screen_catalog.h"
#include "screen_common.h"
#include "dialog_controls.h"
#include "ui_screens/handoff.h"
#include "ui_screens/screen_manager.h"
#include "ui_screens/ui_backend.h"
#include "ui_metrics.h"
#include <stdio.h>
#include <string.h>

enum {
    APP_ROWS = 5, OPERATOR_ROWS = 4, MAX_SLOTS = APP_ROWS + 2,
    ROW_HEIGHT = 60, ROW_GAP = 2, ROW_STEP = ROW_HEIGHT + ROW_GAP, ICON_SIZE = 36,
};

#define ROW_STATE_EXT_ONLY LV_STATE_USER_1
#define ROW_STATE_DIVIDER  LV_STATE_USER_2

typedef struct {
    lv_obj_t *row, *icon, *name, *mark;
} catalog_slot_t;

typedef enum {
    CHOICE_MOVE, CHOICE_DELETE, CHOICE_AUTOSTART, CHOICE_CANCEL, CHOICE_CONFIRM_DELETE,
} catalog_action_t;

typedef struct {
    hf_menu_item_t item;
    catalog_action_t action;
    bool enabled;
} catalog_choice_t;

typedef struct {
    bool applications, selection_pending;
    bool reordering, order_changed;
    bool target_sd;
    uuid_t target_uuid;
    int selected, first, visible, count, playing;
    int states[MAX_SLOTS];
    uint32_t last_poll;
    catalog_slot_t slots[MAX_SLOTS];
    lv_obj_t *track, *icon, *title, *desc, *meta, *counter;
    lv_obj_t *root, *dialog;
    catalog_choice_t choices[4];
    int choice, choice_count;
    const char *notice;
} catalog_t;

static catalog_t operators, apps;
static int remembered[2] = { -1, 0 };

static void finish_reorder(catalog_t *s)
{
    if (s->order_changed) ui_backend_catalog_save_order(s->applications);
    s->reordering = false;
    s->order_changed = false;
}

typedef struct {
    const char *name, *desc, *icon, *format, *version, *kind;
    bool sd, extension_only;
    uuid_t uuid;
    bool deletable;
    ui_app_state_t state;
    ui_app_autostart_t autostart;
    ui_op_entry_t op;
} entry_t;

static bool get_entry(bool applications, int index, entry_t *entry)
{
    if (applications) {
        ui_app_entry_t e;
        if (!ui_backend_applist_get(index, &e)) return false;
        *entry = (entry_t){.name=e.name, .desc=e.desc, .icon=e.logo_path, .version=e.version,
                          .kind=e.kind, .sd=e.sd, .extension_only=e.extension_only,
                          .state=e.state, .uuid=e.uuid, .deletable=e.deletable, .autostart=e.autostart};
    } else {
        if (!ui_backend_oplist_get(index, &entry->op)) return false;
        entry->name = entry->op.name;
        entry->desc = entry->op.desc;
        entry->icon = entry->op.logo_path;
        entry->format = entry->op.res;
        entry->sd = entry->op.sd;
        entry->extension_only = false;
        entry->state = UI_APP_STOPPED;
        entry->autostart = UI_APP_AUTOSTART_UNAVAILABLE;
        entry->uuid = entry->op.uuid;
        entry->deletable = entry->op.deletable;
    }
    return true;
}

static bool set_text(lv_obj_t *obj, const char *text)
{
    if (!strcmp(lv_label_get_text(obj), text)) return false;
    lv_label_set_text(obj, text);
    return true;
}

static void set_icon(lv_obj_t *icon, const char *path)
{
    if (!path || !*path) {
        lv_obj_add_flag(icon, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    const char *old = lv_image_get_src(icon);
    if (!old || strcmp(old, path)) lv_image_set_src(icon, path);
    lv_obj_remove_flag(icon, LV_OBJ_FLAG_HIDDEN);
}

static lv_obj_t *make_icon(lv_obj_t *parent, int x, int y, int size)
{
    lv_obj_t *icon = lv_image_create(parent);
    lv_obj_set_pos(icon, S(x), S(y));
    lv_obj_set_size(icon, S(size), S(size));
    lv_image_set_inner_align(icon, LV_IMAGE_ALIGN_CONTAIN);
    return icon;
}

static void translate(void *obj, int32_t y)
{
    lv_obj_set_style_translate_y(obj, y, 0);
}

static void draw_ext_divider(lv_event_t *event)
{
    lv_obj_t *row = lv_event_get_target_obj(event);
    if (!lv_obj_has_state(row, ROW_STATE_DIVIDER)) return;
    lv_area_t area;
    lv_obj_get_coords(row, &area);
    lv_area_t bar = { area.x1, area.y1, area.x2, area.y1 + S(2) - 1 };
    lv_draw_rect_dsc_t dsc;
    lv_draw_rect_dsc_init(&dsc);
    dsc.bg_color = hf_color(UI_C_MUTED);
    dsc.bg_opa = LV_OPA_COVER;
    lv_draw_rect(lv_event_get_layer(event), &dsc, &bar);
}

static void refresh(catalog_t *s, bool animate)
{
    int count_available = s->applications ? ui_backend_applist_count() : ui_backend_oplist_count();
    if (count_available < 0) return;
    if (s->reordering && count_available != s->count) finish_reorder(s);
    s->selection_pending = false;
    s->count = count_available;
    s->playing = s->applications ? -1 : ui_backend_oplist_current();
    if (s->selected >= s->count) s->selected = s->count - 1;
    if (s->selected < 0) s->selected = 0;
    remembered[s->applications] = s->selected;
    int first = s->selected - (s->visible - 1) / 2;
    if (first > s->count - s->visible) first = s->count - s->visible;
    if (first < 0) first = 0;
    int old_first = s->first;
    s->first = first;
    entry_t row_entry, selected_entry;
    bool has_selected = false;
    bool prev_valid = false, prev_ext_only = false;
    for (int i = 0; i < s->visible + 2; i++) {
        int idx = first + i - 1;
        catalog_slot_t *slot = &s->slots[i];
        entry_t *ep = (idx == s->selected) ? &selected_entry : &row_entry;
        if (idx < 0 || idx >= s->count || !get_entry(s->applications, idx, ep)) {
            lv_obj_add_flag(slot->row, LV_OBJ_FLAG_HIDDEN);
            s->states[i] = -1;
            prev_valid = false;
            continue;
        }
        if (idx == s->selected) has_selected = true;
        bool ext_only = s->applications && ep->extension_only;
        bool divider = false;
        if (ext_only && idx > 0) {
            if (prev_valid) {
                divider = !prev_ext_only;
            } else {
                entry_t prev;
                divider = get_entry(true, idx - 1, &prev) && !prev.extension_only;
            }
        }
        prev_valid = true;
        prev_ext_only = ext_only;

        lv_obj_remove_flag(slot->row, LV_OBJ_FLAG_HIDDEN);
        set_icon(slot->icon, ep->icon);
        bool selected = (idx == s->selected);
        hf_row_selected(slot->row, selected);
        if (s->applications) {
            lv_obj_set_state(slot->row, ROW_STATE_EXT_ONLY, ext_only);
            if (lv_obj_has_state(slot->row, ROW_STATE_DIVIDER) != divider) {
                lv_obj_set_state(slot->row, ROW_STATE_DIVIDER, divider);
                // ROW_STATE_DIVIDER 无对应 LVGL style 属性，状态切换时须手动标脏重绘。
                lv_obj_invalidate(slot->row);
            }
            lv_obj_set_state(slot->name, ROW_STATE_EXT_ONLY, ext_only);
            lv_obj_set_state(slot->name, LV_STATE_CHECKED, selected);
            lv_obj_set_state(slot->icon, ROW_STATE_EXT_ONLY, ext_only);
            lv_obj_set_state(slot->icon, LV_STATE_CHECKED, selected);
        }
        lv_obj_set_state(slot->row, LV_STATE_EDITED, s->reordering && selected);
        s->states[i] = s->applications ? ((int)ep->state | (ext_only ? 0x100 : 0)) : (int)ep->state;
        bool marked = s->applications ? ep->state == UI_APP_BG : s->playing == idx;
        int name_width = marked ? (s->applications ? 104 : 146) : 150;
        bool resized = lv_obj_get_style_width(slot->name, 0) != S(name_width);
        if (resized) lv_obj_set_width(slot->name, S(name_width));
        if (set_text(slot->name, ep->name) || resized)
            hf_center_label(slot->name, 54, ROW_HEIGHT / 2);
        lv_obj_set_flag(slot->mark, LV_OBJ_FLAG_HIDDEN, !marked);
    }
    if (first != old_first || !animate) {
        int32_t offset = lv_obj_get_style_translate_y(s->track, 0) + S((first - old_first) * ROW_STEP);
        lv_anim_delete(s->track, translate);
        if (animate && offset) {
            lv_anim_t a;
            lv_anim_init(&a);
            lv_anim_set_var(&a, s->track);
            lv_anim_set_exec_cb(&a, translate);
            lv_anim_set_values(&a, LV_CLAMP(-S(ROW_STEP), offset, S(ROW_STEP)), 0);
            lv_anim_set_duration(&a, 160);
            lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
            lv_anim_start(&a);
        } else translate(s->track, 0);
    }
    char count[40], meta[160];
    snprintf(count, sizeof(count), "%02d / %02d", s->count ? s->selected + 1 : 0, s->count);
    set_text(s->counter, count);
    if (!s->count || !has_selected) {
        set_icon(s->icon, NULL);
        set_text(s->title, s->applications ? "没有应用" : "没有干员");
        hf_center_label(s->title, 66, 34);
        set_text(s->desc, s->applications ? "请将应用安装到 /app/" : "请将干员素材放入 /assets/");
        set_text(s->meta, "");
        return;
    }
    set_icon(s->icon, selected_entry.icon);
    set_text(s->title, selected_entry.name);
    hf_center_label(s->title, 66, 34);
    set_text(s->desc, s->notice ? s->notice :
             s->reordering ? "排序中：上下滑动移动，轻触或长按保存。" : selected_entry.desc);
    if (s->applications)
        snprintf(meta, sizeof(meta), "版本 %s   %s · %s   %s%s", selected_entry.version, selected_entry.kind,
                 selected_entry.state == UI_APP_BG ? "运行中" : "未运行", selected_entry.sd ? "SD 卡" : "NAND",
                 selected_entry.autostart == UI_APP_AUTOSTART_ON ? " · 自启动" : "");
    else
        snprintf(meta, sizeof(meta), "%s   %s", selected_entry.format ? selected_entry.format : "未知分辨率",
                 selected_entry.sd ? "SD 卡" : "NAND");
    set_text(s->meta, meta);
}

static void loaded(lv_event_t *event)
{
    catalog_t *s = lv_event_get_user_data(event);
    lv_group_remove_all_objs(screens_group());
    refresh(s, false);
}

static void close_dialog(catalog_t *s)
{
    if (!s->dialog) return;
    lv_obj_delete(s->dialog);
    s->dialog = NULL;
}

static void unloading(lv_event_t *event)
{
    catalog_t *s = lv_event_get_user_data(event);
    if (lv_event_get_target_obj(event) != s->root) return;
    close_dialog(s);
    finish_reorder(s);
    s->notice = NULL;
}

lv_obj_t *catalog_create(bool applications)
{
    catalog_t *s = applications ? &apps : &operators;
    finish_reorder(s);
    *s = (catalog_t){.applications=applications, .visible=applications ? APP_ROWS : OPERATOR_ROWS,
                     .selected=remembered[applications]};
    if (s->selected < 0) s->selected = ui_backend_oplist_current();
    lv_obj_t *root = s->root = ui_screen_root_bare();
    lv_obj_t *window = lv_obj_create(root);
    lv_obj_remove_style_all(window);
    lv_obj_remove_flag(window, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(window, S(132), S(72));
    lv_obj_set_size(window, S(216), S(s->visible * ROW_STEP - ROW_GAP));
    s->track = lv_obj_create(window);
    lv_obj_remove_style_all(s->track);
    lv_obj_remove_flag(s->track, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_y(s->track, -S(ROW_STEP));
    lv_obj_set_size(s->track, S(216), S((s->visible + 2) * ROW_STEP));
    for (int i = 0; i < s->visible + 2; i++) {
        catalog_slot_t *slot = &s->slots[i];
        slot->row = hf_row(s->track, 0, i * ROW_STEP, 216, ROW_HEIGHT);
        slot->icon = make_icon(slot->row, 10, (ROW_HEIGHT - ICON_SIZE) / 2, ICON_SIZE);
        slot->name = hf_label(slot->row, 54, 0, 150, UI_FONT_BODY, "");
        lv_obj_set_height(slot->name, S(32));
        lv_label_set_long_mode(slot->name, LV_LABEL_LONG_DOT);
        lv_obj_set_style_outline_color(slot->row, hf_color(UI_C_WARNING), LV_STATE_CHECKED | LV_STATE_EDITED);
        lv_obj_set_style_outline_width(slot->row, S(4), LV_STATE_CHECKED | LV_STATE_EDITED);
        lv_obj_set_style_outline_pad(slot->row, -S(4), LV_STATE_CHECKED | LV_STATE_EDITED);
        if (applications) {
            lv_color_t muted = hf_color(UI_C_MUTED);
            lv_color_t ext_bg = lv_color_mix(muted, hf_color(UI_C_SURFACE), ui_theme_is_dark() ? 48 : 64);
            lv_obj_add_event_cb(slot->row, draw_ext_divider, LV_EVENT_DRAW_POST, NULL);
            lv_obj_set_style_bg_color(slot->row, ext_bg, ROW_STATE_EXT_ONLY);
            lv_obj_set_style_bg_opa(slot->row, ui_theme_is_dark() ? 225 : 245, ROW_STATE_EXT_ONLY);
            lv_obj_set_style_bg_color(slot->row, hf_color(UI_C_NEUTRAL), ROW_STATE_EXT_ONLY | LV_STATE_CHECKED);
            lv_obj_set_style_bg_opa(slot->row, ui_theme_is_dark() ? 235 : 255, ROW_STATE_EXT_ONLY | LV_STATE_CHECKED);
            lv_obj_set_style_outline_color(slot->row, muted, ROW_STATE_EXT_ONLY | LV_STATE_CHECKED);
            lv_obj_set_style_text_color(slot->name, muted, ROW_STATE_EXT_ONLY);
            lv_obj_set_style_text_color(slot->name, hf_color(UI_C_TEXT), ROW_STATE_EXT_ONLY | LV_STATE_CHECKED);
            lv_obj_set_style_image_recolor(slot->icon, muted, ROW_STATE_EXT_ONLY);
            lv_obj_set_style_image_recolor_opa(slot->icon, LV_OPA_50, ROW_STATE_EXT_ONLY);
            lv_obj_set_style_image_opa(slot->icon, 180, ROW_STATE_EXT_ONLY);
            lv_obj_set_style_image_recolor_opa(slot->icon, LV_OPA_30, ROW_STATE_EXT_ONLY | LV_STATE_CHECKED);
            lv_obj_set_style_image_opa(slot->icon, 220, ROW_STATE_EXT_ONLY | LV_STATE_CHECKED);
            slot->mark = hf_label(slot->row, 166, 0, 44, UI_FONT_META, "运行中");
            lv_obj_set_style_text_color(slot->mark, hf_color(UI_C_INFO), 0);
            lv_obj_set_style_text_align(slot->mark, LV_TEXT_ALIGN_RIGHT, 0);
            hf_center_label(slot->mark, 166, ROW_HEIGHT / 2);
        } else {
            slot->mark = hf_corner_icon(slot->row, LV_SYMBOL_PLAY);
        }
    }
    lv_obj_t *brief = hf_panel(root, 12, 452, 336, 168, ui_theme_is_dark() ? 225 : 245);
    s->icon = make_icon(brief, 15, 14, 40);
    s->title = hf_label(brief, 66, 0, 251, UI_FONT_HEAD, "");
    lv_obj_set_height(s->title, S(36));
    lv_label_set_long_mode(s->title, LV_LABEL_LONG_DOT);
    s->desc = hf_label(brief, 15, 62, 302, UI_FONT_BODY, "");
    lv_obj_set_height(s->desc, S(62));
    lv_label_set_long_mode(s->desc, LV_LABEL_LONG_DOT);
    s->meta = hf_label(brief, 15, 135, 230, UI_FONT_META, "");
    lv_obj_set_height(s->meta, S(20));
    lv_label_set_long_mode(s->meta, LV_LABEL_LONG_DOT);
    s->counter = hf_label(brief, 252, 135, 66, UI_FONT_META, "");
    lv_obj_set_style_text_align(s->counter, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_add_event_cb(root, loaded, LV_EVENT_SCREEN_LOAD_START, s);
    lv_obj_add_event_cb(root, unloading, LV_EVENT_SCREEN_UNLOAD_START, s);
    return root;
}

static int catalog_count(const catalog_t *s)
{
    return s->applications ? ui_backend_applist_count() : ui_backend_oplist_count();
}

static bool can_move_to(const catalog_t *s, const entry_t *entry, int index)
{
    if (index < 0 || index >= s->count) return false;
    if (!s->applications) return true;
    entry_t other;
    return get_entry(true, index, &other) && other.extension_only == entry->extension_only;
}

static bool selected_target(catalog_t *s, entry_t *entry)
{
    return get_entry(s->applications, s->selected, entry) &&
           entry->sd == s->target_sd &&
           !memcmp(&entry->uuid, &s->target_uuid, sizeof(entry->uuid));
}

static void show_dialog(catalog_t *s, const entry_t *entry, bool confirm);

static void choose_action(catalog_t *s, int choice)
{
    const catalog_choice_t *option = &s->choices[choice];
    if (!option->enabled) return;
    if (option->action == CHOICE_CANCEL) {
        close_dialog(s);
        return;
    }
    entry_t entry;
    if (!selected_target(s, &entry)) {
        close_dialog(s);
        s->notice = "条目已变化，请重新选择。";
    } else if (option->action == CHOICE_DELETE) {
        show_dialog(s, &entry, true);
        return;
    } else {
        close_dialog(s);
        switch (option->action) {
        case CHOICE_MOVE:
            s->reordering = true;
            break;
        case CHOICE_CONFIRM_DELETE:
            s->notice = entry.deletable &&
                ui_backend_catalog_delete(s->applications, s->selected, &s->target_uuid, s->target_sd)
                ? NULL : "无法删除，请检查条目状态。";
            break;
        case CHOICE_AUTOSTART: {
            bool enable = entry.autostart == UI_APP_AUTOSTART_OFF;
            bool ok = entry.autostart != UI_APP_AUTOSTART_UNAVAILABLE &&
                ui_backend_applist_set_autostart(s->selected, &s->target_uuid, enable);
            s->notice = !ok ? "无法保存开机自启动设置。" :
                enable ? "已设为开机自启动。" : "已取消开机自启动。";
            break;
        }
        default:
            break;
        }
    }
    s->selection_pending = true;
}

static void choice_clicked(lv_event_t *event)
{
    catalog_t *s = lv_event_get_user_data(event);
    lv_obj_t *row = lv_event_get_target_obj(event);
    for (int i = 0; i < s->choice_count; ++i)
        if (row == s->choices[i].item.row) {
            choose_action(s, i);
            return;
        }
}

static void focus_choice(catalog_t *s, int choice)
{
    hf_menu_item_select(&s->choices[s->choice].item, false);
    s->choice = choice;
    hf_menu_item_select(&s->choices[choice].item, true);
}

static void show_dialog(catalog_t *s, const entry_t *entry, bool confirm)
{
    close_dialog(s);
    s->dialog = lv_obj_create(s->root);
    lv_obj_remove_style_all(s->dialog);
    lv_obj_remove_flag(s->dialog, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(s->dialog, lv_pct(100), lv_pct(100));
    lv_obj_set_style_bg_color(s->dialog, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s->dialog, LV_OPA_60, 0);
    bool autostart = entry->autostart != UI_APP_AUTOSTART_UNAVAILABLE;
    s->choice_count = confirm ? 2 : autostart ? 4 : 3;
    int top = dialog_choices_top(s->choice_count);
    lv_obj_t *panel = hf_panel(s->dialog, 12, top - 100, 336, 88, LV_OPA_COVER);
    hf_label(panel, 14, 10, 308, UI_FONT_HEAD, confirm ? "确认删除？" :
             s->applications ? "应用操作" : "干员操作");
    lv_obj_t *label = hf_label(panel, 14, 48, 308, UI_FONT_BODY, entry->name);
    lv_obj_set_height(label, S(30));
    lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
    bool can_move = !confirm && (can_move_to(s, entry, s->selected - 1) ||
                                  can_move_to(s, entry, s->selected + 1));
    const char *autostart_text = entry->autostart == UI_APP_AUTOSTART_ON ?
        "取消自启动" : "设为开机自启动";
    const struct {
        catalog_action_t action;
        const char *label;
        bool enabled;
    } items[] = {
        {confirm ? CHOICE_CANCEL : CHOICE_MOVE, confirm ? "取消" : "移动", confirm || can_move},
        {confirm ? CHOICE_CONFIRM_DELETE : CHOICE_DELETE, "删除", entry->deletable},
        {autostart ? CHOICE_AUTOSTART : CHOICE_CANCEL, autostart ? autostart_text : "取消", true},
        {CHOICE_CANCEL, "取消", true},
    };
    for (int i = 0; i < s->choice_count; ++i) {
        catalog_choice_t *choice = &s->choices[i];
        choice->action = items[i].action;
        choice->enabled = items[i].enabled;
        hf_menu_item_create(&choice->item, s->dialog, UI_MENU_X, items[i].label);
        lv_obj_t *row = choice->item.row;
        lv_obj_t *text = lv_obj_get_child_by_type(row, 1, &lv_label_class);
        lv_obj_set_width(text, S(154));
        hf_center_label(text, 14, UI_MENU_ROW_HEIGHT / 2);
        lv_obj_set_y(row, S(top + i * UI_MENU_ROW_STEP));
        if (!choice->enabled) {
            lv_obj_set_style_opa(row, LV_OPA_50, 0);
        } else {
            lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_add_event_cb(row, choice_clicked, LV_EVENT_CLICKED, s);
        }
    }
    s->choice = 0;
    focus_choice(s, confirm ? 0 : s->choice_count - 1);
}

bool catalog_key(bool applications, uint32_t key)
{
    catalog_t *s = applications ? &apps : &operators;
    if (s->dialog) {
        if (key == LV_KEY_ESC) close_dialog(s);
        else if (key == LV_KEY_ENTER) choose_action(s, s->choice);
        else if (key == LV_KEY_LEFT || key == LV_KEY_RIGHT) {
            int step = key == LV_KEY_RIGHT ? 1 : -1;
            int next = s->choice + step;
            while (next >= 0 && next < s->choice_count && !s->choices[next].enabled) next += step;
            if (next >= 0 && next < s->choice_count) focus_choice(s, next);
        }
        return true;
    }
    s->notice = NULL;
    if (s->reordering && (key == LV_KEY_ENTER || key == LV_KEY_ESC)) {
        finish_reorder(s);
        s->selection_pending = true;
    } else if (key == LV_KEY_ESC) screen_show(SCREEN_MAINMENU);
    else if (key == LV_KEY_ENTER) {
        if (!s->count) return true;
        if (applications) {
            if (!ui_backend_applist_select(s->selected)) return true;
        } else {
            if (s->selected >= ui_backend_oplist_count()) return true;
            ui_backend_oplist_select(s->selected);
        }
        screen_show(SCREEN_SPINNER);
    } else if (key == LV_KEY_LEFT || key == LV_KEY_RIGHT) {
        int next = s->selected + (key == LV_KEY_RIGHT ? 1 : -1);
        if (next >= 0 && next < s->count) {
            if (s->reordering) {
                entry_t entry;
                if (catalog_count(s) != s->count || !selected_target(s, &entry) ||
                    !can_move_to(s, &entry, next) ||
                    !ui_backend_catalog_move(applications, s->selected, next, &s->target_uuid, s->target_sd))
                    return true;
                s->order_changed = true;
            }
            s->selected = next;
            remembered[applications] = next;
            s->selection_pending = true;
        }
    } else return false;
    return true;
}

void catalog_tick(bool applications)
{
    catalog_t *s = applications ? &apps : &operators;
    /* 一次滑动可在同一轮输入中跨过多项，只排版最后选中的窗口。 */
    if (s->selection_pending) {
        refresh(s, true);
        return;
    }
    if (lv_tick_elaps(s->last_poll) < 300) return;
    s->last_poll = lv_tick_get();
    int count = catalog_count(s);
    if (count < 0) return;
    bool changed = s->count != count;
    if (!applications) changed |= s->playing != ui_backend_oplist_current();
    else for (int i = 0; i < s->visible + 2 && !changed; i++) {
        ui_app_entry_t e;
        if (ui_backend_applist_get(s->first + i - 1, &e))
            changed = s->states[i] != ((int)e.state | (e.extension_only ? 0x100 : 0));
    }
    if (changed) {
        s->notice = NULL;
        refresh(s, false);
    }
}

void catalog_invalidate(bool applications)
{
    catalog_t *s = applications ? &apps : &operators;
    close_dialog(s);
    finish_reorder(s);
    s->notice = NULL;
    s->selection_pending = true;
}

lv_obj_t *screen_oplist_create(void) { return catalog_create(false); }
void screen_oplist_tick(void) { catalog_tick(false); }
bool screen_oplist_key(uint32_t key) { return catalog_key(false, key); }

bool catalog_supports_extra_hold(bool applications)
{
    catalog_t *s = applications ? &apps : &operators;
    return !s->reordering && !s->dialog && s->count > 0;
}

void catalog_extra_hold(bool applications)
{
    catalog_t *s = applications ? &apps : &operators;
    entry_t entry;
    if (!catalog_supports_extra_hold(applications) || catalog_count(s) != s->count ||
        !get_entry(applications, s->selected, &entry)) return;
    s->target_uuid = entry.uuid;
    s->target_sd = entry.sd;
    s->notice = NULL;
    show_dialog(s, &entry, false);
}

bool screen_oplist_supports_extra_hold(void) { return catalog_supports_extra_hold(false); }
void screen_oplist_extra_hold(void) { catalog_extra_hold(false); }
