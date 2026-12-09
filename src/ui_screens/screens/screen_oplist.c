#include "screen_oplist.h"
#include "screen_catalog.h"
#include "screen_common.h"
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

typedef struct {
    bool applications, selection_pending;
    int selected, first, visible, count, playing;
    int states[MAX_SLOTS];
    uint32_t last_poll;
    catalog_slot_t slots[MAX_SLOTS];
    lv_obj_t *track, *icon, *title, *desc, *meta, *counter;
} catalog_t;

static catalog_t operators, apps;
static int remembered[2] = { -1, 0 };
static bool reordering, order_changed;

static void finish_reorder(void)
{
    if (order_changed) ui_backend_oplist_save_order();
    reordering = false;
    order_changed = false;
}

typedef struct {
    const char *name, *desc, *icon, *format, *version, *kind;
    bool sd, extension_only;
    ui_app_state_t state;
    ui_op_entry_t op;
} entry_t;

static bool get_entry(bool applications, int index, entry_t *entry)
{
    if (applications) {
        ui_app_entry_t e;
        if (!ui_backend_applist_get(index, &e)) return false;
        *entry = (entry_t){.name=e.name, .desc=e.desc, .icon=e.logo_path, .version=e.version,
                          .kind=e.kind, .sd=e.sd, .extension_only=e.extension_only,
                          .state=e.state};
    } else {
        if (!ui_backend_oplist_get(index, &entry->op)) return false;
        entry->name = entry->op.name;
        entry->desc = entry->op.desc;
        entry->icon = entry->op.logo_path;
        entry->format = entry->op.res;
        entry->sd = entry->op.sd;
        entry->extension_only = false;
        entry->state = UI_APP_STOPPED;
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
    if (!s->applications && reordering && count_available != s->count) finish_reorder();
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
        } else {
            lv_obj_set_state(slot->row, LV_STATE_EDITED, reordering && selected);
        }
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
    set_text(s->desc, !s->applications && reordering
             ? "排序中：上下滑动移动干员，轻触或长按保存。" : selected_entry.desc);
    if (s->applications)
        snprintf(meta, sizeof(meta), "版本 %s   %s · %s   %s", selected_entry.version, selected_entry.kind,
                 selected_entry.state == UI_APP_BG ? "运行中" : "未运行", selected_entry.sd ? "SD 卡" : "NAND");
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

static void oplist_unloading(lv_event_t *event)
{
    (void)event;
    finish_reorder();
}

lv_obj_t *catalog_create(bool applications)
{
    catalog_t *s = applications ? &apps : &operators;
    *s = (catalog_t){.applications=applications, .visible=applications ? APP_ROWS : OPERATOR_ROWS,
                     .selected=remembered[applications]};
    if (s->selected < 0) s->selected = ui_backend_oplist_current();
    lv_obj_t *root = ui_screen_root_bare();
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
            lv_obj_set_style_outline_color(slot->row, hf_color(UI_C_WARNING), LV_STATE_CHECKED | LV_STATE_EDITED);
            lv_obj_set_style_outline_width(slot->row, S(4), LV_STATE_CHECKED | LV_STATE_EDITED);
            lv_obj_set_style_outline_pad(slot->row, -S(4), LV_STATE_CHECKED | LV_STATE_EDITED);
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
    if (!applications) lv_obj_add_event_cb(root, oplist_unloading, LV_EVENT_SCREEN_UNLOAD_START, NULL);
    return root;
}

bool catalog_key(bool applications, uint32_t key)
{
    catalog_t *s = applications ? &apps : &operators;
    if (!applications && reordering && (key == LV_KEY_ENTER || key == LV_KEY_ESC)) {
        finish_reorder();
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
            if (!applications && reordering) {
                if (ui_backend_oplist_count() != s->count) return true;
                ui_backend_oplist_move(s->selected, next);
                order_changed = true;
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
    bool changed = s->count != (applications ? ui_backend_applist_count() : ui_backend_oplist_count());
    if (!applications) changed |= s->playing != ui_backend_oplist_current();
    else for (int i = 0; i < s->visible + 2 && !changed; i++) {
        ui_app_entry_t e;
        if (ui_backend_applist_get(s->first + i - 1, &e))
            changed = s->states[i] != ((int)e.state | (e.extension_only ? 0x100 : 0));
    }
    if (changed) refresh(s, false);
}

lv_obj_t *screen_oplist_create(void) { return catalog_create(false); }
void screen_oplist_tick(void) { catalog_tick(false); }
bool screen_oplist_key(uint32_t key) { return catalog_key(false, key); }

bool screen_oplist_supports_extra_hold(void)
{
    return !reordering && operators.count >= 2;
}

void screen_oplist_extra_hold(void)
{
    if (!screen_oplist_supports_extra_hold() || ui_backend_oplist_count() != operators.count) return;
    reordering = true;
    operators.selection_pending = true;
}
