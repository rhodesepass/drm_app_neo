#include "media_ui.h"
#include "screen_common.h"
#include "ui_metrics.h"
#include "ui/font_registry.h"
#include "ui/radio_icons.h"
#include "ui_screens/handoff.h"
#include "screen_manager.h"
#include "screen_wifi.h"
#include "epnetwork.h"
#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct epnetwork_ui epnetwork_ui_t;
static void epnetwork_ui_destroy(epnetwork_ui_t *view);

enum page { MENU, NETWORKS, SSID, PASSWORD, CODE };
enum operation { REFRESH, SCAN, CREATE_AP, JOIN, STOP, FORGET, ISSUE_PAIR };
enum code_mode { PAIR_CODE, WIFI_CODE, DEVICE_CODE };
enum menu_item { MENU_EXIT, MENU_SCAN, MENU_MANUAL, MENU_AP, MENU_QR, MENU_STOP, MENU_FORGET };

struct epnetwork_ui {
    lv_obj_t *root, *title, *summary, *notice, *hint, *qr;
    lv_obj_t *rows[6], *names[6], *values[6], *counter;
    enum page page;
    int selected, group, count;
    bool uppercase, working, status_valid, password_required, pending_tap;
    bool pair_failed;
    epnetwork_lease_t lease;
    char saved[33], next_saved[33];
    enum code_mode code;
    char ssid[33], password[64], qr_payload[EPNETWORK_PAIR_QR_MAX];
    char pair_payload[EPNETWORK_PAIR_QR_MAX], next_pair[EPNETWORK_PAIR_QR_MAX];
    epnetwork_status_t status;
    epnetwork_ap_t aps[EPNETWORK_MAX_APS];
    pthread_t thread;
    atomic_bool finished;
    enum operation job;
    int result, status_result;
    epnetwork_status_t next_status;
    uint32_t refreshed, issued_at;
};

static const char *const menu[] = {
    "返回设置", "扫描附近网络", "手动输入网络", "创建临时热点", "查看连接二维码", "关闭临时热点", "忘记已保存网络",
};


static void *perform(void *opaque)
{
    epnetwork_ui_t *view = opaque;
    switch (view->job) {
    case REFRESH: view->result = 0; break;
    case SCAN: view->result = epnetwork_scan(view->aps, EPNETWORK_MAX_APS); break;
    case CREATE_AP: view->result = epnetwork_acquire(&view->lease, EPNETWORK_AP, &view->next_status); break;
    case JOIN: view->result = epnetwork_trial(view->ssid, view->password); break;
    case STOP: view->result = epnetwork_release(&view->lease); break;
    case FORGET: view->result = epnetwork_forget(); break;
    case ISSUE_PAIR: view->result = epnetwork_pair_qr(view->next_pair, sizeof(view->next_pair)); break;
    }
    if (epnetwork_saved_name(view->next_saved) < 0) view->next_saved[0] = 0;
    view->status_result = epnetwork_status(&view->next_status);
    atomic_store(&view->finished, true);
    return NULL;
}

static bool start(epnetwork_ui_t *view, enum operation job)
{
    view->job = job;
    view->refreshed = lv_tick_get();
    atomic_store(&view->finished, false);
    view->working = pthread_create(&view->thread, NULL, perform, view) == 0;
    if (!view->working) lv_label_set_text(view->notice, "无法启动网络操作");
    return view->working;
}

static void switch_page(epnetwork_ui_t *view, enum page page)
{
    view->page = page;
    view->selected = page == MENU ? MENU_SCAN : 0;
    view->group = -1;
    if (page == CODE) {
        view->code = PAIR_CODE;
        view->pair_failed = false;
    }
    lv_label_set_text(view->notice, "");
}

static int key_group(int i)
{
    if (i < MEDIA_KEYBOARD_TAB) return i;
    return i + 1;
}

static const char *item_label(void *opaque, int index, char *buffer, size_t size)
{
    epnetwork_ui_t *view = opaque;
    if (view->page == MENU) return menu[index];
    if (view->page == NETWORKS) {
        if (index == view->count) return "手动输入网络";
        return view->aps[index].ssid;
    }
    if (view->group >= 0) {
        snprintf(buffer, size, "%c", media_keyboard_char(view->group, index, view->uppercase));
        return buffer;
    }
    if (!index) return view->page == SSID ? "下一步" : "试连并保存";
    return media_keyboard_group_label(key_group(index), view->uppercase, buffer, size);
}

static int items(const epnetwork_ui_t *view)
{
    switch (view->page) {
    case MENU: return sizeof(menu) / sizeof(menu[0]);
    case NETWORKS: return view->count + 1;
    case CODE: return 0;
    default: return view->group < 0 ? media_keyboard_group_count() - 1 :
                                    media_keyboard_char_count(view->group);
    }
}

static void render(epnetwork_ui_t *view)
{
    const epnetwork_status_t *status = &view->status;
    const char *title = "无线网络";
    static const char *const help[] = {
        "回到连接与设备。", "搜索附近的 2.4 GHz 网络。", "输入隐藏网络的名称和密码。",
        "创建用于手机管理的临时热点。", "显示配对码、热点或设备链接。",
        "断开本页创建的热点。", "删除已保存的 Wi-Fi 凭据。"
    };
    const char *hint = view->page == MENU ? help[view->selected] : "滑动选择　轻触确认　长按返回";
    char summary[176] = "";
    bool qr_ready = false;
    if (view->page == SSID) {
        title = "输入网络名称";
        snprintf(summary, sizeof(summary), "%s", *view->ssid ? view->ssid : "使用字符菜单输入 SSID");
    } else if (view->page == PASSWORD) {
        title = "输入 Wi-Fi 密码";
        snprintf(summary, sizeof(summary), "%s\n密码  %s", view->ssid,
                 *view->password ? view->password : view->password_required ? "请选择字符" : "开放网络留空");
    } else if (view->page == NETWORKS) {
        title = "选择 2.4 GHz 网络";
        if (!view->count) strcpy(summary, "未发现附近网络，可手动输入。");
        else if (view->selected < view->count) {
            const epnetwork_ap_t *ap = &view->aps[view->selected];
            snprintf(summary, sizeof(summary), "%s  ·  %s", ap->secured ? "需要密码" : "开放网络", ap->ssid);
        } else strcpy(summary, "输入未列出的网络名称。");
    } else if (view->page == CODE) {
        title = view->code == PAIR_CODE ? "扫码配对" : view->code == WIFI_CODE ? "加入热点" : "设备链接";
        if (view->status_valid && status->state == EPNETWORK_READY) {
            char payload[EPNETWORK_PAIR_QR_MAX];
            if (view->code == PAIR_CODE) {
                strcpy(payload, view->pair_payload);
                qr_ready = *payload != 0;
                snprintf(summary, sizeof(summary), "%s\n%s", status->ssid, status->url);
                hint = "滑动刷新配对码 · 轻触切换二维码";
            } else if (view->code == WIFI_CODE) {
                qr_ready = epnetwork_wifi_qr(status, payload, sizeof(payload)) >= 0;
                snprintf(summary, sizeof(summary), "%s\n密码  %s", status->ssid, status->ap_password);
                hint = "扫码加入热点 · 轻触切换到设备链接";
            } else {
                snprintf(payload, sizeof(payload), "%s", status->url);
                qr_ready = *payload != 0;
                snprintf(summary, sizeof(summary), "%s\n%s", status->ssid, status->url);
                hint = "打开设备链接 · 轻触返回配对码";
            }
            if (qr_ready && strcmp(view->qr_payload, payload)) {
                qr_ready = lv_qrcode_update(view->qr, payload, strlen(payload)) == LV_RESULT_OK;
                if (qr_ready) strcpy(view->qr_payload, payload);
            }
        } else {
            const char *message = "等待 Wi-Fi 就绪…";
            if (view->status_valid && status->state == EPNETWORK_DOWN) message = "Wi-Fi 已关闭。";
            if (view->status_valid && status->state == EPNETWORK_FAILED) message = "连接失败，请检查密码和信号。";
            snprintf(summary, sizeof(summary), "%s", message);
        }
    } else if (!view->status_valid) {
        strcpy(summary, "正在读取无线状态…");
    } else {
        static const char *const state[] = {"Wi-Fi 已关闭", "正在连接", "已连接", "连接失败"};
        if (status->state == EPNETWORK_DOWN)
            snprintf(summary, sizeof(summary), "已保存  %s", *view->saved ? view->saved : "暂无网络");
        else snprintf(summary, sizeof(summary), "%s  %s", state[status->state], status->ssid);
    }
    lv_label_set_text(view->title, title);
    hf_center_label(view->title, 50, 34);
    lv_label_set_text(view->summary, summary);
    lv_label_set_text(view->hint, hint);
    bool editing = view->page == SSID || view->page == PASSWORD;
    int count = items(view);
    int first = LV_CLAMP(0, view->selected - 2, LV_MAX(0, count - 6));
    int top = editing ? 116 : 60;
    media_visible(view->qr, qr_ready);
    lv_obj_set_y(view->summary, S(editing ? 54 : view->page == CODE ? 304 : 340));
    lv_obj_set_height(view->summary, S(editing ? 60 : view->page == CODE ? 48 : 24));
    for (int i = 0; i < 6; ++i) {
        int index = first + i;
        media_visible(view->rows[i], index < count);
        if (index >= count) continue;
        lv_obj_set_y(view->rows[i], S(top + 44*i));
        char buf[96], value[32] = "›";
        const char *name = item_label(view, index, buf, sizeof(buf));
        if (view->page == MENU && index == MENU_EXIT) strcpy(value, "‹");
        if (view->page == NETWORKS && index < view->count)
            snprintf(value, sizeof(value), "%d dBm", view->aps[index].rssi);
        if (editing && view->group >= 0) strcpy(value, "输入");
        lv_label_set_text(view->names[i], name);
        lv_label_set_text(view->values[i], value);
        hf_center_label(view->names[i], 10, 22);
        hf_center_label(view->values[i], 210, 22);
        hf_row_selected(view->rows[i], index == view->selected);
    }
    if (count) lv_label_set_text_fmt(view->counter, "%d / %d", view->selected + 1, count);
    else lv_label_set_text(view->counter, "");
    lv_obj_set_y(view->notice, S(editing ? 384 : 368));
    lv_obj_set_height(view->notice, S(editing ? 46 : 48));
    lv_obj_set_width(view->hint, S(count ? 217 : 296));
}

static void complete(epnetwork_ui_t *view)
{
    pthread_join(view->thread, NULL);
    view->working = false;
    strcpy(view->saved, view->next_saved);
    view->refreshed = lv_tick_get();
    const epnetwork_status_t *next = &view->next_status;
    bool same_network = view->status_valid && view->status_result == 0 &&
                        next->state == EPNETWORK_READY && view->status.mode == next->mode &&
                        !strcmp(view->status.url, next->url) && !strcmp(view->status.token, next->token);
    if (!same_network) {
        view->pair_payload[0] = 0;
        view->pair_failed = false;
    }
    view->status_valid = view->status_result == 0;
    if (view->status_valid) view->status = *next;
    if (view->result < 0) {
        if (view->job == ISSUE_PAIR) {
            view->pair_failed = true;
            lv_label_set_text_fmt(view->notice, "无法生成配对码（%d）", -view->result);
        } else if (view->result == -EBUSY && view->job == SCAN)
            lv_label_set_text(view->notice, "请先断开热点或退出无线副屏，再扫描。");
        else if (view->result == -EINVAL && view->job == JOIN)
            lv_label_set_text(view->notice, "密码须为 8–63 字节，开放网络留空。");
        else if (view->result == -EPERM) lv_label_set_text(view->notice, "请先关闭飞行模式。");
        else if (view->result == -EBUSY) lv_label_set_text(view->notice, "Wi-Fi 正在使用，请先结束当前会话。");
        else if (view->job == JOIN) lv_label_set_text(view->notice, "试连或保存失败，请检查网络和密码。");
        else lv_label_set_text_fmt(view->notice, "操作失败（%d）", -view->result);
    } else if (view->job == SCAN) {
        view->count = view->result;
        switch_page(view, NETWORKS);
    } else if (view->job == CREATE_AP || view->job == JOIN) {
        memset(view->password, 0, sizeof(view->password));
        switch_page(view, view->job == JOIN ? MENU : CODE);
        if (view->job == JOIN) lv_label_set_text(view->notice, "试连成功，已保存并断开。");
    } else if (view->job == ISSUE_PAIR && same_network) {
        strcpy(view->pair_payload, view->next_pair);
        view->issued_at = lv_tick_get();
        lv_label_set_text(view->notice, "");
    } else if (view->job == STOP || view->job == FORGET) {
        switch_page(view, MENU);
    } else if (view->status_result < 0 && !view->status_valid) {
        lv_label_set_text_fmt(view->notice, "无法读取无线状态（%d）", -view->status_result);
    }
    render(view);
}

static void manual_network(epnetwork_ui_t *view)
{
    view->ssid[0] = view->password[0] = 0;
    view->uppercase = false;
    view->password_required = false;
    switch_page(view, SSID);
}

static void connect_network(epnetwork_ui_t *view)
{
    if (view->password_required && strlen(view->password) < 8) {
        lv_label_set_text(view->notice, "此网络需要至少 8 字节的密码。");
        return;
    }
    if (start(view, JOIN)) lv_label_set_text(view->notice, "正在试连，成功后保存并断开…");
}

static void edit(epnetwork_ui_t *view)
{
    char *value = view->page == SSID ? view->ssid : view->password;
    size_t limit = view->page == SSID ? sizeof(view->ssid) - 1 : sizeof(view->password) - 1;
    size_t length = strlen(value);
    int index = view->selected;
    if (view->group >= 0) {
        if (length < limit) {
            value[length] = media_keyboard_char(view->group, index, view->uppercase);
            value[length + 1] = 0;
        }
        view->selected = view->group - 1;
        view->group = -1;
        return;
    }
    int group = key_group(index);
    if (group == MEDIA_KEYBOARD_ENTER) {
        if (view->page == PASSWORD) connect_network(view);
        else if (*value) switch_page(view, PASSWORD);
        else lv_label_set_text(view->notice, "请输入网络名称。");
    } else if (group == MEDIA_KEYBOARD_BACKSPACE) {
        if (length) value[length - 1] = 0;
    } else if (group == MEDIA_KEYBOARD_SPACE) {
        if (length < limit) { value[length] = ' '; value[length + 1] = 0; }
    } else if (group == MEDIA_KEYBOARD_CASE) {
        view->uppercase = !view->uppercase;
    } else {
        view->group = group;
        view->selected = 0;
    }
}

static bool epnetwork_ui_update(epnetwork_ui_t *view, media_action_t action)
{
    if (view->working && atomic_load(&view->finished)) complete(view);
    if (view->working && view->job != REFRESH) return true;
    if (view->working && action == MEDIA_TAP) {
        view->pending_tap = true;
        return true;
    }
    if (!view->working && action == MEDIA_IDLE && view->pending_tap) action = MEDIA_TAP;
    if (action != MEDIA_IDLE) view->pending_tap = false;
    if (action == MEDIA_IDLE) {
        if (!view->working && (view->page == MENU || view->page == CODE)) {
            bool show_pair = view->page == CODE && view->code == PAIR_CODE &&
                             view->status_valid && view->status.state == EPNETWORK_READY;
            if (show_pair && *view->pair_payload &&
                lv_tick_elaps(view->issued_at) >= 1000u * EPNETWORK_PAIR_TICKET_SECONDS) {
                view->pair_payload[0] = 0;
                render(view);
            }
            if (show_pair && !*view->pair_payload && !view->pair_failed) start(view, ISSUE_PAIR);
            else if (lv_tick_elaps(view->refreshed) >= 1000) start(view, REFRESH);
        }
        return true;
    }
    if (action == MEDIA_HOLD) {
        if (view->page == MENU) return false;
        if (view->group >= 0) {
            view->selected = view->group - 1;
            view->group = -1;
        } else switch_page(view, MENU);
    } else if ((action == MEDIA_UP || action == MEDIA_DOWN) && view->page == CODE &&
               view->code == PAIR_CODE) {
        view->pair_payload[0] = 0;
        view->pair_failed = false;
        lv_label_set_text(view->notice, "");
    } else if (action == MEDIA_UP && view->selected > 0) {
        view->selected--;
    } else if (action == MEDIA_DOWN && view->selected + 1 < items(view)) {
        view->selected++;
    } else if (action == MEDIA_TAP && !view->working) {
        switch (view->page) {
        case MENU:
            switch (view->selected) {
            case MENU_SCAN: if (start(view, SCAN)) lv_label_set_text(view->notice, "正在扫描附近网络…"); break;
            case MENU_MANUAL: manual_network(view); break;
            case MENU_AP:
                if (view->status_valid && view->status.mode == EPNETWORK_AP) {
                    switch_page(view, CODE);
                } else if (start(view, CREATE_AP)) lv_label_set_text(view->notice, "正在创建热点…");
                break;
            case MENU_QR: switch_page(view, CODE); break;
            case MENU_FORGET: start(view, FORGET); break;
            case MENU_STOP:
                if (!view->lease.token[0]) lv_label_set_text(view->notice, "本页没有创建临时热点。");
                else if (start(view, STOP)) lv_label_set_text(view->notice, "正在断开连接…");
                break;
            default: return false;
            }
            break;
        case NETWORKS:
            if (view->selected == view->count) manual_network(view);
            else {
                const epnetwork_ap_t *ap = &view->aps[view->selected];
                strcpy(view->ssid, ap->ssid);
                view->password[0] = 0;
                view->password_required = ap->secured;
                view->uppercase = false;
                if (ap->secured) switch_page(view, PASSWORD);
                else connect_network(view);
            }
            break;
        case CODE:
            if (view->code == PAIR_CODE) view->code = view->status.mode == EPNETWORK_AP ? WIFI_CODE : DEVICE_CODE;
            else if (view->code == WIFI_CODE) view->code = DEVICE_CODE;
            else view->code = PAIR_CODE;
            lv_label_set_text(view->notice, "");
            view->pair_failed = false;
            break;
        default: edit(view); break;
        }
    }
    render(view);
    return true;
}

static epnetwork_ui_t *create(lv_obj_t *parent)
{
    epnetwork_ui_t *view = calloc(1, sizeof(*view));
    if (!view) return NULL;
    atomic_init(&view->finished, false);
    view->root = hf_panel(parent, 16, 90, 328, 460, ui_theme_is_dark() ? 235 : 245);
    lv_obj_t *icon = hf_label_unclipped(view->root, 16, 0, 26, UI_FONT_BODY, UI_ICON_WIFI);
    lv_obj_set_style_text_font(icon, font_get(FONT_ICON, UI_FONT_BODY), 0);
    lv_obj_set_style_text_align(icon, LV_TEXT_ALIGN_CENTER, 0);
    hf_center_label(icon, 16, 34);
    view->title = hf_label_unclipped(view->root, 50, 0, 250, UI_FONT_HEAD, "");
    view->summary = hf_label(view->root, 14, 44, 296, UI_FONT_META, "");
    lv_label_set_long_mode(view->summary, LV_LABEL_LONG_DOT);
    for (int i = 0; i < 6; ++i) {
        view->rows[i] = hf_row(view->root, 8, 60 + i*44, 310, 44);
        view->names[i] = hf_label_unclipped(view->rows[i], 10, 0, 196, UI_FONT_BODY, "");
        lv_label_set_long_mode(view->names[i], LV_LABEL_LONG_DOT);
        lv_obj_set_height(view->names[i], S(26));
        view->values[i] = hf_label_unclipped(view->rows[i], 210, 0, 88, UI_FONT_UI, "");
        lv_obj_set_style_text_align(view->values[i], LV_TEXT_ALIGN_RIGHT, 0);
    }
    view->notice = hf_label(view->root, 16, 368, 296, UI_FONT_UI, "");
    view->hint = hf_label(view->root, 16, 425, 217, UI_FONT_META, "");
    view->counter = hf_label_unclipped(view->root, 240, 425, 66, UI_FONT_META, "");
    lv_obj_set_style_text_align(view->counter, LV_TEXT_ALIGN_RIGHT, 0);
    view->qr = lv_qrcode_create(view->root);
    lv_qrcode_set_size(view->qr, S(224));
    lv_qrcode_set_dark_color(view->qr, lv_color_black());
    lv_qrcode_set_light_color(view->qr, lv_color_white());
    lv_qrcode_set_quiet_zone(view->qr, true);
    lv_obj_set_pos(view->qr, S(52), S(66));
    switch_page(view, MENU);
    render(view);
    start(view, REFRESH);
    return view;
}

static void epnetwork_ui_destroy(epnetwork_ui_t *view)
{
    if (!view) return;
    if (view->working) pthread_join(view->thread, NULL);
    epnetwork_release(&view->lease);
    if (view->root) lv_obj_delete(view->root);
    memset(view->password, 0, sizeof(view->password));
    free(view);
}

static epnetwork_ui_t *active;

static void wifi_event(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_SCREEN_LOADED) {
        if (!active) active = create(lv_screen_active());
    } else {
        epnetwork_ui_destroy(active);
        active = NULL;
    }
}

lv_obj_t *screen_wifi_create(void)
{
    lv_obj_t *root = ui_screen_root_bare();
    lv_obj_set_style_bg_opa(root, LV_OPA_TRANSP, 0);
    lv_obj_add_event_cb(root, wifi_event, LV_EVENT_SCREEN_LOADED, NULL);
    lv_obj_add_event_cb(root, wifi_event, LV_EVENT_SCREEN_UNLOADED, NULL);
    return root;
}

void screen_wifi_tick(void)
{
    if (active && !epnetwork_ui_update(active, MEDIA_IDLE)) screen_show(SCREEN_SETTINGS);
}

bool screen_wifi_key(uint32_t key)
{
    media_action_t action = key == LV_KEY_LEFT ? MEDIA_UP : key == LV_KEY_RIGHT ? MEDIA_DOWN :
                            key == LV_KEY_ENTER ? MEDIA_TAP : key == LV_KEY_ESC ? MEDIA_HOLD : MEDIA_IDLE;
    if (!active || !epnetwork_ui_update(active, action)) screen_show(SCREEN_SETTINGS);
    return true;
}
