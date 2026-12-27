#include "screen_manager.h"
#include "ui_screens/ui_backend.h"
#include "apps/apps_cfg_parse.h"
#include "config.h"
#include "system/usb_control.h"
#include <stdio.h>
#include <unistd.h>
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
static uint64_t now;
static int installed, launched, flight, releases, response, launch_result;
static const char *active;
static bool releasing;
static apps_t catalog;
static const usb_plugin_t *expected;

uint64_t __wrap_get_mono_us(void) { return now; }
static uint32_t ticks(void) { return now / 1000; }
lv_group_t *screens_group(void) { return group; }
screen_id_t screens_current(void) { return current; }
bool ui_backend_usb_flight_mode(void) { return flight; }

int ui_backend_usb_plugins(usb_plugin_t *plugins, int capacity)
{
    if (catalog.app_count) return apps_usb_plugins(&catalog, plugins, capacity);
    assert(capacity >= installed);
    for (int i = 0; i < installed; ++i) {
        usb_plugin_t *p = &plugins[i];
        *p = (usb_plugin_t){ .requires_bmc_hci = i == 0 };
        p->uuid.data[0] = i;
        snprintf(p->id, sizeof(p->id), "plugin%d", i);
        snprintf(p->name, sizeof(p->name), "插件 %d", i);
        snprintf(p->description, sizeof(p->description), "功能说明 %d", i);
    }
    return installed;
}

int ui_backend_usb_launch(const usb_plugin_t *plugin)
{
    if (expected) {
        assert(uuid_compare(&plugin->uuid, &expected->uuid));
        assert(!strcmp(plugin->id, expected->id));
        expected = NULL;
        return 0;
    }
    assert(plugin->uuid.data[0] < installed);
    launched = plugin->uuid.data[0];
    return launch_result;
}

int usb_control_request(const char *command)
{
    releasing = !strcmp(command, "release");
    if (releasing) ++releases;
    else assert(!strcmp(command, "status"));
    int fd[2];
    assert(!pipe(fd));
    close(fd[1]);
    return fd[0];
}

int usb_control_poll(int fd, char *plugin, size_t capacity)
{
    assert(fd >= 0 && releasing == !plugin);
    if (plugin) snprintf(plugin, capacity, "%s", active);
    return response;
}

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

static void move(int steps)
{
    for (int i = 0; i < (steps > 0 ? steps : -steps); ++i)
        assert(screen_usbselect_key(steps > 0 ? LV_KEY_RIGHT : LV_KEY_LEFT));
}

static void pick(void)
{
    assert(!screen_usbselect_key(LV_KEY_ENTER));
    lv_obj_send_event(lv_group_get_focused(group), LV_EVENT_PRESSED, NULL);
}

static const char *brief(int child)
{
    return lv_label_get_text(lv_obj_get_child(lv_obj_get_child(page, -1), child));
}

static void exercise(void)
{
    const uint32_t connected = UIX_USB_SELECT_CONNECTED | UIX_USB_MODE_MASK;
    const uint32_t plugins = connected | UIX_USB_SELECT_PLUGINS;
    const uint32_t manual = plugins | UIX_USB_SELECT_MANUAL;
    installed = 2;
    response = 1;
    active = "";
    flight = releases = launch_result = 0;
    launched = -1;

    // 旧服务（含旧版 bit4）和未连主机时均不提供应用入口。
    uint32_t session = open_menu(0, 4);
    screen_usbselect_escape();
    check_result(session, UIX_DENIED, 0);
    session = open_menu(connected | (1u << 4), 4);
    screen_usbselect_escape();
    check_result(session, UIX_DENIED, 0);
    session = open_menu(UIX_USB_SELECT_PLUGINS | UIX_USB_MODE_MASK, 4);
    screen_usbselect_escape();
    check_result(session, UIX_DENIED, 0);
    installed = 0;
    session = open_menu(plugins, 4);
    installed = 2;
    screen_usbselect_reload();
    assert(lv_group_get_obj_count(group) == 6);
    move(3);
    assert(!strcmp(brief(1), "插件 0") && !strcmp(brief(2), "功能说明 0"));
    flight = 1;
    pick();
    assert(strstr(brief(2), "关闭飞行模式") && launched == -1);
    flight = 0;
    pick();
    screen_usbselect_tick();
    check_result(session, UIX_CANCELLED, 0);
    assert(launched == 0 && !releases);

    active = "plugin0";
    launched = -1;
    session = open_menu(manual, 6);
    screen_usbselect_tick();
    assert(lv_group_get_focused(group) == lv_group_get_obj_by_index(group, 3));
    pick();
    screen_usbselect_tick();
    check_result(session, UIX_CANCELLED, 0);
    assert(launched == -1 && !releases);
    session = open_menu(manual, 6);
    screen_usbselect_tick();
    move(-1);
    pick();
    check_result(session, UIX_CONFIRMED, UIX_USB_CHOICE_MTP);
    assert(launched == -1 && !releases);

    session = open_menu(manual, 6);
    screen_usbselect_tick();
    move(1);
    pick();
    screen_usbselect_tick();
    assert(releases == 1 && launched == -1);
    screen_usbselect_tick();
    now += 80000;
    screen_usbselect_tick();
    assert(launched == -1);
    active = "";
    now += 80000;
    screen_usbselect_tick();
    assert(launched == 1);
    check_result(session, UIX_CANCELLED, 0);

    // 即使注册满 64 个应用，全部 68 项也可通过六行窗口访问。
    installed = APPS_MAX;
    launched = -1;
    session = open_menu(manual, 6);
    move(APPS_MAX + 8);
    assert(!strcmp(brief(1), "仅充电"));
    move(-1);
    assert(!strcmp(brief(1), "插件 63"));
    pick();
    screen_usbselect_tick();
    assert(launched == APPS_MAX - 1);
    check_result(session, UIX_CANCELLED, 0);

    session = open_menu(manual, 6);
    launched = -1;
    move(10);
    pick();
    installed = 0;
    screen_usbselect_reload();
    screen_usbselect_tick();
    assert(launched == -1 && lv_group_get_obj_count(group) == 4);
    assert(screen_usbselect_key(LV_KEY_ESC));
    check_result(session, UIX_DENIED, 0);

    installed = 2;
    session = open_menu(manual, 6);
    move(3);
    pick();
    response = 0;
    screen_usbselect_tick();
    now += 1000001;
    assert(uix_session_tick());
    response = 1;
    screen_usbselect_tick();
    screen_usbselect_dismiss();
    assert(launched == -1);
    check_result(session, UIX_TIMEOUT, 0);

    session = open_menu(manual | UIX_USB_SELECT_BLE_FAILED, 6);
    lv_obj_t *summary = lv_obj_get_child(page, 0);
    assert(!strcmp(lv_label_get_text(lv_obj_get_child(summary, 2)), "蓝牙接管失败"));
    assert(!lv_obj_has_flag(lv_obj_get_child(summary, 3), LV_OBJ_FLAG_HIDDEN));
    screen_usbselect_escape();
    check_result(session, UIX_DENIED, 0);
    session = open_menu(manual | UIX_USB_SELECT_PLUGIN_FAILED, 6);
    assert(!strcmp(lv_label_get_text(lv_obj_get_child(summary, 2)), "USB 模式启动失败"));
    move(4);
    pick();
    response = -1;
    screen_usbselect_tick();
    assert(launched == -1 && strstr(brief(2), "切换失败"));
    response = 1;
    launch_result = -1;
    pick();
    screen_usbselect_tick();
    assert(strstr(brief(2), "无法启动"));
    screen_usbselect_escape();
    check_result(session, UIX_DENIED, 0);
}

// 可选参数为已解包的插件目录。用实际配置和入口走到启动边界，不运行包内程序。
static void exercise_packages(int count, char **dirs)
{
    assert(count > 0 && count <= APPS_MAX);
    active = "";
    response = 1;
    flight = 0;
    catalog.app_count = count;
    for (int i = 0; i < count; ++i) {
        app_entry_t *app = &catalog.apps[i];
        assert(!apps_cfg_try_load(&catalog, app, dirs[i], APP_SOURCE_NAND, i));
        assert(app->usb_mode.id[0]);
    }
    for (int i = 0; i < count; ++i) {
        expected = &catalog.apps[i].usb_mode;
        uint32_t session = open_menu(UIX_USB_SELECT_CONNECTED | UIX_USB_SELECT_PLUGINS |
                                     UIX_USB_MODE_MASK, LV_MIN(count + 4, 6));
        move(3 + i);
        assert(!strcmp(brief(1), expected->name));
        assert(!strcmp(brief(2), expected->description));
        printf("%s: %s (%s --usb)\n", expected->id, brief(1), catalog.apps[i].executable_path);
        pick();
        screen_usbselect_tick();
        assert(!expected);
        check_result(session, UIX_CANCELLED, 0);
    }
    catalog.app_count = 0;
}

int main(int argc, char **argv)
{
    respath_init();
    lv_init();
    lv_tick_set_cb(ticks);
    lv_display_t *display = lv_display_create(720, 1280);
    group = lv_group_create();
    lv_group_set_wrap(group, false);
    font_registry_init();
    home = lv_screen_active();
    for (int theme = 0; theme < ui_theme_count(); ++theme) {
        ui_theme_apply(theme);
        page = screen_usbselect_create();
        exercise();
        if (argc > 1) exercise_packages(argc - 1, argv + 1);
        lv_obj_delete(page);
    }
    lv_group_delete(group);
    lv_display_delete(display);
    return 0;
}
