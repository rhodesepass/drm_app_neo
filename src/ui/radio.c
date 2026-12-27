#include "radio.h"
#include "radio_icons.h"
#include "ui/font_registry.h"
#include "ui_screens/handoff.h"
#include "system/usb_control.h"
#include <string.h>
#include "ui_metrics.h"
#include <epnetwork.h>
#include <stdatomic.h>

static atomic_int flags = -1, pending, failed;
static atomic_bool usb_ble;
static lv_obj_t *strip, *mode;
static int displayed, strip_width;
static bool displayed_usb_ble;

bool radio_usb_ble(void)
{
    return atomic_load(&usb_ble);
}

int radio_flight(void)
{
    if (atomic_load(&pending)) return -2;
    if (atomic_load(&failed)) return -3;
    int value = atomic_load(&flags);
    return value < 0 ? -1 : !!(value & EPNETWORK_FLIGHT);
}

void radio_toggle(void)
{
    int value = atomic_load(&flags);
    if (value >= 0 && !atomic_load(&pending))
        atomic_store(&pending, value & EPNETWORK_FLIGHT ? -1 : 1);
}

void radio_sample(void)
{
    int request = atomic_load(&pending);
    // 在执行飞行模式切换前重新核对接管状态。服务忙时保留上次结果。
    int adapter = usb_control_ble_status();
    if (adapter >= 0) atomic_store(&usb_ble, adapter != 0);
    int result = 0;
    if (request) result = radio_usb_ble() ? -1 : epnetwork_flight(request > 0);
    int value = epnetwork_radio();
    atomic_store(&flags, value);
    if (request) {
        atomic_store(&failed, result < 0);
        atomic_store(&pending, 0);
    }
}

int radio_render(void)
{
    if (!strip) return 0;
    int value = atomic_load(&flags);
    bool adapter = radio_usb_ble();
    if (value == displayed && adapter == displayed_usb_ble) return strip_width;
    displayed = value;
    displayed_usb_ble = adapter;
    char icons[10] = "";
    const char *suffix = "";
    if (adapter) {
        // 蓝牙由电脑接管时，常规蓝牙及擦身图标不再代表本机服务。
        strcpy(icons, UI_ICON_BLUETOOTH_B);
        suffix = "USB";
    } else if (value > 0 && (value & EPNETWORK_FLIGHT)) {
        strcpy(icons, UI_ICON_PLANE);
    } else if (value > 0) {
        if (value & EPNETWORK_BLE) strcat(icons, UI_ICON_BLUETOOTH_B);
        if (value & EPNETWORK_PASS) strcat(icons, UI_ICON_PEOPLE_ARROWS);
    }
    if (value > 0 && !(value & EPNETWORK_FLIGHT)) {
        if (value & EPNETWORK_HOTSPOT) {
            strcat(icons, UI_ICON_TOWER_BROADCAST);
            suffix = adapter ? "USB AP" : "AP";
        } else if (value & EPNETWORK_STATION) {
            strcat(icons, UI_ICON_WIFI);
            suffix = adapter ? "USB STA" : "STA";
        }
    }
    lv_label_set_text(strip, icons);
    lv_label_set_text_static(mode, suffix);
    strip_width = 0;
    if (!*icons) return 0;
    int center = UI_BATTERY_PADDING + UI_BATTERY_SIZE / 2;
    hf_center_label(strip, UI_BATTERY_PADDING, center);
    strip_width = lv_obj_get_width(strip);
    if (*suffix) {
        hf_center_label(mode, UI_BATTERY_PADDING + 3, center);
        lv_obj_set_x(mode, S(UI_BATTERY_PADDING + 3) + strip_width);
        strip_width += S(3) + lv_obj_get_width(mode);
    }
    return strip_width;
}

static lv_obj_t *indicator(lv_obj_t *layer, const lv_font_t *font)
{
    lv_obj_t *label = lv_label_create(layer);
    lv_label_set_text_static(label, "");
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, lv_color_white(), 0);
    hf_label_outline(label);
    return label;
}

void radio_init(lv_obj_t *layer)
{
    displayed = -1;
    displayed_usb_ble = false;
    strip_width = 0;
    strip = indicator(layer, font_get(FONT_ICON, 27));
    lv_obj_set_style_text_letter_space(strip, S(5), 0);
    mode = indicator(layer, font_get(FONT_BODY, UI_FONT_UI));
}

void radio_destroy(void)
{
    if (strip) lv_obj_delete(strip);
    if (mode) lv_obj_delete(mode);
    strip = mode = NULL;
}
