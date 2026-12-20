#include "screen_mainmenu.h"
#include "screen_common.h"
#include "screen_manager.h"
#include "handoff.h"
#include "ui_metrics.h"
#include "ui_screens/row_cache.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const struct { const char *name, *title, *detail; screen_id_t page; } entries[] = {
    {"干员", "选择展示内容", "浏览与切换设备中的干员。", SCREEN_OPLIST},
    {"扩列图", "个人展示", "查看用于个人展示的扩列图。", SCREEN_DISPLAYIMG},
#if !EPASS_PLATFORM_F1C
    {"擦身通信", "交换名片", "与附近的通行证交换像素徽章和签名。", SCREEN_STREETPASS},
#endif
    {"应用", "应用入口", "进入设备应用列表。", SCREEN_APPLIST},
    {"文件", "本地文件", "浏览设备存储中的文件。", SCREEN_FILEMANAGER},
    {"设置", "设备偏好", "调节亮度、播放方式与主题。", SCREEN_SETTINGS},
    {"设备", "设备信息", "查看存储、电源与系统信息。", SCREEN_SYSINFO},
    {"关于", "开源自由硬件", "电子通行证 next 播放程序。", SCREEN_ABOUT},
};
enum { COUNT = sizeof(entries) / sizeof(entries[0]) };
static int current;
static hf_menu_item_t items[COUNT];
static lv_obj_t *window, *track, *title, *detail, *counter;
static int32_t focus_y;
static lv_obj_t *unread_dot, *unread_label;
static uint32_t displayed_unread;
enum { FOCUS_BORDER = 2 };

static lv_obj_t *container(lv_obj_t *parent, int x, int y, int w, int h)
{
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(obj, S(x), S(y));
    lv_obj_set_size(obj, S(w), S(h));
    return obj;
}

static void move_track(void *obj, int32_t y) { lv_obj_set_y(obj, y); }

static void create_unread_badge(lv_obj_t *row)
{
    displayed_unread = 0;
    unread_dot = container(row, 0, 9, 20, 20);
    lv_obj_set_style_radius(unread_dot, S(10), 0);
    lv_obj_set_style_bg_color(unread_dot, lv_color_hex(0xd93636), 0);
    lv_obj_set_style_bg_opa(unread_dot, LV_OPA_COVER, 0);
    unread_label = hf_label_unclipped(unread_dot, 0, 0, 20, UI_FONT_META, "");
    lv_obj_set_style_text_color(unread_label, lv_color_white(), 0);
    lv_obj_set_style_text_align(unread_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_add_flag(unread_dot, LV_OBJ_FLAG_HIDDEN);
}

void screen_mainmenu_set_unread(uint32_t count)
{
    if (!unread_dot || count == displayed_unread) return;
    displayed_unread = count;
    lv_obj_set_flag(unread_dot, LV_OBJ_FLAG_HIDDEN, !count);
    if (count) {
        int width = count > 99 ? 34 : count > 9 ? 26 : 20;
        lv_obj_set_x(unread_dot, S(164 - width));
        lv_obj_set_width(unread_dot, S(width));
        lv_obj_set_width(unread_label, S(width));
        if (count > 99) lv_label_set_text(unread_label, "99+");
        else lv_label_set_text_fmt(unread_label, "%u", (unsigned)count);
        hf_center_label(unread_label, 0, 10);
    }
    menu_row_cache_content_changed(lv_obj_get_parent(unread_dot));
}

static lv_area_t focus_area(lv_obj_t *obj, int y)
{
    lv_area_t area;
    lv_obj_get_coords(obj, &area);
    area.y1 += y;
    area.y2 = area.y1 + S(UI_MENU_ROW_HEIGHT) - 1;
    return area;
}

static void invalidate_edges(lv_obj_t *obj, int y)
{
    lv_area_t a = focus_area(obj, y);
    const int inset = S(FOCUS_BORDER) - 1;
    const lv_area_t edges[] = {
        {a.x1, a.y1, a.x2, a.y1 + inset}, {a.x1, a.y2 - inset, a.x2, a.y2},
        {a.x1, a.y1 + inset + 1, a.x1 + inset, a.y2 - inset - 1},
        {a.x2 - inset, a.y1 + inset + 1, a.x2, a.y2 - inset - 1},
    };
    for (size_t i = 0; i < sizeof(edges) / sizeof(edges[0]); ++i)
        lv_obj_invalidate_area(obj, &edges[i]);
}

static void move_focus(void *obj, int32_t y)
{
    if (obj != window || focus_y == y) return;
    invalidate_edges(obj, focus_y);
    focus_y = y;
    invalidate_edges(obj, focus_y);
}

static void draw_focus(lv_event_t *event)
{
    if (menu_row_cache_draws_focus(lv_event_get_target_obj(event))) return;
    lv_draw_rect_dsc_t border;
    lv_draw_rect_dsc_init(&border);
    border.bg_opa = LV_OPA_TRANSP;
    border.border_width = S(FOCUS_BORDER);
    border.border_color = ui_color(ui_theme_is_dark() ? UI_C_ACCENT : UI_C_TEXT);
    lv_area_t area = focus_area(lv_event_get_target_obj(event), focus_y);
    lv_draw_rect(lv_event_get_layer(event), &border, &area);
}

static void slide(lv_obj_t *obj, lv_anim_exec_xcb_t move, int from, int y, unsigned ms)
{
    lv_anim_delete(obj, move);
    if (ms && from != y) {
        lv_anim_t a;
        lv_anim_init(&a);
        lv_anim_set_var(&a, obj);
        lv_anim_set_exec_cb(&a, move);
        lv_anim_set_values(&a, from, y);
        lv_anim_set_duration(&a, ms);
        lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
        lv_anim_start(&a);
    } else move(obj, y);
}

static void select_entry(int index, bool animate)
{
    menu_row_cache_selection_changed(current, index);
    current = index;
    int top = LV_CLAMP(0, index - 2, COUNT - 5);
    int y = -S(UI_MENU_ROW_STEP * top);
    slide(track, move_track, lv_obj_get_y(track), y, animate ? 160 : 0);
    slide(window, move_focus, focus_y, S((index - top) * UI_MENU_ROW_STEP), animate ? 120 : 0);
    for (int i = 0; i < COUNT; ++i)
        hf_menu_item_select(&items[i], i == index);
    lv_label_set_text(title, entries[index].title);
    lv_label_set_text(detail, entries[index].detail);
    lv_label_set_text_fmt(counter, "%02d / %02d", index + 1, COUNT);
}

lv_obj_t *screen_mainmenu_create(void)
{
    lv_obj_t *root = ui_screen_root();
    hf_logo(root, 168, 8, 180);
    window = container(root, UI_MENU_X, UI_MENU_TOP, UI_MENU_WIDTH, 4 * UI_MENU_ROW_STEP + UI_MENU_ROW_HEIGHT);
    focus_y = 0;
    lv_obj_add_event_cb(window, draw_focus, LV_EVENT_DRAW_POST, NULL);
    track = container(window, 0, 0, UI_MENU_WIDTH, COUNT * UI_MENU_ROW_STEP);
    lv_obj_t *rows[COUNT];
    for (int i = 0; i < COUNT; ++i) {
        hf_menu_item_create(&items[i], track, 0, entries[i].name);
        hf_menu_item_place(&items[i], i * UI_MENU_ROW_STEP, i + 1);
        lv_obj_set_style_outline_width(items[i].row, 0, LV_STATE_CHECKED);
        rows[i] = items[i].row;
        if (entries[i].page == SCREEN_STREETPASS) create_unread_badge(rows[i]);
    }
    lv_obj_t *brief = hf_panel(root, 152, 392, 196, 122, 224);
    title = hf_label_unclipped(brief, 15, 10, 162, UI_FONT_HEAD, "");
    detail = hf_label_unclipped(brief, 15, 43, 162, UI_FONT_BODY, "");
    counter = hf_label_unclipped(brief, 15, 95, 162, UI_FONT_META, "");
    lv_obj_set_style_text_align(counter, LV_TEXT_ALIGN_RIGHT, 0);
    menu_row_cache_bind(root, window, track, rows, COUNT, &current, &focus_y,
                        S(FOCUS_BORDER), ui_color(ui_theme_is_dark() ? UI_C_ACCENT : UI_C_TEXT));
    select_entry(current, false);
    return root;
}

bool screen_mainmenu_key(uint32_t key)
{
    if (key == LV_KEY_LEFT && current > 0) select_entry(current - 1, true);
    if (key == LV_KEY_RIGHT && current + 1 < COUNT) select_entry(current + 1, true);
    if (key == LV_KEY_ENTER) screen_show(entries[current].page);
    if (key == LV_KEY_ESC) screen_show(SCREEN_SPINNER);
    return true;
}

static lv_obj_t *about, *credits, *reader, *body;

static void load_credits(void)
{
    const char *path = getenv("EPASS_CREDITS_FILE");
    FILE *file = fopen(path && *path ? path : "/usr/share/epass/credits.txt", "rb");
    enum { LIMIT = 16384 };
    char *text = file ? malloc(LIMIT + 1) : NULL;
    size_t n = text ? fread(text, 1, LIMIT + 1, file) : 0;
    bool ok = n && n <= LIMIT && !ferror(file) && !memchr(text, 0, n);
    if (file) fclose(file);
    if (ok) {
        text[n] = 0;
        ok = strspn(text, " \t\r\n") < n;
    }
    lv_label_set_text(body, ok ? text : "暂时无法读取致谢内容");
    free(text);
}

bool screen_about_key(uint32_t key)
{
    bool reading = !lv_obj_has_flag(credits, LV_OBJ_FLAG_HIDDEN);
    if (!reading && key == LV_KEY_ESC) {
        screen_show(SCREEN_MAINMENU);
    } else if (key == LV_KEY_ENTER || key == LV_KEY_ESC) {
        lv_obj_set_flag(about, LV_OBJ_FLAG_HIDDEN, !reading);
        lv_obj_set_flag(credits, LV_OBJ_FLAG_HIDDEN, reading);
        if (reading) {
            lv_label_set_text(body, "");
        } else {
            load_credits();
            lv_obj_update_layout(reader);
            lv_obj_scroll_to_y(reader, 0, LV_ANIM_OFF);
        }
    } else if (reading && (key == LV_KEY_LEFT || key == LV_KEY_RIGHT)) {
        int step = key == LV_KEY_RIGHT ? 48 : -48;
        lv_obj_scroll_to_y(reader, lv_obj_get_scroll_y(reader) + S(step), LV_ANIM_OFF);
    }
    return true;
}

lv_obj_t *screen_about_create(void)
{
    lv_obj_t *root = ui_screen_root();
    lv_obj_t *panel = about = hf_panel(root, 16, 132, 328, 376, 240);
    hf_logo(panel, 20, 12, 150);
    hf_label(panel, 20, 88, 286, UI_FONT_TITLE, "电子通行证播放程序");
    hf_label(panel, 20, 126, 286, UI_FONT_BODY, "ePass Contributers (c) 2026");
    lv_obj_t *link = hf_label(panel, 20, 156, 286, UI_FONT_BODY, "github.com/rhodesepass");
    lv_obj_set_style_text_color(link, ui_color(UI_C_INFO), 0);
    lv_obj_t *statement = hf_label(panel, 20, 184, 286, UI_FONT_BODY,
        "本项目是开源的自由硬件项目，按“原样”提供。作者不从本项目获取利润，不提供任何保证，亦不对使用本项目产生的后果承担责任。");
    lv_obj_set_style_text_line_space(statement, S(2), 0);
    lv_obj_t *entry = hf_row(panel, 20, 284, 286, 44);
    hf_row_selected(entry, true);
    hf_center_label(hf_label(entry, 12, 0, 250, UI_FONT_UI, "开源软件致谢"), 12, 22);
    hf_label(panel, 20, 340, 286, UI_FONT_META, "长按返回主菜单");

    credits = hf_panel(root, 16, 64, 328, 512, 240);
    lv_obj_add_flag(credits, LV_OBJ_FLAG_HIDDEN);
    hf_label(credits, 20, 16, 286, UI_FONT_TITLE, "开源软件致谢");
    reader = lv_obj_create(credits);
    lv_obj_remove_style_all(reader);
    lv_obj_set_pos(reader, S(20), S(64));
    lv_obj_set_size(reader, S(286), S(392));
    lv_obj_set_scrollbar_mode(reader, LV_SCROLLBAR_MODE_OFF);
    body = hf_label(reader, 0, 0, 286, UI_FONT_BODY, "");
    lv_obj_set_style_text_line_space(body, S(5), 0);
    hf_label(credits, 20, 474, 286, UI_FONT_META, "上下滑动阅读 · 轻触或长按返回");
    return root;
}
