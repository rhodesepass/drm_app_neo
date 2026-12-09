#include "screen_settings.h"
#include "screen_common.h"
#include "screen_manager.h"
#include "screen_maintain.h"
#include "ui_backend.h"
#include "ui_screens/handoff.h"
#include "ui_metrics.h"
#include <stdio.h>
#include <string.h>

enum { BACK, BRIGHTNESS, LOW_BATTERY, SKIP_INTRO, HIDE_OVERLAY, MODE,
       INTERVAL, THEME,
#if !EPASS_PLATFORM_F1C
       BOOT_MODE, CLOCK,
#endif
       USB_MENU, FIDO, FORMAT, FACTORY, REBOOT,
       ITEM_COUNT, VISIBLE = 7 };

static const char *const names[] = {
    "返回主菜单", "屏幕亮度", "低电量自动关机", "跳过入场动画", "不显示信息层",
    "切换模式", "自动切换间隔", "主题",
#if !EPASS_PLATFORM_F1C
    "启动选项", "日期和时间",
#endif
    "USB 模式", "FIDO 令牌",
    "格式化数据盘", "恢复出厂", "重启系统"
};
static const char *const notes[] = {
    "", "屏幕背光档位。", "电量不足时自动关机。", "切换干员时直接进入循环播放。",
    "切换干员时隐藏附加信息层。", "干员之间的切换方式。", "自动切换时的等待时间。",
    "更换所有菜单的配色。",
#if !EPASS_PLATFORM_F1C
    "设置下次开机的启动画面。", "设置本机时间和连接时的自动校时。",
#endif
    "选择 USB 模式，连接电脑时自动启用。",
    "查看、删除、导入或导出本机通行密钥。",
    "清除数据盘中的全部内容。", "清空设置和应用，回到出厂状态。", "立即重启设备。"
};
static const char *const modes[] = { "顺序播放", "随机播放", "手动切换" };
static const char *const intervals[] = { "1 分钟", "3 分钟", "5 分钟", "10 分钟", "30 分钟" };
#if !EPASS_PLATFORM_F1C
static const char *const boot_modes[] = {"仅显示 Logo", "标准信息", "滚动日志"};
#endif
static struct {
    lv_obj_t *root, *panel, *row[VISIBLE], *name[VISIBLE], *value[VISIBLE], *note, *count;
    lv_obj_t *track[VISIBLE], *thumb[VISIBLE];
    lv_obj_t *editor, *number, *fill;
    bool preview;
    int first_control;
    int values[ITEM_COUNT];
    int focus, draft;
#if !EPASS_PLATFORM_F1C
    int boot_active;
    lv_obj_t *boot_hint;
#endif
    ui_usb_menu_t usb_menu;
} ui;

static int current(int item)
{
    switch (item) {
    case BRIGHTNESS: return ui_backend_brightness_get();
    case LOW_BATTERY: return ui_backend_lowbat_trip_get();
    case SKIP_INTRO: return ui_backend_no_intro_get();
    case HIDE_OVERLAY: return ui_backend_no_overlay_get();
    case MODE: return ui_backend_sw_mode_get();
    case INTERVAL: return ui_backend_sw_interval_get();
    case THEME: return ui_backend_theme_get();
    default: return 0;
    }
}

static int maximum(int item)
{
    switch (item) {
    case BRIGHTNESS: return 9;
    case MODE: return 2;
    case INTERVAL: return 4;
    case THEME: return ui_theme_count() - 1;
#if !EPASS_PLATFORM_F1C
    case BOOT_MODE: return 2;
#endif
    default: return 1;
    }
}

static const char *value_text(int item, int value, char *out, size_t size)
{
    switch (item) {
    case BRIGHTNESS: snprintf(out, size, "%d / 9", value); return out;
    case LOW_BATTERY: case SKIP_INTRO: case HIDE_OVERLAY: return value ? "开" : "关";
    case MODE: return modes[LV_CLAMP(0, value, 2)];
    case INTERVAL: return intervals[LV_CLAMP(0, value, 4)];
    case THEME: return ui_theme_name(value);
#if !EPASS_PLATFORM_F1C
    case BOOT_MODE: return value >= 0 && value <= 2 ? boot_modes[value] : "未知";
#endif
    case BACK: return "‹";
    default: return "›";
    }
}

static bool update_text(lv_obj_t *label, const char *text)
{
    if (strcmp(lv_label_get_text(label), text) == 0) return false;
    lv_label_set_text(label, text);
    return true;
}

static void render_list(void)
{
    for (int item = BRIGHTNESS; item <= THEME; ++item) ui.values[item] = current(item);
    int start = LV_CLAMP(0, ui.focus - 3, ITEM_COUNT - VISIBLE);
    for (int i = 0; i < VISIBLE; ++i) {
        int item = start + i;
        char buf[20];
        if (update_text(ui.name[i], names[item]))
            hf_center_label(ui.name[i], 10, 22);
        bool toggle = item >= LOW_BATTERY && item <= HIDE_OVERLAY;
        lv_obj_set_flag(ui.track[i], LV_OBJ_FLAG_HIDDEN, !toggle);
        int width = S(toggle ? 93 : 128);
        bool resize = lv_obj_get_style_width(ui.value[i], 0) != width;
        if (resize) lv_obj_set_width(ui.value[i], width);
        if (update_text(ui.value[i], value_text(item, ui.values[item], buf, sizeof(buf))) || resize)
            hf_center_label(ui.value[i], 169, 22);
        if (toggle) {
            bool on = ui.values[item] != 0;
            lv_obj_set_x(ui.thumb[i], S(on ? 14 : 2));
            lv_obj_set_style_bg_color(ui.thumb[i], hf_color(on ? UI_C_INFO : UI_C_MUTED), 0);
            lv_obj_set_style_border_color(ui.track[i], hf_color(on ? UI_C_INFO : UI_C_MUTED), 0);
        }
        hf_row_selected(ui.row[i], item == ui.focus);
    }
    const char *note = notes[ui.focus];
#if !EPASS_PLATFORM_F1C
    char boot_note[128];
    if (ui.focus == BOOT_MODE) {
        const char *active = value_text(BOOT_MODE, ui.boot_active, NULL, 0);
        snprintf(boot_note, sizeof(boot_note), "本次启动：%s。更改后，关机再开机生效。", active);
        note = boot_note;
    }
#endif
    if (ui.focus == USB_MENU) {
        if (ui.usb_menu == UI_USB_MENU_PENDING) note = "正在打开 USB 模式选单…";
        if (ui.usb_menu == UI_USB_MENU_FAILED) note = "无法打开 USB 模式选单。";
    } else if (ui.focus == INTERVAL && current(MODE) == 2) {
        note = "手动切换模式下不会定时切换。";
    }
    update_text(ui.note, note);
    char count[20];
    snprintf(count, sizeof(count), "%d / %d", ui.focus + 1, ITEM_COUNT);
    update_text(ui.count, count);
}

static void close_editor(bool restore)
{
    if (ui.preview) {
        if (restore) ui_backend_brightness_apply(ui_backend_brightness_get());
        lv_obj_remove_flag(ui.panel, LV_OBJ_FLAG_HIDDEN);
        ui.preview = false;
    }
    if (ui.editor) { lv_obj_delete(ui.editor); ui.editor = NULL; }
#if !EPASS_PLATFORM_F1C
    ui.boot_hint = NULL;
#endif
    ui.number = NULL;
    ui.fill = NULL;
}

enum { BRIGHT_TRACK = 308 };

static void paint_brightness(void)
{
    lv_label_set_text_fmt(ui.number, "%d / 9", ui.draft);
    lv_obj_set_width(ui.fill, S(BRIGHT_TRACK * ui.draft / 9));
}

static void open_brightness(void)
{
    lv_obj_add_flag(ui.panel, LV_OBJ_FLAG_HIDDEN);
    ui.preview = true;
    ui.editor = hf_panel(ui.root, 12, 524, 336, 104, ui_theme_is_dark() ? 225 : 245);
    hf_label_unclipped(ui.editor, 14, 12, 180, UI_FONT_BODY, "屏幕亮度");
    ui.number = hf_label_unclipped(ui.editor, 180, 12, 142, UI_FONT_BODY, "");
    lv_obj_set_style_text_align(ui.number, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_t *track = lv_obj_create(ui.editor);
    lv_obj_remove_style_all(track);
    lv_obj_remove_flag(track, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(track, S(14), S(46));
    lv_obj_set_size(track, S(BRIGHT_TRACK), S(14));
    lv_obj_set_style_bg_color(track, hf_color(UI_C_MUTED), 0);
    lv_obj_set_style_bg_opa(track, LV_OPA_COVER, 0);
    ui.fill = lv_obj_create(track);
    lv_obj_remove_style_all(ui.fill);
    lv_obj_remove_flag(ui.fill, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_height(ui.fill, S(14));
    lv_obj_set_style_bg_color(ui.fill, hf_color(UI_C_INFO), 0);
    lv_obj_set_style_bg_opa(ui.fill, LV_OPA_COVER, 0);
    paint_brightness();
    hf_label_unclipped(ui.editor, 14, 72, 308, UI_FONT_META, "轻触保存　长按取消");
}

static void open_editor(void)
{
    if (ui.focus == BRIGHTNESS) {
        open_brightness();
        return;
    }
    ui.editor = hf_panel(ui.panel, 0, 0, 326, 458, LV_OPA_COVER);
    hf_label_unclipped(ui.editor, 15, 16, 292, UI_FONT_TITLE, names[ui.focus]);
    int y = 58;
    ui.first_control = lv_obj_get_child_count(ui.editor);
    for (int i = 0; i <= maximum(ui.focus); ++i) {
        char buf[20];
        lv_obj_t *row = hf_row(ui.editor, 8, y + 44*i, 308, 44);
        lv_obj_t *option = hf_label_unclipped(row, 10, 0, 285, UI_FONT_BODY,
                                   value_text(ui.focus, i, buf, sizeof(buf)));
        hf_center_label(option, 10, 22);
        hf_row_selected(row, i == ui.draft);
    }
#if !EPASS_PLATFORM_F1C
    if (ui.focus == BOOT_MODE) {
        ui.boot_hint = hf_label(ui.editor, 16, 224, 290, UI_FONT_BODY,
                               "标准信息为默认档。滚动日志显示各阶段的启动输出。关机再开机后生效。");
        lv_label_set_long_mode(ui.boot_hint, LV_LABEL_LONG_WRAP);
    }
#endif
    hf_label_unclipped(ui.editor, 16, 403, 290, UI_FONT_UI, "轻触保存　长按取消");
}

static void move_draft(int step)
{
    int old = ui.draft;
    int next = old + (ui.focus == BRIGHTNESS ? -step : step);
    ui.draft = LV_CLAMP(ui.focus == BRIGHTNESS ? 1 : 0, next, maximum(ui.focus));
    if (old == ui.draft) return;
    if (ui.focus == BRIGHTNESS) {
        paint_brightness();
        ui_backend_brightness_apply(ui.draft);
    } else {
        hf_row_selected(lv_obj_get_child(ui.editor, ui.first_control + old), false);
        hf_row_selected(lv_obj_get_child(ui.editor, ui.first_control + ui.draft), true);
    }
}

static void save(void)
{
    switch (ui.focus) {
    case BRIGHTNESS: ui_backend_brightness_set(ui.draft); break;
    case MODE: ui_backend_sw_mode_set(ui.draft); break;
    case INTERVAL: ui_backend_sw_interval_set(ui.draft); break;
    case THEME: ui_backend_theme_set(ui.draft); break;
    }
}

bool screen_settings_key(uint32_t key)
{
    if (key == LV_KEY_ESC) {
        if (!ui.editor) { screen_show(SCREEN_MAINMENU); return true; }
        close_editor(true);
    } else if (key == LV_KEY_LEFT || key == LV_KEY_RIGHT) {
        int step = key == LV_KEY_LEFT ? -1 : 1;
        if (ui.editor) { move_draft(step); return true; }
        ui.focus = LV_CLAMP(0, ui.focus + step, ITEM_COUNT - 1);
    } else if (key == LV_KEY_ENTER) {
        if (ui.editor) {
#if !EPASS_PLATFORM_F1C
            if (ui.focus == BOOT_MODE) {
                if (!ui_backend_boot_mode_save(ui.draft)) {
                    lv_label_set_text(ui.boot_hint, "保存失败，请重试。长按可取消。");
                    return true;
                }
                ui.values[BOOT_MODE] = ui.draft;
            }
#endif
            if (ui.focus == BRIGHTNESS) save();
            close_editor(false);
            if (ui.focus != BRIGHTNESS) save();
        } else {
            switch (ui.focus) {
#if !EPASS_PLATFORM_F1C
            case BOOT_MODE:
                ui.draft = ui.values[BOOT_MODE] < 0 ? 1 : ui.values[BOOT_MODE];
                open_editor();
                return true;
#endif
            case BACK: screen_show(SCREEN_MAINMENU); return true;
            case LOW_BATTERY: ui_backend_lowbat_trip_set(!current(LOW_BATTERY)); break;
            case SKIP_INTRO: ui_backend_no_intro_set(!current(SKIP_INTRO)); break;
            case HIDE_OVERLAY: ui_backend_no_overlay_set(!current(HIDE_OVERLAY)); break;
#if !EPASS_PLATFORM_F1C
            case CLOCK: screen_show(SCREEN_CLOCK); return true;
#endif
            case USB_MENU: ui.usb_menu = ui_backend_usb_menu_open(); break;
            case FIDO: screen_show(SCREEN_FIDO); return true;
            case FORMAT: screen_maintain_open(MAINTAIN_FORMAT); screen_show(SCREEN_MAINTAIN); return true;
            case FACTORY: screen_maintain_open(MAINTAIN_FACTORY); screen_show(SCREEN_MAINTAIN); return true;
            case REBOOT: screen_maintain_open(MAINTAIN_REBOOT); screen_show(SCREEN_MAINTAIN); return true;
            default:
                ui.draft = LV_CLAMP(ui.focus == BRIGHTNESS ? 1 : 0, current(ui.focus), maximum(ui.focus));
                open_editor();
                return true;
            }
        }
    } else return false;
    render_list();
    return true;
}

static void enter(lv_event_t *e)
{
    (void)e;
    lv_group_remove_all_objs(screens_group());
    close_editor(true);
#if !EPASS_PLATFORM_F1C
    ui.boot_active = ui_backend_boot_mode_active();
    int saved = ui_backend_boot_mode_last_saved();
    ui.values[BOOT_MODE] = saved < 0 ? ui.boot_active : saved;
#endif
    render_list();
}

lv_obj_t *screen_settings_create(void)
{
    ui.root = ui_screen_root_bare();
    lv_obj_set_style_bg_opa(ui.root, LV_OPA_TRANSP, 0);
    ui.panel = hf_panel(ui.root, 16, 90, 328, 460, ui_theme_is_dark() ? 235 : 245);
    ui.editor = NULL;
    for (int i = 0; i < VISIBLE; ++i) {
        ui.row[i] = hf_row(ui.panel, 8, 12 + 44*i, 310, 44);
        ui.name[i] = hf_label_unclipped(ui.row[i], 10, 0, 167, UI_FONT_BODY, "");
        ui.value[i] = hf_label_unclipped(ui.row[i], 169, 0, 128, UI_FONT_UI, "");
        lv_obj_set_style_text_align(ui.value[i], LV_TEXT_ALIGN_RIGHT, 0);
        ui.track[i] = lv_obj_create(ui.row[i]);
        lv_obj_remove_style_all(ui.track[i]);
        lv_obj_remove_flag(ui.track[i], LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_pos(ui.track[i], S(270), S(15));
        lv_obj_set_size(ui.track[i], S(26), S(14));
        lv_obj_set_style_border_width(ui.track[i], S(1), 0);
        ui.thumb[i] = lv_obj_create(ui.track[i]);
        lv_obj_remove_style_all(ui.thumb[i]);
        lv_obj_remove_flag(ui.thumb[i], LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_y(ui.thumb[i], S(2));
        lv_obj_set_size(ui.thumb[i], S(8), S(8));
        lv_obj_set_style_bg_opa(ui.thumb[i], LV_OPA_COVER, 0);
    }
    ui.note = hf_label_unclipped(ui.panel, 16, 350, 285, UI_FONT_BODY, "");
    lv_label_set_long_mode(ui.note, LV_LABEL_LONG_WRAP);
    ui.count = hf_label_unclipped(ui.panel, 222, 418, 84, UI_FONT_META, "");
    lv_obj_set_style_text_align(ui.count, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_add_event_cb(ui.root, enter, LV_EVENT_SCREEN_LOAD_START, NULL);
    render_list();
    return ui.root;
}

void screen_settings_tick(void)
{
    ui_usb_menu_t usb_menu = ui_backend_usb_menu_poll();
    bool changed = false;
    for (int item = BRIGHTNESS; item <= THEME; ++item)
        if (current(item) != ui.values[item]) changed = true;
    if (usb_menu != ui.usb_menu) {
        ui.usb_menu = usb_menu;
        changed = true;
    }
    if (changed) render_list();
}
