#include "screen_usbselect.h"

#include "config.h"
#include "ui_screens/ui_backend.h"
#ifndef _WIN32
#include "system/usb_control.h"
#include <unistd.h>
#endif
#include "screen_common.h"
#include "screen_manager.h"
#include "styles.h"
#include "ui_metrics.h"
#include "icons.h"
#include "ui/uix_session.h"
#include "ui/ui_theme.h"
#include "dialog_controls.h"

#include <stdio.h>
#include <string.h>

#define EPASS_WEB_URL "https://epnext.iccmc.cc/app"

enum { VISIBLE = 6 };
static const char *const builtin_names[UIX_USB_CHOICE_COUNT] = {
    [UIX_USB_CHOICE_EPASS] = "管理 APP",
    [UIX_USB_CHOICE_FIDO] = "FIDO 密钥",
    [UIX_USB_CHOICE_MTP] = "文件 / MTP",
    [UIX_USB_CHOICE_CHARGE_ONLY] = "仅充电",
};

typedef enum { IDLE, PROBE, CHECK, RELEASE, WAIT_RELEASE } request_t;

static struct {
    lv_obj_t *summary, *title, *hint, *brief_title, *brief_body, *qr_box;
    hf_menu_item_t items[VISIBLE];
    lv_obj_t *marks[VISIBLE];
    usb_plugin_t plugins[APPS_MAX];
    // 本地行号从不传给服务，避免插件数量受 choice 位图限制。
    int choices[UIX_USB_CHOICE_COUNT + APPS_MAX];
    int count, first, focus, current;
    bool moved;
    uint32_t session_id;
    uint32_t func_mask;
    screen_id_t return_screen;
    request_t request;
    int fd;
    uint32_t started, last_poll;
} self = { .fd = -1 };

static const char *choice_name(int choice)
{
    return choice < UIX_USB_CHOICE_COUNT ? builtin_names[choice] :
           self.plugins[choice - UIX_USB_CHOICE_COUNT].name;
}

static void show_brief(int choice)
{
    const char *body = "";
    bool qr = false;
    char fido[384];
    switch (choice) {
    case UIX_USB_CHOICE_EPASS:
        body = "用浏览器或手机 APP 管理本机。打开下面的地址，或扫描二维码。\n" EPASS_WEB_URL;
        qr = true;
        break;
    case UIX_USB_CHOICE_FIDO: {
        uint32_t rgb = lv_color_to_u32(ui_color(UI_C_DANGER)) & 0xffffffu;
        snprintf(fido, sizeof(fido),
                 "插入后，电脑会把本机认成一把 FIDO 密钥，网站可以用它注册和登录。\n"
                 "#%06x 这不安全。#私钥以明文存在本机，没有安全芯片。只适合试用，不要用于重要账户。",
                 rgb);
        body = fido;
        break;
    }
    case UIX_USB_CHOICE_MTP:
        body = "插入后，电脑会把数据盘当成移动磁盘，可以直接拷入、拷出文件。";
        break;
    case UIX_USB_CHOICE_CHARGE_ONLY:
        body = "只为本机充电。";
        break;
    default:
        body = self.plugins[choice - UIX_USB_CHOICE_COUNT].description;
        break;
    }
    lv_label_set_text(self.brief_title, choice_name(choice));
    lv_label_set_recolor(self.brief_body, choice == UIX_USB_CHOICE_FIDO);
    lv_obj_set_width(self.brief_body, S(qr ? 168 : 306));
    lv_label_set_text(self.brief_body, body);
    lv_obj_set_flag(self.qr_box, LV_OBJ_FLAG_HIDDEN, !qr);
}

static void render(void)
{
    int visible = LV_MIN(self.count, VISIBLE);
    bool failed = self.func_mask & (UIX_USB_SELECT_BLE_FAILED | UIX_USB_SELECT_PLUGIN_FAILED);
    bool compact = (self.func_mask & UIX_USB_SELECT_MANUAL) && !failed;
    int summary_height = compact ? 49 : 76;
    int top = LV_MAX(dialog_choices_top(visible), summary_height + 12 + UI_BATTERY_PADDING + UI_BATTERY_SIZE);
    lv_obj_set_height(self.summary, S(summary_height));
    lv_obj_set_y(self.summary, S(top - 12 - summary_height));
    lv_obj_set_flag(self.hint, LV_OBJ_FLAG_HIDDEN, compact);
    if (self.func_mask & UIX_USB_SELECT_BLE_FAILED) {
        lv_label_set_text(self.title, "蓝牙接管失败");
        lv_label_set_text(self.hint, "请在蓝牙空闲后重试");
    } else if (failed) {
        lv_label_set_text(self.title, "USB 模式启动失败");
        lv_label_set_text(self.hint, "请检查连接后重试");
    } else if (compact) {
        lv_label_set_text(self.title, "USB 模式");
    } else if (self.current >= 0) {
        lv_label_set_text(self.title, "切换 USB 模式？");
        lv_label_set_text(self.hint, "返回或等待可保留当前模式");
    } else {
        lv_label_set_text(self.title, "检测到 USB 连接");
        lv_label_set_text(self.hint, "请选择 USB 模式");
    }

    self.first = LV_CLAMP(0, self.focus - 2, self.count - visible);
    for (int i = 0; i < VISIBLE; ++i) {
        hf_menu_item_t *item = &self.items[i];
        lv_obj_set_flag(item->row, LV_OBJ_FLAG_HIDDEN, i >= visible);
        if (i >= visible) continue;
        int index = self.first + i;
        lv_label_set_text(item->name, choice_name(self.choices[index]));
        hf_center_label(item->name, 42, UI_MENU_ROW_HEIGHT / 2);
        hf_menu_item_place(item, top + i * UI_MENU_ROW_STEP, index + 1);
        lv_obj_set_flag(self.marks[i], LV_OBJ_FLAG_HIDDEN, index != self.current);
    }
    lv_group_focus_obj(self.items[self.focus - self.first].row);
    show_brief(self.choices[self.focus]);
}

static void clear_request(void)
{
#ifndef _WIN32
    if (self.fd >= 0) close(self.fd);
#endif
    self.fd = -1;
    self.request = IDLE;
}

static void query(request_t request)
{
    clear_request();
    self.request = request;
    self.last_poll = lv_tick_get();
#ifndef _WIN32
    self.fd = usb_control_request(request == RELEASE ? "release" : "status");
#endif
}

static void focus_choices(void)
{
    clear_request();
    uint32_t mask = self.func_mask & UIX_USB_MODE_MASK;
    if (!mask) mask = UIX_USB_MODE_MASK;
    const uint32_t required = UIX_USB_SELECT_CONNECTED | UIX_USB_SELECT_PLUGINS;
    int plugins = (self.func_mask & required) == required ?
                  ui_backend_usb_plugins(self.plugins, APPS_MAX) : 0;
    static const int order[] = {UIX_USB_CHOICE_EPASS, UIX_USB_CHOICE_FIDO,
                                UIX_USB_CHOICE_MTP, UIX_USB_CHOICE_CHARGE_ONLY};
    self.count = self.focus = 0;
    self.current = -1;
    self.moved = false;
    for (int i = 0; i < UIX_USB_CHOICE_COUNT; ++i) {
        int choice = order[i];
        if (choice == UIX_USB_CHOICE_CHARGE_ONLY)
            for (int j = 0; j < plugins; ++j)
                self.choices[self.count++] = UIX_USB_CHOICE_COUNT + j;
        if (!(mask & (1u << choice))) continue;
        if (self.func_mask & (1u << (choice + UIX_USB_CURRENT_SHIFT)))
            self.current = self.focus = self.count;
        self.choices[self.count++] = choice;
    }

    lv_group_t *group = screens_group();
    lv_group_remove_all_objs(group);
    lv_group_set_editing(group, false);
    for (int i = 0; i < LV_MIN(self.count, VISIBLE); ++i)
        lv_group_add_obj(group, self.items[i].row);
    render();
    if (plugins && self.current < 0) {
        self.started = lv_tick_get();
        query(PROBE);
    }
}

void screen_usbselect_reload(void)
{
    if (self.session_id && screens_current() == SCREEN_USBSELECT) focus_choices();
}

static void on_enter(lv_event_t *e)
{
    (void)e;
    focus_choices();
}

static void on_leave(lv_event_t *e)
{
    (void)e;
    clear_request();
}

void screen_usbselect_dismiss(void)
{
    clear_request();
    self.session_id = 0;
    if (screens_current() == SCREEN_USBSELECT) screen_show(self.return_screen);
}

static void finish(uix_state_t state, uint32_t choice)
{
    uix_session_finish(self.session_id, state, choice);
    screen_usbselect_dismiss();
}

static bool session_active(void)
{
    uint32_t id = 0;
    return uix_session_snapshot(&id, NULL, 0, NULL, 0, NULL) == UIX_KIND_USB_SELECT &&
           id == self.session_id;
}

static bool allowed(const usb_plugin_t *plugin)
{
    if (plugin->requires_bmc_hci && ui_backend_usb_flight_mode()) {
        lv_label_set_text(self.brief_body, "请先在「设置 → 连接与设备」中关闭飞行模式。");
        return false;
    }
    return true;
}

static void on_pick(lv_event_t *e)
{
    if (self.request > PROBE) return;
    int index = self.first + (int)(uintptr_t)lv_event_get_user_data(e);
    if (index >= self.count) return;
    int choice = self.choices[index];
    if (choice < UIX_USB_CHOICE_COUNT) {
        finish(UIX_CONFIRMED, choice);
        return;
    }
    clear_request();
    self.focus = index;
    if (!session_active() || !allowed(&self.plugins[choice - UIX_USB_CHOICE_COUNT])) return;
    self.started = lv_tick_get();
    lv_label_set_text(self.brief_body, "正在切换 USB 模式…");
    query(CHECK);
}

void screen_usbselect_tick(void)
{
    request_t request = self.request;
    if (request == IDLE) return;
    if (!session_active()) {
        clear_request();
        return;
    }
    char active[sizeof(self.plugins[0].id)] = "";
    int result = -1;
    if (lv_tick_elaps(self.started) < (request == PROBE ? 500u : 4000u)) {
        if (request == WAIT_RELEASE && self.fd < 0) {
            if (lv_tick_elaps(self.last_poll) < 75) return;
            query(WAIT_RELEASE);
        }
#ifndef _WIN32
        if (self.fd >= 0)
            result = usb_control_poll(self.fd, request == RELEASE ? NULL : active, sizeof(active));
#endif
    }
    if (!result) return;
    clear_request();
    if (result < 0) {
        if (request != PROBE)
            lv_label_set_text(self.brief_body, "USB 模式切换失败，请检查连接后重试。");
        return;
    }
    if (request == PROBE) {
        for (int i = 0; i < self.count; ++i) {
            int slot = self.choices[i] - UIX_USB_CHOICE_COUNT;
            if (slot >= 0 && !strcmp(active, self.plugins[slot].id)) {
                self.current = i;
                if (!self.moved) self.focus = i;
                render();
                break;
            }
        }
        return;
    }
    const usb_plugin_t *plugin = &self.plugins[self.choices[self.focus] - UIX_USB_CHOICE_COUNT];
    if (request == RELEASE || (request == WAIT_RELEASE && *active)) {
        // release 的 OK 只表示通知已送达，必须等到旧进程真正放锁。
        self.request = WAIT_RELEASE;
        self.last_poll = lv_tick_get();
    } else if (*active) {
        if (!strcmp(active, plugin->id)) finish(UIX_CANCELLED, 0);
        else query(RELEASE);
    } else if (session_active() && allowed(plugin)) {
        if (ui_backend_usb_launch(plugin) == 0) finish(UIX_CANCELLED, 0);
        else lv_label_set_text(self.brief_body, "无法启动 USB 模式，请检查应用是否已安装。");
    }
}

void screen_usbselect_escape(void)
{
    finish(UIX_DENIED, 0);
}

bool screen_usbselect_key(uint32_t key)
{
    if (key == LV_KEY_ESC) {
        screen_usbselect_escape();
        return true;
    }
    if (self.request > PROBE) return true;
    if (key != LV_KEY_LEFT && key != LV_KEY_RIGHT) return false;
    self.moved = true;
    int focus = LV_CLAMP(0, self.focus + (key == LV_KEY_LEFT ? -1 : 1), self.count - 1);
    if (self.focus != focus) {
        self.focus = focus;
        render();
    }
    return true;
}

lv_obj_t *screen_usbselect_create(void)
{
    lv_obj_t *root = ui_screen_root_bare();
    self.summary = hf_panel(root, UI_MENU_X, 0, UI_MENU_WIDTH, 76, 241);
    dialog_icon(self.summary, UI_ICON_MOBILE_SCREEN);
    self.title = hf_label(self.summary, 42, 15, 152, UI_FONT_HEAD, "");
    self.hint = hf_label(self.summary, 14, 47, 176, UI_FONT_META, "");
    for (int i = 0; i < VISIBLE; ++i) {
        dialog_choice_create(&self.items[i], root, "", on_pick, (void *)(uintptr_t)i);
        lv_label_set_long_mode(self.items[i].name, LV_LABEL_LONG_DOT);
        lv_obj_set_height(self.items[i].name, S(27));
        self.marks[i] = hf_corner_icon(self.items[i].row, UI_ICON_CHECK);
    }

    lv_obj_t *brief = hf_panel(root, 12, 428, 336, 196, ui_theme_is_dark() ? 225 : 245);
    self.brief_title = hf_label(brief, 15, 14, 306, UI_FONT_HEAD, "");
    self.brief_body = hf_label(brief, 15, 46, 306, UI_FONT_BODY, "");
    lv_label_set_long_mode(self.brief_body, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_line_space(self.brief_body, S(2), 0);
    lv_obj_set_height(self.brief_body, S(142));
    lv_obj_set_height(self.brief_title, S(27));
    lv_label_set_long_mode(self.brief_title, LV_LABEL_LONG_DOT);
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

    lv_obj_add_event_cb(root, on_enter, LV_EVENT_SCREEN_LOAD_START, NULL);
    lv_obj_add_event_cb(root, on_leave, LV_EVENT_SCREEN_UNLOAD_START, NULL);
    return root;
}

void screen_usbselect_show(uint32_t session_id, uint32_t func_mask)
{
    if (screens_current() != SCREEN_USBSELECT) self.return_screen = screens_current();
    self.session_id = session_id;
    self.func_mask = func_mask;
    dialog_show(SCREEN_USBSELECT, self.summary, focus_choices);
}
