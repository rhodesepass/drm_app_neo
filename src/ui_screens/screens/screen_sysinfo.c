#include "screen_sysinfo.h"
#include "screen_common.h"
#include "screen_manager.h"
#include "ui_backend.h"
#include "ui_screens/handoff.h"
#include "ui_metrics.h"
#include "system/boot_info.h"
#include <string.h>

enum { VISIBLE = 6, CMDLINE = UI_DEVICE_FIELD_COUNT + 1, COUNT = UI_DEVICE_FIELD_COUNT + 2 };

static const char *const names[] = {
    "返回主菜单", "BMC 版本", "电源状态", "电池电量", "电池电压",
#if !EPASS_PLATFORM_F1C
    "预计续航",
#endif
    "程序版本", "程序校验码", "程序生成时间", "内存", "操作系统",
    "内核版本", "硬件型号",
#if !EPASS_PLATFORM_F1C
    "芯片型号：", "触控 Chip ID", "触控 UID",
#endif
    "启动方式", "启动参数"
};
static const char *const notes[] = {
    "", "设备管理控制器固件版本。", "当前供电与充电状态。",
    "电池剩余电量。", "电池实时电压。",
#if !EPASS_PLATFORM_F1C
    "按当前负载估算至 0%，自动关机可能更早。",
#endif
    "当前运行的播放器版本。",
    "运行程序的 CRC32 校验码。", "播放器的编译时间。",
    "总内存、可用内存与空闲内存。", "当前系统名称与版本。",
    "当前运行的内核版本。",
    "设备树中的硬件型号。",
#if !EPASS_PLATFORM_F1C
    "芯片型号及 SID 产品编号。",
    "CH32V006 的芯片型号寄存器。",
    "CH32V006 的 96 位出厂唯一编号。",
#endif
    "本次从 NAND 或 SD 卡启动。",
    "内核启动参数。轻触查看全文。"
};
_Static_assert(sizeof(names) / sizeof(names[0]) == COUNT, "device row names");
_Static_assert(sizeof(notes) / sizeof(notes[0]) == COUNT, "device row notes");
static struct {
    lv_obj_t *storage[2], *row[VISIBLE], *label[VISIBLE], *value[VISIBLE], *note, *count;
    lv_obj_t *scroll, *body;
    ui_device_info_t data;
    char cmdline[4096];
    char preview[48];
    int focus;
    bool loaded;
    bool detail;
    uint32_t last_read;
} ui;

static bool label_update(lv_obj_t *label, const char *text)
{
    if (strcmp(lv_label_get_text(label), text) == 0) return false;
    lv_label_set_text(label, text);
    return true;
}

static void load_cmdline(void)
{
    boot_info_t info;
    const char *src;
    size_t n = 0;
    boot_info_load(&info);
    src = info.cmdline[0] ? info.cmdline : "无法读取";
    while (n < sizeof(ui.cmdline) - 1 && src[n]) {
        ui.cmdline[n] = src[n];
        n++;
    }
    ui.cmdline[n] = '\0';
    n = 0;
    while (n < sizeof(ui.preview) - 1 && ui.cmdline[n] && n < 40) {
        ui.preview[n] = ui.cmdline[n];
        n++;
    }
    ui.preview[n] = '\0';
}

static void render(bool focus_changed)
{
    int start = LV_CLAMP(0, ui.focus - 2, COUNT - VISIBLE);
    for (int i = 0; i < 2; ++i)
        label_update(ui.storage[i], ui.loaded ? ui.data.storage[i] : "读取中…");
    for (int i = 0; i < VISIBLE; ++i) {
        int item = start + i;
        const char *value = "‹";
        if (item == CMDLINE) value = ui.preview[0] ? ui.preview : "读取中…";
        else if (item != 0) value = ui.loaded ? ui.data.value[item - 1] : "读取中…";
        if (label_update(ui.label[i], names[item])) hf_center_label(ui.label[i], 10, 22);
#if !EPASS_PLATFORM_F1C
        lv_label_long_mode_t mode = item == UI_DEVICE_TOUCH_UID + 1 && item == ui.focus ?
                                    LV_LABEL_LONG_SCROLL_CIRCULAR : LV_LABEL_LONG_DOT;
        if (lv_label_get_long_mode(ui.value[i]) != mode)
            lv_label_set_long_mode(ui.value[i], mode);
#endif
        if (label_update(ui.value[i], value)) hf_center_label(ui.value[i], 112, 22);
        if (focus_changed) hf_row_selected(ui.row[i], ui.focus == item);
    }
    if (focus_changed) {
        label_update(ui.note, notes[ui.focus]);
        lv_label_set_text_fmt(ui.count, "%d / %d", ui.focus + 1, COUNT);
    }
}

static void show_detail(bool on)
{
    ui.detail = on;
    if (on) lv_obj_remove_flag(ui.scroll, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(ui.scroll, LV_OBJ_FLAG_HIDDEN);
    for (int i = 0; i < VISIBLE; ++i) {
        if (on) lv_obj_add_flag(ui.row[i], LV_OBJ_FLAG_HIDDEN);
        else lv_obj_remove_flag(ui.row[i], LV_OBJ_FLAG_HIDDEN);
    }
    if (!on) {
        render(true);
        return;
    }
    lv_label_set_text(ui.body, ui.cmdline);
    lv_obj_scroll_to_y(ui.scroll, 0, LV_ANIM_OFF);
    label_update(ui.note, "左右键滚动，返回关闭。");
    lv_label_set_text(ui.count, "");
}

bool screen_sysinfo_key(uint32_t key)
{
    int step = key == LV_KEY_RIGHT ? 1 : key == LV_KEY_LEFT ? -1 : 0;
    if (ui.detail) {
        if (key == LV_KEY_ESC || key == LV_KEY_ENTER) show_detail(false);
        else if (step)
            lv_obj_scroll_to_y(ui.scroll, lv_obj_get_scroll_y(ui.scroll) + S(step * 48), LV_ANIM_OFF);
        return true;
    }
    if (key == LV_KEY_ESC || (key == LV_KEY_ENTER && ui.focus == 0)) {
        screen_show(SCREEN_MAINMENU);
        return true;
    }
    if (key == LV_KEY_ENTER) {
        if (ui.focus == CMDLINE) show_detail(true);
        return true;
    }
    if (!step) return false;
    int next = LV_CLAMP(0, ui.focus + step, COUNT - 1);
    if (next != ui.focus) { ui.focus = next; render(true); }
    return true;
}

static void enter(lv_event_t *e)
{
    (void)e;
    lv_group_remove_all_objs(screens_group());
    ui.loaded = false;
    ui.detail = false;
    load_cmdline();
    lv_obj_add_flag(ui.scroll, LV_OBJ_FLAG_HIDDEN);
    for (int i = 0; i < VISIBLE; ++i)
        lv_obj_remove_flag(ui.row[i], LV_OBJ_FLAG_HIDDEN);
    render(true);
}

lv_obj_t *screen_sysinfo_create(void)
{
    lv_obj_t *root = ui_screen_root_bare();
    lv_obj_set_style_bg_opa(root, LV_OPA_TRANSP, 0);
    lv_obj_t *panel = hf_panel(root, 16, 90, 328, 460, ui_theme_is_dark() ? 235 : 245);
    for (int i = 0; i < 2; ++i) {
        int x = 15 + i * 156;
        hf_label(panel, x, 14, 140, UI_FONT_UI, i ? "数据盘" : "系统盘");
        ui.storage[i] = hf_label(panel, x, 42, 149, UI_FONT_BODY, "读取中…");
        lv_label_set_long_mode(ui.storage[i], LV_LABEL_LONG_WRAP);
    }
    for (int i = 0; i < VISIBLE; ++i) {
        ui.row[i] = hf_row(panel, 8, 96 + 44*i, 310, 44);
        ui.label[i] = hf_label(ui.row[i], 10, 0, 104, UI_FONT_BODY, "");
        ui.value[i] = hf_label(ui.row[i], 112, 0, 186, UI_FONT_UI, "");
        lv_obj_set_style_text_align(ui.value[i], LV_TEXT_ALIGN_RIGHT, 0);
        lv_label_set_long_mode(ui.value[i], LV_LABEL_LONG_DOT);
    }
    ui.scroll = lv_obj_create(panel);
    lv_obj_remove_style_all(ui.scroll);
    lv_obj_set_pos(ui.scroll, S(16), S(96));
    lv_obj_set_size(ui.scroll, S(296), S(270));
    lv_obj_set_scrollbar_mode(ui.scroll, LV_SCROLLBAR_MODE_OFF);
    lv_obj_add_flag(ui.scroll, LV_OBJ_FLAG_HIDDEN);
    ui.body = hf_label(ui.scroll, 0, 0, 296, UI_FONT_BODY, "");
    lv_label_set_long_mode(ui.body, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_line_space(ui.body, S(2), 0);
    ui.note = hf_label(panel, 16, 386, 296, UI_FONT_BODY, "");
    ui.count = hf_label(panel, 236, 418, 71, UI_FONT_META, "");
    lv_obj_set_style_text_align(ui.count, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_add_event_cb(root, enter, LV_EVENT_SCREEN_LOAD_START, NULL);
    return root;
}

void screen_sysinfo_tick(void)
{
    if (ui.loaded && lv_tick_elaps(ui.last_read) < 2000) return;
    ui_backend_device_read(&ui.data);
    ui.loaded = true;
    ui.last_read = lv_tick_get();
    if (!ui.detail) render(false);
}
