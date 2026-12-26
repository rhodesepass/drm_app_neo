#include "screen_manager.h"
#include "screen_usbselect.h"
#include "ui/font_registry.h"
#include "ui/ui_theme.h"
#include "ui/uix_session.h"
#include "utils/respath.h"

#include <assert.h>
#include <string.h>

static lv_group_t *group;
static lv_obj_t *home, *page;
static screen_id_t current = SCREEN_SETTINGS;
static bool display_available, display_launched;
static uint64_t now;

uint64_t get_mono_us(void) { return now; }
lv_group_t *screens_group(void) { return group; }
screen_id_t screens_current(void) { return current; }
bool apps_usb_display_available(void) { return display_available; }
int apps_launch_usb_display(void) { display_launched = true; return 0; }

void screen_show(screen_id_t id)
{
    current = id;
    lv_screen_load(id == SCREEN_USBSELECT ? page : home);
}

static uint32_t open_menu(uint32_t mask, unsigned count)
{
    uint32_t session = uix_session_usb_select_start(
        &(ipc_req_uix_usb_select_start_data_t){ .func_mask = mask, .timeout_ms = 1000 });
    assert(session);
    screen_usbselect_show(session, mask);
    assert(current == SCREEN_USBSELECT && lv_group_get_obj_count(group) == count);
    lv_obj_update_layout(page);
    lv_obj_t *summary = lv_obj_get_child(page, 0);
    lv_obj_t *last = lv_group_get_obj_by_index(group, count - 1);
    lv_obj_t *brief = lv_obj_get_child(page, -1);
    assert(lv_obj_get_y(summary) >= 0);
    assert(lv_obj_get_y(last) + lv_obj_get_height(last) < lv_obj_get_y(brief));
    return session;
}

static void check_result(uint32_t session, uint32_t state, uint32_t choice)
{
    uint32_t actual_state, actual_choice;
    assert(uix_session_poll(session, &actual_state, &actual_choice));
    assert(actual_state == state && actual_choice == choice);
    assert(current == SCREEN_SETTINGS);
}

static void exercise(void)
{
    const uint32_t connected = UIX_USB_SELECT_CONNECTED | UIX_USB_MODE_MASK;
    const uint32_t active = connected | UIX_USB_SELECT_MANUAL | (1u << 12);
    display_available = display_launched = false;
    uint32_t session = open_menu(0, 4);
    screen_usbselect_escape();
    check_result(session, UIX_DENIED, 0);
    session = open_menu(UIX_USB_MODE_MASK, 4);
    screen_usbselect_escape();
    check_result(session, UIX_DENIED, 0);

    session = open_menu(connected, 5);
    for (int i = 0; i < 3; ++i) lv_group_focus_next(group);
    lv_obj_update_layout(page);
    lv_obj_t *brief = lv_obj_get_child(page, -1);
    lv_obj_t *body = lv_obj_get_child(brief, 2);
    assert(strstr(lv_label_get_text(body), "关闭飞行模式"));
    assert(strstr(lv_label_get_text(body), "手机蓝牙管理和擦身通信暂停"));
    assert(strstr(lv_label_get_text(body), "切换 USB 模式或拔线后恢复"));
    assert(lv_obj_get_y(body) + lv_obj_get_height(body) <= lv_obj_get_height(brief));
    lv_obj_send_event(lv_group_get_focused(group), LV_EVENT_PRESSED, NULL);
    check_result(session, UIX_CONFIRMED, 4);
    assert(!display_launched);

    display_available = true;
    session = open_menu(active, 6);
    assert(lv_group_get_focused(group) == lv_group_get_obj_by_index(group, 3));
    assert(strstr(lv_label_get_text(body), "选择其他 USB 模式或拔线后恢复"));
    lv_group_focus_prev(group);
    lv_obj_send_event(lv_group_get_focused(group), LV_EVENT_PRESSED, NULL);
    check_result(session, UIX_CONFIRMED, UIX_USB_CHOICE_MTP);
    session = open_menu(active, 6);
    screen_usbselect_escape();
    check_result(session, UIX_DENIED, 0);
    session = open_menu(connected, 6);
    now += 1000001;
    assert(uix_session_tick());
    screen_usbselect_dismiss();
    check_result(session, UIX_TIMEOUT, 0);
    session = open_menu(connected | UIX_USB_SELECT_MANUAL | UIX_USB_SELECT_BLE_FAILED, 6);
    lv_obj_t *summary = lv_obj_get_child(page, 0);
    assert(!strcmp(lv_label_get_text(lv_obj_get_child(summary, 2)), "蓝牙接管失败"));
    assert(!lv_obj_has_flag(lv_obj_get_child(summary, 3), LV_OBJ_FLAG_HIDDEN));
    screen_usbselect_escape();
    check_result(session, UIX_DENIED, 0);
    session = open_menu(active, 6);
    lv_group_focus_next(group);
    lv_obj_send_event(lv_group_get_focused(group), LV_EVENT_PRESSED, NULL);
    assert(display_launched);
    screen_usbselect_dismiss();
    check_result(session, UIX_CANCELLED, 0);
}

int main(void)
{
    respath_init();
    lv_init();
    lv_display_t *display = lv_display_create(720, 1280);
    group = lv_group_create();
    lv_group_set_wrap(group, false);
    font_registry_init();
    home = lv_screen_active();
    for (int theme = 0; theme < ui_theme_count(); ++theme) {
        ui_theme_apply(theme);
        page = screen_usbselect_create();
        exercise();
        lv_obj_delete(page);
    }
    lv_group_delete(group);
    lv_display_delete(display);
    return 0;
}
