#include "screen_bluetooth.h"

#include "screen_common.h"
#include "screen_manager.h"
#include "system/bmc_ble_ctrl.h"
#include "ui/radio.h"
#include "ui_metrics.h"
#include "ui_screens/handoff.h"

#include <stdio.h>
#include <string.h>

typedef enum {
    BT_VIEW_LIST = 0,
    BT_VIEW_PAIR_QR,
    BT_VIEW_PAIR_NC,
    BT_VIEW_UNPAIR_CONFIRM,
} bt_view_t;

enum {
    BT_VISIBLE_ROWS = 6,
    BT_MAX_ITEMS = 3 + BMC_BLE_MAX_BONDS, /* BACK + PAIR_NEW + bonds + CLEAR_ALL */
    BT_POLL_MS = 300,
};

static struct {
    lv_obj_t *root, *panel, *title, *sub_name;
    /* List view */
    lv_obj_t *list_box, *row[BT_VISIBLE_ROWS], *row_name[BT_VISIBLE_ROWS], *row_val[BT_VISIBLE_ROWS];
    lv_obj_t *note, *count;
    /* Pairing QR subview */
    lv_obj_t *qr_box, *qr, *qr_name, *qr_hint;
    /* Numeric comparison / Unpair confirm subview */
    lv_obj_t *confirm_box, *confirm_title, *confirm_code, *confirm_peer;
    lv_obj_t *confirm_row[2], *confirm_label[2];

    bt_view_t mode;
    bmc_ble_name_info_t name_info;
    bmc_ble_bond_t bonds[BMC_BLE_MAX_BONDS];
    int bond_count;
    int focus;
    int confirm_focus;
    bool unpair_all;
    char pending_unpair_id[17];
    char pending_unpair_name[32];

    bmc_ble_pair_open_t pair_info;
    uint32_t nc_session_id;
    char nc_code[8];
    char nc_client[32];
    bool pair_window_active;
    bool usb_ble;
    uint32_t last_poll_ms;
} ui;

static int total_items(void)
{
    if (ui.usb_ble) return 1;
    /* 0: 返回设置, 1: 配对新设备, 2..2+bond_count-1: bonds, last (if bond_count>0): 清除全部设备 */
    return 2 + ui.bond_count + (ui.bond_count > 0 ? 1 : 0);
}

static bool set_text(lv_obj_t *label, const char *text)
{
    if (!label) return false;
    if (strcmp(lv_label_get_text(label), text) == 0) return false;
    lv_label_set_text(label, text);
    return true;
}

static const char *display_device_name(void)
{
    if (ui.name_info.alias[0]) return ui.name_info.alias;
    if (ui.name_info.default_name[0]) return ui.name_info.default_name;
    return "EPASS";
}

static void close_pair_if_open(void)
{
    if (ui.pair_window_active) {
        (void)bmc_ble_pair_close();
        ui.pair_window_active = false;
    }
}

static void refresh_backend(void)
{
    ui.usb_ble = radio_usb_ble();
    if (ui.usb_ble) {
        ui.focus = 0;
        ui.bond_count = 0;
        return;
    }
    (void)bmc_ble_get_name(&ui.name_info);
    int n = bmc_ble_list_bonds(ui.bonds);
    ui.bond_count = n > 0 ? n : 0;
    int count = total_items();
    if (ui.focus >= count) ui.focus = count - 1;
    if (ui.focus < 0) ui.focus = 0;
}

static void render(void)
{
    lv_obj_set_flag(ui.list_box, LV_OBJ_FLAG_HIDDEN, ui.mode != BT_VIEW_LIST);
    lv_obj_set_flag(ui.qr_box, LV_OBJ_FLAG_HIDDEN, ui.mode != BT_VIEW_PAIR_QR);
    lv_obj_set_flag(ui.confirm_box, LV_OBJ_FLAG_HIDDEN,
                    ui.mode != BT_VIEW_PAIR_NC && ui.mode != BT_VIEW_UNPAIR_CONFIRM);

    char header_name[64];
    snprintf(header_name, sizeof(header_name), "名称：%s", display_device_name());
    set_text(ui.sub_name, ui.usb_ble ? "电脑正使用本机蓝牙" : header_name);

    if (ui.mode == BT_VIEW_LIST) {
        int count = total_items();
        int max_start = count > BT_VISIBLE_ROWS ? count - BT_VISIBLE_ROWS : 0;
        int start = LV_CLAMP(0, ui.focus - 2, max_start);
        for (int i = 0; i < BT_VISIBLE_ROWS; ++i) {
            int idx = start + i;
            if (idx >= count) {
                lv_obj_add_flag(ui.row[i], LV_OBJ_FLAG_HIDDEN);
                continue;
            }
            lv_obj_remove_flag(ui.row[i], LV_OBJ_FLAG_HIDDEN);
            const char *name = "";
            const char *val = "";
            if (idx == 0) {
                name = "返回设置";
                val = "‹";
            } else if (idx == 1) {
                name = "配对新设备";
                val = "›";
            } else if (idx < 2 + ui.bond_count) {
                const bmc_ble_bond_t *b = &ui.bonds[idx - 2];
                name = b->name[0] ? b->name : b->bond_id;
                val = b->current ? "已连" : "解绑";
            } else {
                name = "清除全部设备";
                val = "›";
            }
            if (set_text(ui.row_name[i], name)) hf_center_label(ui.row_name[i], 10, 21);
            if (set_text(ui.row_val[i], val)) hf_center_label(ui.row_val[i], 210, 21);
            hf_row_selected(ui.row[i], idx == ui.focus);
        }
        if (ui.usb_ble)
            set_text(ui.note, "手机蓝牙管理已暂停。请切换 USB 模式或拔线后再配对。");
        else if (ui.focus == 1)
            set_text(ui.note, "打开扫码配对与 6 位比对码窗口（120 秒有效）。");
        else if (ui.focus >= 2 && ui.focus < 2 + ui.bond_count)
            set_text(ui.note, "轻触解绑该设备；最多保留 8 台（LRU 淘汰）。");
        else if (ui.bond_count > 0 && ui.focus == 2 + ui.bond_count)
            set_text(ui.note, "清空全部已配对手机与电脑。");
        else
            set_text(ui.note, ui.bond_count ? "轻触选择，长按返回设置。" : "尚无已配对设备，请选择「配对新设备」。");
        char cnt[20];
        snprintf(cnt, sizeof(cnt), "%d / %d", ui.focus + 1, count);
        set_text(ui.count, cnt);
        return;
    }

    if (ui.mode == BT_VIEW_PAIR_QR) {
        char hint[96];
        snprintf(hint, sizeof(hint), "%s\nApp 扫码或电脑运行 epntool pair",
                 display_device_name());
        set_text(ui.qr_name, hint);
        set_text(ui.qr_hint, "等待配对中 · 长按取消");
        return;
    }

    if (ui.mode == BT_VIEW_PAIR_NC) {
        set_text(ui.confirm_title, "核对配对码");
        char pretty[16];
        if (strlen(ui.nc_code) == 6)
            snprintf(pretty, sizeof(pretty), "%.3s %.3s", ui.nc_code, ui.nc_code + 3);
        else
            snprintf(pretty, sizeof(pretty), "%s", ui.nc_code);
        set_text(ui.confirm_code, pretty);
        char peer[64];
        snprintf(peer, sizeof(peer), "请求设备：%s", ui.nc_client[0] ? ui.nc_client : "未知设备");
        set_text(ui.confirm_peer, peer);
        if (set_text(ui.confirm_label[0], "拒绝")) hf_center_label(ui.confirm_label[0], 10, 22);
        if (set_text(ui.confirm_label[1], "确认配对")) hf_center_label(ui.confirm_label[1], 10, 22);
        hf_row_selected(ui.confirm_row[0], ui.confirm_focus == 0);
        hf_row_selected(ui.confirm_row[1], ui.confirm_focus == 1);
        return;
    }

    if (ui.mode == BT_VIEW_UNPAIR_CONFIRM) {
        set_text(ui.confirm_title, ui.unpair_all ? "清除全部设备" : "解除绑定");
        set_text(ui.confirm_code, ui.unpair_all ? "ALL" : ui.pending_unpair_name);
        set_text(ui.confirm_peer, ui.unpair_all
                 ? "确认清空全部已配对的蓝牙设备？"
                 : "确认解除该设备的蓝牙配对？");
        if (set_text(ui.confirm_label[0], "取消")) hf_center_label(ui.confirm_label[0], 10, 22);
        if (set_text(ui.confirm_label[1], "确认解绑")) hf_center_label(ui.confirm_label[1], 10, 22);
        hf_row_selected(ui.confirm_row[0], ui.confirm_focus == 0);
        hf_row_selected(ui.confirm_row[1], ui.confirm_focus == 1);
    }
}

static void start_pairing(void)
{
    if (!bmc_ble_pair_open(&ui.pair_info)) {
        set_text(ui.note, "无法开启蓝牙配对窗口，请稍后重试。");
        return;
    }
    ui.pair_window_active = true;
    ui.last_poll_ms = lv_tick_get();
    char url[160];
    snprintf(url, sizeof(url), "https://epnext.iccmc.cc/pair#v=1&mode=ble&id=%s&ticket=%s",
             ui.pair_info.id, ui.pair_info.ticket);
    lv_qrcode_update(ui.qr, url, (uint32_t)strlen(url));
    ui.mode = BT_VIEW_PAIR_QR;
    render();
}

bool screen_bluetooth_key(uint32_t key)
{
    if (key == LV_KEY_ESC) {
        if (ui.mode == BT_VIEW_LIST) {
            screen_show(SCREEN_SETTINGS);
            return true;
        }
        if (ui.mode == BT_VIEW_PAIR_NC)
            (void)bmc_ble_pair_confirm(ui.nc_session_id, false);
        close_pair_if_open();
        ui.mode = BT_VIEW_LIST;
        refresh_backend();
        render();
        return true;
    }

    if (ui.mode == BT_VIEW_PAIR_QR) {
        if (key == LV_KEY_ENTER) {
            close_pair_if_open();
            ui.mode = BT_VIEW_LIST;
            refresh_backend();
            render();
        }
        return true;
    }

    if (ui.mode == BT_VIEW_PAIR_NC || ui.mode == BT_VIEW_UNPAIR_CONFIRM) {
        if (key == LV_KEY_LEFT || key == LV_KEY_RIGHT) {
            ui.confirm_focus = ui.confirm_focus ? 0 : 1;
            render();
            return true;
        }
        if (key == LV_KEY_ENTER) {
            bool accept = ui.confirm_focus == 1;
            if (ui.mode == BT_VIEW_PAIR_NC) {
                (void)bmc_ble_pair_confirm(ui.nc_session_id, accept);
                if (!accept) close_pair_if_open();
                else ui.pair_window_active = false;
            } else if (accept) {
                (void)bmc_ble_unpair(ui.unpair_all ? "all" : ui.pending_unpair_id);
            }
            ui.mode = BT_VIEW_LIST;
            refresh_backend();
            render();
            return true;
        }
        return false;
    }

    /* BT_VIEW_LIST */
    int count = total_items();
    if (key == LV_KEY_LEFT || key == LV_KEY_RIGHT) {
        int step = key == LV_KEY_LEFT ? -1 : 1;
        ui.focus = LV_CLAMP(0, ui.focus + step, count - 1);
        render();
        return true;
    }
    if (key == LV_KEY_ENTER) {
        if (ui.focus == 0) {
            screen_show(SCREEN_SETTINGS);
            return true;
        }
        if (ui.focus == 1) {
            start_pairing();
            return true;
        }
        if (ui.focus >= 2 && ui.focus < 2 + ui.bond_count) {
            const bmc_ble_bond_t *b = &ui.bonds[ui.focus - 2];
            ui.unpair_all = false;
            snprintf(ui.pending_unpair_id, sizeof(ui.pending_unpair_id), "%s", b->bond_id);
            snprintf(ui.pending_unpair_name, sizeof(ui.pending_unpair_name), "%s",
                     b->name[0] ? b->name : b->bond_id);
            ui.confirm_focus = 0;
            ui.mode = BT_VIEW_UNPAIR_CONFIRM;
            render();
            return true;
        }
        if (ui.bond_count > 0 && ui.focus == 2 + ui.bond_count) {
            ui.unpair_all = true;
            ui.confirm_focus = 0;
            ui.mode = BT_VIEW_UNPAIR_CONFIRM;
            render();
            return true;
        }
    }
    return false;
}

void screen_bluetooth_tick(void)
{
    if (ui.usb_ble != radio_usb_ble()) {
        close_pair_if_open();
        ui.mode = BT_VIEW_LIST;
        ui.focus = 1;
        refresh_backend();
        render();
    }
    if (ui.mode != BT_VIEW_PAIR_QR && ui.mode != BT_VIEW_PAIR_NC) return;
    if (lv_tick_elaps(ui.last_poll_ms) < BT_POLL_MS) return;
    ui.last_poll_ms = lv_tick_get();

    bmc_ble_pair_status_t st;
    if (!bmc_ble_pair_status(&st)) return;

    if (st.state == BMC_BLE_PAIR_CONFIRM) {
        if (ui.mode != BT_VIEW_PAIR_NC || ui.nc_session_id != st.session_id) {
            ui.nc_session_id = st.session_id;
            snprintf(ui.nc_code, sizeof(ui.nc_code), "%s", st.code);
            snprintf(ui.nc_client, sizeof(ui.nc_client), "%s", st.client_name);
            ui.confirm_focus = 1;
            ui.mode = BT_VIEW_PAIR_NC;
            render();
        }
    } else if (st.state == BMC_BLE_PAIR_PAIRED) {
        ui.pair_window_active = false;
        ui.mode = BT_VIEW_LIST;
        refresh_backend();
        render();
        char msg[80];
        snprintf(msg, sizeof(msg), "配对成功：%s", st.client_name[0] ? st.client_name : st.bond_id);
        set_text(ui.note, msg);
    } else if (st.state == BMC_BLE_PAIR_IDLE) {
        ui.pair_window_active = false;
        ui.mode = BT_VIEW_LIST;
        refresh_backend();
        render();
        set_text(ui.note, "配对窗口已关闭或超时。");
    }
}

static void on_enter(lv_event_t *e)
{
    (void)e;
    lv_group_remove_all_objs(screens_group());
    close_pair_if_open();
    ui.mode = BT_VIEW_LIST;
    ui.focus = 1;
    refresh_backend();
    render();
}

static void on_leave(lv_event_t *e)
{
    (void)e;
    close_pair_if_open();
}

lv_obj_t *screen_bluetooth_create(void)
{
    ui.root = ui_screen_root();
    ui.panel = hf_panel(ui.root, 17, 70, 326, 500, LV_OPA_COVER);
    ui.title = hf_label_unclipped(ui.panel, 14, 12, 292, UI_FONT_TITLE, "蓝牙与设备");
    ui.sub_name = hf_label_unclipped(ui.panel, 14, 44, 296, UI_FONT_META, "");

    /* List subview */
    ui.list_box = lv_obj_create(ui.panel);
    lv_obj_remove_style_all(ui.list_box);
    lv_obj_remove_flag(ui.list_box, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(ui.list_box, S(0), S(68));
    lv_obj_set_size(ui.list_box, S(326), S(424));
    for (int i = 0; i < BT_VISIBLE_ROWS; ++i) {
        ui.row[i] = hf_row(ui.list_box, 9, i * 44, 308, 42);
        ui.row_name[i] = hf_label_unclipped(ui.row[i], 10, 0, 196, UI_FONT_BODY, "");
        ui.row_val[i] = hf_label_unclipped(ui.row[i], 210, 0, 88, UI_FONT_UI, "");
        lv_obj_set_style_text_align(ui.row_val[i], LV_TEXT_ALIGN_RIGHT, 0);
    }
    ui.note = hf_label(ui.list_box, 14, 286, 296, UI_FONT_BODY, "");
    lv_label_set_long_mode(ui.note, LV_LABEL_LONG_WRAP);
    ui.count = hf_label_unclipped(ui.list_box, 222, 390, 84, UI_FONT_META, "");
    lv_obj_set_style_text_align(ui.count, LV_TEXT_ALIGN_RIGHT, 0);

    /* QR pairing subview */
    ui.qr_box = lv_obj_create(ui.panel);
    lv_obj_remove_style_all(ui.qr_box);
    lv_obj_remove_flag(ui.qr_box, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(ui.qr_box, S(0), S(68));
    lv_obj_set_size(ui.qr_box, S(326), S(424));
    ui.qr = lv_qrcode_create(ui.qr_box);
    lv_qrcode_set_size(ui.qr, S(216));
    lv_qrcode_set_dark_color(ui.qr, lv_color_black());
    lv_qrcode_set_light_color(ui.qr, lv_color_white());
    lv_qrcode_set_quiet_zone(ui.qr, true);
    lv_obj_set_pos(ui.qr, S(55), S(16));
    ui.qr_name = hf_label(ui.qr_box, 14, 250, 296, UI_FONT_BODY, "");
    lv_label_set_long_mode(ui.qr_name, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(ui.qr_name, LV_TEXT_ALIGN_CENTER, 0);
    ui.qr_hint = hf_label_unclipped(ui.qr_box, 14, 376, 296, UI_FONT_META, "");
    lv_obj_set_style_text_align(ui.qr_hint, LV_TEXT_ALIGN_CENTER, 0);

    /* Confirm / Numeric Comparison subview */
    ui.confirm_box = lv_obj_create(ui.panel);
    lv_obj_remove_style_all(ui.confirm_box);
    lv_obj_remove_flag(ui.confirm_box, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(ui.confirm_box, S(0), S(68));
    lv_obj_set_size(ui.confirm_box, S(326), S(424));
    ui.confirm_title = hf_label_unclipped(ui.confirm_box, 14, 16, 296, UI_FONT_TITLE, "");
    lv_obj_set_style_text_align(ui.confirm_title, LV_TEXT_ALIGN_CENTER, 0);
    ui.confirm_code = hf_label_unclipped(ui.confirm_box, 14, 72, 296, UI_FONT_TITLE, "");
    lv_obj_set_style_text_align(ui.confirm_code, LV_TEXT_ALIGN_CENTER, 0);
    ui.confirm_peer = hf_label(ui.confirm_box, 14, 134, 296, UI_FONT_BODY, "");
    lv_label_set_long_mode(ui.confirm_peer, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(ui.confirm_peer, LV_TEXT_ALIGN_CENTER, 0);
    for (int i = 0; i < 2; ++i) {
        ui.confirm_row[i] = hf_row(ui.confirm_box, 9, 230 + i * 48, 308, 44);
        ui.confirm_label[i] = hf_label_unclipped(ui.confirm_row[i], 10, 0, 286, UI_FONT_BODY, "");
    }

    lv_obj_add_event_cb(ui.root, on_enter, LV_EVENT_SCREEN_LOAD_START, NULL);
    lv_obj_add_event_cb(ui.root, on_leave, LV_EVENT_SCREEN_UNLOAD_START, NULL);
    return ui.root;
}
