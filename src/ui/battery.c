// UI 电池电量指示。数据来自 power_supply class 的 capacity/status，
// 两个板型底下路线不同但接口一致，见 buildroot/board/rhodesisland/epass/BATTERY.md。
#include "ui/battery.h"
#include "ui/battery_level.h"
#include "ui_screens/handoff.h"
#include "ui_screens/screens/screen_clock.h"
#include "ui_screens/ui_services.h"
#include "app_leave.h"
#include "ui/font_registry.h"
#include "utils/log.h"
#include "utils/compat.h"
#include "utils/bmc.h"
#include "config.h"
#include "icons.h"
#ifdef EPASS_RADIO
#include "ui/radio.h"
#endif
#include "ui_metrics.h"
#include "lvgl.h"
#include <dirent.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <utils/settings.h>


static lv_timer_t * g_battery_timer = NULL;
static lv_obj_t * g_battery_obj = NULL;
static lv_timer_t *g_clock_timer;
static lv_obj_t *g_clock_obj;
static int g_low_bat_count = 0;
static int g_bars;

// 读 capacity/status 会触发一次 ADC 转换，阻塞 0.13~0.26s，不能放 LVGL 线程里同步读：
// 独立线程采样，LVGL timer 只消费缓存值。
static pthread_t g_sample_thread;
static atomic_int g_sample_run = 0;
static atomic_int g_sample = -1;
static atomic_uint alerts;

unsigned ui_battery_alerts(void)
{
    return atomic_load(&alerts);
}

extern settings_t g_settings;


static int sysfs_read_str(const char * path, char * buf, size_t size){
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    ssize_t n = read(fd, buf, size - 1);
    close(fd);
    if (n <= 0) return -1;
    buf[n] = '\0';
    return 0;
}

// 两个板型的 psy 名字不同(axp20x-battery / adc-battery)，不能写死名字，
// 只认 type == Battery 的那个目录。
static int battery_find_psy(char * dir_out, size_t size){
    char bmc_type[32];
    if (sysfs_read_str(EPASS_BMC_SYSFS "/type", bmc_type, sizeof(bmc_type)) == 0 &&
        strncmp(bmc_type, "Battery", 7) == 0) {
        snprintf(dir_out, size, "%s", EPASS_BMC_SYSFS);
        return 0;
    }
    DIR * d = opendir(UI_BATTERY_PSY_ROOT);
    if (d == NULL) return -1;
    struct dirent * ent;
    int found = -1;
    while (found < 0 && (ent = readdir(d)) != NULL) {
        if (ent->d_name[0] == '.') continue;
        char path[128], type[32];
        snprintf(path, sizeof(path), UI_BATTERY_PSY_ROOT "/%s/type", ent->d_name);
        if (sysfs_read_str(path, type, sizeof(type)) < 0) continue;
        if (strncmp(type, "Battery", 7) != 0) continue;
        // scope==Device 是外设电池(sim 机器上的无线触摸板之类)，系统电池
        // 是 System 或根本没有 scope 文件
        snprintf(path, sizeof(path), UI_BATTERY_PSY_ROOT "/%s/scope", ent->d_name);
        if (sysfs_read_str(path, type, sizeof(type)) == 0 && strncmp(type, "Device", 6) == 0) continue;
        snprintf(dir_out, size, UI_BATTERY_PSY_ROOT "/%s", ent->d_name);
        found = 0;
    }
    closedir(d);
    return found;
}

static void * battery_sample_thread(void * arg){
    char psy_dir[128] = "";
    char path[160], buf[32];
    int logged_missing = 0;

    while (atomic_load(&g_sample_run)) {
        int sample = -1;
        if (strcmp(psy_dir, EPASS_BMC_SYSFS) != 0 &&
            access(EPASS_BMC_SYSFS "/type", R_OK) == 0)
            psy_dir[0] = '\0';
        if (psy_dir[0] == '\0') {
            // 驱动可能比 app 起得晚，找不到就下个周期再试
            if (battery_find_psy(psy_dir, sizeof(psy_dir)) == 0) {
                log_info("battery power_supply: %s", psy_dir);
            } else if (!logged_missing) {
                log_warn("no Battery power_supply found, keep retrying");
                logged_missing = 1;
            }
        }
        if (psy_dir[0] != '\0') {
            int capacity = -1;
            snprintf(path, sizeof(path), "%s/capacity", psy_dir);
            if (sysfs_read_str(path, buf, sizeof(buf)) == 0) {
                char *end;
                long value = strtol(buf, &end, 10);
                if (end != buf && (*end == '\n' || *end == '\0') && value >= 0 && value <= 100)
                    capacity = (int)value;
            }
            snprintf(path, sizeof(path), "%s/status", psy_dir);
            if (capacity >= 0 && sysfs_read_str(path, buf, sizeof(buf)) == 0) {
                buf[strcspn(buf, "\r\n")] = '\0';
                if (strcmp(buf, "Charging") == 0 || strcmp(buf, "Full") == 0)
                    sample = capacity | 0x100;
                else if (strcmp(buf, "Discharging") == 0 || strcmp(buf, "Not charging") == 0)
                    sample = capacity;
            }
            if (sample < 0) psy_dir[0] = '\0';
        }
        atomic_store(&g_sample, sample);
        // 化整为零地睡，destroy 时 join 不用等满一个周期
        for (int i = 0; i < UI_BATTERY_TIMER_TICK_PERIOD / 100000; i++) {
            if (!atomic_load(&g_sample_run)) break;
#ifdef EPASS_RADIO
            if (i % 10 == 0 || radio_flight() == -2) radio_sample();
#endif
            usleep(100000);
        }
    }
    return NULL;
}

static void position_status_bar(void)
{
    int x = S(UI_BATTERY_PADDING);
#ifdef EPASS_RADIO
    int width = radio_render();
    if (width) x += width + S(6);
#endif
    lv_obj_set_x(g_battery_obj, x);
    if (*lv_label_get_text(g_battery_obj)) {
        lv_obj_update_layout(g_battery_obj);
        x += lv_obj_get_width(g_battery_obj) + S(6);
    }
    lv_obj_set_x(g_clock_obj, x);
}

static void ui_clock_timer_cb(lv_timer_t *timer)
{
    char text[6];
    screen_clock_text(text);
    if (!strcmp(lv_label_get_text(g_clock_obj), text)) {
        position_status_bar();
        return;
    }

    lv_label_set_text(g_clock_obj, text);
    hf_center_label(g_clock_obj, UI_BATTERY_PADDING, UI_BATTERY_PADDING + UI_BATTERY_SIZE / 2);
    position_status_bar();
}

// 由LVGL timer回调触发。
// 别忘记：LVGL不是线程安全的。UI的读写只能由LVGL线程完成。
static void ui_battery_timer_cb(lv_timer_t * timer){
    int sample = atomic_load(&g_sample);
    if (sample < 0) {
        atomic_store(&alerts, 0);
        g_low_bat_count = 0;
        g_bars = 0;
        lv_label_set_text(g_battery_obj, "");
        position_status_bar();
        return;
    }
    int capacity = sample & 0xff;
    int charging = sample & 0x100;
    log_debug("battery: %d%% %s", capacity, charging ? "charging" : "discharging");

    static const char *const icons[] = {
        UI_BATTERY_EMPTY_CHAR, UI_BATTERY_1_4_CHAR, UI_BATTERY_1_2_CHAR,
        UI_BATTERY_3_4_CHAR, UI_BATTERY_FULL_CHAR,
    };
    g_bars = battery_bars(capacity, g_bars);
    const char *bat_char = icons[g_bars];
    if (charging)
        lv_label_set_text_fmt(g_battery_obj, "%s%s", UI_BATTERY_CHARGING_CHAR, bat_char);
    else
        lv_label_set_text(g_battery_obj, bat_char);
    position_status_bar();

    if (!charging && capacity <= UI_BATTERY_EMPTY_PERCENT) {
        g_low_bat_count++;
        atomic_store(&alerts, 4u | (g_low_bat_count >= UI_BATTERY_LOW_BAT_WARNING_THRESHOLD ? 1u : 0u) |
            (g_low_bat_count >= UI_BATTERY_LOW_BAT_TRIP_THRESHOLD && g_settings.ctrl_word.lowbat_trip ? 2u : 0u));
        if (g_low_bat_count == UI_BATTERY_LOW_BAT_WARNING_THRESHOLD) {
            log_warn("low battery warning");
            ui_warning(UI_WARNING_LOW_BATTERY);
        }
        if (g_low_bat_count >= UI_BATTERY_LOW_BAT_TRIP_THRESHOLD) {
            if (g_settings.ctrl_word.lowbat_trip) {
                log_error("low battery trip!");
                app_leave(0, EXITCODE_SHUTDOWN);
            }
        }
    }
    else {
        g_low_bat_count = 0;
        atomic_store(&alerts, 4u);
    }
}

int ui_battery_init(void){
    atomic_store(&g_sample, -1);
    g_bars = 0;
    g_low_bat_count = 0;
    atomic_store(&g_sample_run, 1);
    if (pthread_create(&g_sample_thread, NULL, battery_sample_thread, NULL) != 0) {
        log_error("failed to create battery sample thread");
        atomic_store(&g_sample_run, 0);
        return -1;
    }

    lv_obj_t *layer = lv_layer_top();
    g_battery_obj = lv_label_create(layer);
    if (!g_battery_obj) goto fail;
    lv_obj_align(g_battery_obj, LV_ALIGN_TOP_LEFT,
                 S(UI_BATTERY_PADDING), S(UI_BATTERY_PADDING));
    lv_obj_set_style_text_letter_space(g_battery_obj, S(3), 0);
    lv_obj_set_style_text_font(g_battery_obj, font_get(FONT_ICON, UI_BATTERY_SIZE), LV_PART_MAIN);
    lv_obj_set_style_text_color(g_battery_obj, lv_color_hex(0xffffffff), LV_PART_MAIN);
    lv_label_set_text(g_battery_obj, "");
    lv_obj_set_style_text_align(g_battery_obj, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
#if !EPASS_PLATFORM_F1C
    hf_label_outline(g_battery_obj);
#endif

    g_clock_obj = hf_label_unclipped(layer, UI_BATTERY_PADDING, UI_BATTERY_PADDING, 72, UI_FONT_TITLE, "");
    lv_obj_set_style_text_color(g_clock_obj, lv_color_white(), 0);
    hf_label_outline(g_clock_obj);
#ifdef EPASS_RADIO
    radio_init(layer);
#endif
    ui_clock_timer_cb(NULL);

    g_battery_timer = lv_timer_create(ui_battery_timer_cb, UI_BATTERY_TIMER_TICK_PERIOD / 1000, NULL);
    g_clock_timer = lv_timer_create(ui_clock_timer_cb, 500, NULL);
    if (!g_battery_timer || !g_clock_timer) goto fail;
    log_info("==> UI Battery Initialized!");
    return 0;

fail:
    ui_battery_destroy();
    return -1;
}

void ui_battery_destroy(void){
#ifdef EPASS_RADIO
    radio_destroy();
#endif
    if (g_clock_timer) lv_timer_delete(g_clock_timer);
    if (g_battery_timer) lv_timer_delete(g_battery_timer);
    if (g_clock_obj) lv_obj_delete(g_clock_obj);
    if (g_battery_obj) lv_obj_delete(g_battery_obj);
    g_clock_timer = NULL;
    g_battery_timer = NULL;
    g_clock_obj = NULL;
    g_battery_obj = NULL;
    if (atomic_load(&g_sample_run)) {
        atomic_store(&g_sample_run, 0);
        pthread_join(g_sample_thread, NULL);
    }
}
