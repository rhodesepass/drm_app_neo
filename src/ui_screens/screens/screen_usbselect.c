#include "screen_usbselect.h"

#include "apps/apps.h"
#include "screen_common.h"
#include "screen_manager.h"
#include "styles.h"
#include "ui_metrics.h"
#include "icons.h"
#include "ui/radio.h"
#include "ui/uix_session.h"
#include "ui/ui_theme.h"
#include "dialog_controls.h"

#include <stdio.h>
#include <string.h>

#define EPASS_WEB_URL "https://epnext.iccmc.cc/app"

// 副屏由主界面直接启动，不能占用 USB 服务分配的 choice。
enum { USB_DISPLAY = UIX_USB_CHOICE_COUNT };
static const struct {
    uint32_t choice;
    const char *text;
} options[] = {
    {UIX_USB_CHOICE_EPASS, "管理 APP"},
    {UIX_USB_CHOICE_FIDO, "FIDO 密钥"},
    {UIX_USB_CHOICE_MTP, "文件 / MTP"},
    {UIX_USB_CHOICE_BLE, "蓝牙适配器"},
    {USB_DISPLAY, "USB 副屏"},
    {UIX_USB_CHOICE_CHARGE_ONLY, "仅充电"},
};
enum { OPTION_COUNT = sizeof(options) / sizeof(options[0]) };

static struct {
    lv_obj_t *summary;
    lv_obj_t *title;
    lv_obj_t *hint;
    lv_obj_t *brief_title;
    lv_obj_t *brief_body;
    lv_obj_t *qr_box;
    hf_menu_item_t items[OPTION_COUNT];
    lv_obj_t *marks[OPTION_COUNT];
    uint32_t session_id;
    uint32_t func_mask;
    screen_id_t return_screen;
} self;

static uint32_t current_mode_bit(void)
{
    return (self.func_mask >> UIX_USB_CURRENT_SHIFT) & UIX_USB_MODE_MASK;
}

static void show_brief(uint32_t choice)
{
    const char *title = "";
    const char *body = "";
    bool qr = false;
    char fido[384];
    if (!self.brief_body) return;
    switch (choice) {
    case UIX_USB_CHOICE_EPASS:
        title = "管理 APP";
        body = "用浏览器或手机 APP 管理本机。打开下面的地址，或扫描二维码。\n" EPASS_WEB_URL;
        qr = true;
        break;
    case UIX_USB_CHOICE_FIDO: {
        uint32_t rgb = lv_color_to_u32(ui_color(UI_C_DANGER)) & 0xffffffu;
        snprintf(fido, sizeof(fido),
                 "插入后，电脑会把本机认成一把 FIDO 密钥，网站可以用它注册和登录。\n"
                 "#%06x 这不安全。#私钥以明文存在本机，没有安全芯片。只适合试用，不要用于重要账户。",
                 rgb);
        title = "FIDO 密钥";
        body = fido;
        break;
    }
    case UIX_USB_CHOICE_MTP:
        title = "文件 / MTP";
        body = "插入后，电脑会把数据盘当成移动磁盘，可以直接拷入、拷出文件。";
        break;
    case UIX_USB_CHOICE_BLE:
        title = "蓝牙适配器";
        body = current_mode_bit() & (1u << choice)
             ? "电脑正使用本机的低功耗蓝牙。\n手机蓝牙管理和擦身通信已暂停。选择其他 USB 模式或拔线后恢复。"
             : "让 Linux 电脑使用本机的低功耗蓝牙，仅本次有效。请先关闭飞行模式，断开手机蓝牙连接，等待蓝牙空闲。\n"
               "接管后手机蓝牙管理和擦身通信暂停。切换 USB 模式或拔线后恢复。";
        break;
    case USB_DISPLAY:
        title = "USB 副屏";
        body = "把本机用作电脑的副屏。选择后，在电脑上打开 EPASS_DISPLAY 光盘并启动 epass-cast。";
        break;
    case UIX_USB_CHOICE_CHARGE_ONLY:
        title = "仅充电";
        body = "只为本机充电。";
        break;
    }
    lv_label_set_text(self.brief_title, title);
    lv_label_set_text(self.brief_body, body);
    lv_obj_set_width(self.brief_body, S(qr ? 168 : 306));
    lv_obj_set_flag(self.qr_box, LV_OBJ_FLAG_HIDDEN, !qr);
}

static void apply_options(void)
{
    if (!self.summary) return;
    uint32_t mask = self.func_mask & UIX_USB_MODE_MASK;
    // 旧服务的空位图只代表原来的四项。蓝牙必须由已连接的服务显式提供。
    if (!(self.func_mask & UIX_USB_SELECT_CONNECTED)) mask &= ~(1u << UIX_USB_CHOICE_BLE);
    if (!mask) mask = (1u << UIX_USB_CHOICE_BLE) - 1u;
    if ((self.func_mask & UIX_USB_SELECT_CONNECTED) && apps_usb_display_available())
        mask |= 1u << USB_DISPLAY;
    uint32_t selected = current_mode_bit();
    bool failed = (self.func_mask & UIX_USB_SELECT_BLE_FAILED) != 0;
    bool compact = (self.func_mask & UIX_USB_SELECT_MANUAL) && !failed;
    int summary_height = compact ? 49 : 76;
    int count = 0;
    for (int i = 0; i < OPTION_COUNT; ++i)
        if (mask & (1u << options[i].choice)) ++count;
    // 六项同屏时仍要给插线提示留出顶部空间。
    int first = LV_MAX(dialog_choices_top(count), summary_height + 12 + UI_BATTERY_PADDING + UI_BATTERY_SIZE);
    lv_obj_set_height(self.summary, S(summary_height));
    lv_obj_set_y(self.summary, S(first - 12 - summary_height));
    lv_obj_set_flag(self.hint, LV_OBJ_FLAG_HIDDEN, compact);
    int visible = 0;
    for (int i = 0; i < OPTION_COUNT; ++i) {
        uint32_t bit = 1u << options[i].choice;
        bool enabled = (mask & bit) != 0;
        lv_obj_set_flag(self.items[i].row, LV_OBJ_FLAG_HIDDEN, !enabled);
        lv_obj_set_flag(self.marks[i], LV_OBJ_FLAG_HIDDEN, !(enabled && (selected & bit)));
        if (enabled) {
            hf_menu_item_place(&self.items[i], first + visible * UI_MENU_ROW_STEP, visible + 1);
            ++visible;
        }
    }
    if (failed) {
        lv_label_set_text(self.title, "蓝牙接管失败");
        lv_label_set_text(self.hint, "请在蓝牙空闲后重试");
    } else if (compact) {
        lv_label_set_text(self.title, "USB 模式");
    } else if (selected & mask) {
        lv_label_set_text(self.title, "切换 USB 模式？");
        lv_label_set_text(self.hint, "返回或等待可保留当前模式");
    } else {
        lv_label_set_text(self.title, "检测到 USB 连接");
        lv_label_set_text(self.hint, "请选择 USB 模式");
    }
}

static void focus_choices(void)
{
    lv_group_t *group = screens_group();
    lv_group_remove_all_objs(group);
    lv_group_set_editing(group, false);
    uint32_t selected = current_mode_bit();
    lv_obj_t *current = NULL;
    for (int i = 0; i < OPTION_COUNT; ++i) {
        lv_obj_t *row = self.items[i].row;
        if (lv_obj_has_flag(row, LV_OBJ_FLAG_HIDDEN)) continue;
        lv_group_add_obj(group, row);
        if (selected & (1u << options[i].choice)) current = row;
    }
    if (current) lv_group_focus_obj(current);
    lv_obj_t *focused = lv_group_get_focused(group);
    for (int i = 0; i < OPTION_COUNT; ++i)
        if (self.items[i].row == focused) show_brief(options[i].choice);
}

static void on_enter(lv_event_t *e)
{
    (void)e;
    focus_choices();
}

void screen_usbselect_dismiss(void)
{
    self.session_id = 0;
    if (screens_current() == SCREEN_USBSELECT) screen_show(self.return_screen);
}

static void finish(uix_state_t state, uint32_t choice)
{
    uix_session_finish(self.session_id, state, choice);
    screen_usbselect_dismiss();
}

static void on_pick(lv_event_t *e)
{
    uint32_t choice = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
#ifdef EPASS_RADIO
    if (choice == UIX_USB_CHOICE_BLE && radio_flight() == 1) {
        lv_label_set_text(self.brief_body, "请先在「设置 → 连接与设备」中关闭飞行模式。");
        return;
    }
#endif
    if (choice == USB_DISPLAY) {
        if (apps_launch_usb_display() == 0)
            uix_session_finish(self.session_id, UIX_CANCELLED, 0);
        else
            lv_label_set_text(self.brief_body, "无法打开 USB 副屏。");
        return;
    }
    finish(UIX_CONFIRMED, choice);
}

static void on_brief_focus(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_FOCUSED) return;
    show_brief((uint32_t)(uintptr_t)lv_event_get_user_data(e));
}

void screen_usbselect_escape(void)
{
    finish(UIX_DENIED, 0);
}

lv_obj_t *screen_usbselect_create(void)
{
    lv_obj_t *root = ui_screen_root_bare();
    self.summary = hf_panel(root, UI_MENU_X, 0, UI_MENU_WIDTH, 76, 241);
    dialog_icon(self.summary, UI_ICON_MOBILE_SCREEN);
    self.title = hf_label(self.summary, 42, 15, 152, UI_FONT_HEAD, "");
    self.hint = hf_label(self.summary, 14, 47, 176, UI_FONT_META, "");
    for (int i = 0; i < OPTION_COUNT; ++i) {
        dialog_choice_create(&self.items[i], root, options[i].text, on_pick,
                             (void *)(uintptr_t)options[i].choice);
        lv_obj_add_event_cb(self.items[i].row, on_brief_focus, LV_EVENT_FOCUSED,
                            (void *)(uintptr_t)options[i].choice);
        self.marks[i] = hf_corner_icon(self.items[i].row, UI_ICON_CHECK);
    }

    lv_obj_t *brief = hf_panel(root, 12, 428, 336, 196, ui_theme_is_dark() ? 225 : 245);
    self.brief_title = hf_label(brief, 15, 14, 306, UI_FONT_HEAD, "");
    self.brief_body = hf_label(brief, 15, 46, 306, UI_FONT_BODY, "");
    lv_label_set_long_mode(self.brief_body, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_line_space(self.brief_body, S(2), 0);
    lv_label_set_recolor(self.brief_body, true);
    self.qr_box = lv_obj_create(brief);
    lv_obj_remove_style_all(self.qr_box);
    lv_obj_remove_flag(self.qr_box, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(self.qr_box, S(190), S(48));
    lv_obj_set_size(self.qr_box, S(132), S(132));
    lv_obj_set_style_bg_color(self.qr_box, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(self.qr_box, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(self.qr_box, S(8), 0);
    lv_obj_t *qr = lv_qrcode_create(self.qr_box);
    lv_qrcode_set_size(qr, S(116));
    lv_qrcode_set_dark_color(qr, lv_color_black());
    lv_qrcode_set_light_color(qr, lv_color_white());
    lv_qrcode_update(qr, EPASS_WEB_URL, (uint32_t)strlen(EPASS_WEB_URL));
    lv_obj_center(qr);
    lv_obj_add_flag(self.qr_box, LV_OBJ_FLAG_HIDDEN);

    apply_options();
    lv_obj_add_event_cb(root, on_enter, LV_EVENT_SCREEN_LOAD_START, NULL);
    return root;
}

void screen_usbselect_show(uint32_t session_id, uint32_t func_mask)
{
    if (screens_current() != SCREEN_USBSELECT) self.return_screen = screens_current();
    self.session_id = session_id;
    self.func_mask = func_mask;
    apply_options();
    dialog_show(SCREEN_USBSELECT, self.summary, focus_choices);
}
