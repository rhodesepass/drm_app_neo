#pragma once
//
// ui_backend —— 手写 UI 的精简后端 seam (取代 EEZ 的 vars 那一坨)。
//
// UI 与"数据/业务"之间唯一的注入点：
//   - 设备侧实现接 settings / prts / apps / 电量 等真实子系统；
//   - PC 模拟器由 sim/mock_backend.c 提供桩 (占位数据)。
// 各屏按需 pull，不再走全局 setter + tick 轮询那套强制机制。
//
#include <stdint.h>
#include <stdbool.h>
#include "utils/uuid.h"
#include "apps/usb_plugin.h"

#ifdef __cplusplus
extern "C" {
#endif

// ---- 生命周期 ----
// 设备侧注入 prts/apps 句柄 (sim 忽略)。须在建屏前调。指针用 void* 以免本头依赖 prts/apps。
void ui_backend_init(void *prts, void *apps);

// ---- 通用 ----
const char *ui_backend_version(void);

// ---- 亮度 (1..9) ----
int32_t ui_backend_brightness_get(void);
void    ui_backend_brightness_set(int32_t value);
// 只改背光，不落盘。取消预览时再 apply 已保存的值。
void    ui_backend_brightness_apply(int32_t value);

typedef enum {
    UI_DEVICE_BMC, UI_DEVICE_POWER, UI_DEVICE_CHARGE, UI_DEVICE_VOLTAGE,
#if !EPASS_PLATFORM_F1C
    UI_DEVICE_RUNTIME,
#endif
    UI_DEVICE_VERSION, UI_DEVICE_CRC, UI_DEVICE_BUILD, UI_DEVICE_MEMORY,
    UI_DEVICE_OS, UI_DEVICE_KERNEL, UI_DEVICE_MODEL,
#if !EPASS_PLATFORM_F1C
    UI_DEVICE_CHIP, UI_DEVICE_TOUCH_CHIP, UI_DEVICE_TOUCH_UID,
#endif
    UI_DEVICE_BOOT, UI_DEVICE_FIELD_COUNT
} ui_device_field_t;
typedef struct {
    char storage[2][64];
    char value[UI_DEVICE_FIELD_COUNT][128];
} ui_device_info_t;
void ui_backend_device_read(ui_device_info_t *info);
bool ui_backend_has_data_card(void);

// ---- 扩列图 ----
const char *ui_backend_dispimg_size(void);
unsigned ui_backend_dispimg_revision(void);
bool        ui_backend_dispimg_has_warning(void); // true=无图，显示提示
const char *ui_backend_dispimg_path(void);        // 当前图 lv_fs 路径 (含 "A:" 盘符)
bool        ui_backend_dispimg_is_gif(void);       // 当前图是否 GIF

// ---- 设置 (下拉为选中索引) ----
int  ui_backend_sw_mode_get(void);      void ui_backend_sw_mode_set(int v);
int  ui_backend_sw_interval_get(void);  void ui_backend_sw_interval_set(int v);
#if !EPASS_PLATFORM_F1C
int  ui_backend_boot_mode_active(void);
int  ui_backend_boot_mode_last_saved(void);
bool ui_backend_boot_mode_save(int mode);
#endif
int  ui_backend_usb_mode_get(void);     void ui_backend_usb_mode_set(int v);
bool ui_backend_lowbat_trip_get(void);  void ui_backend_lowbat_trip_set(bool v);
bool ui_backend_no_intro_get(void);     void ui_backend_no_intro_set(bool v);
bool ui_backend_no_overlay_get(void);   void ui_backend_no_overlay_set(bool v);
// 配色方案索引 (见 ui_theme 预设)。set 会持久化并立即应用 (ui_theme_apply)。
int  ui_backend_theme_get(void);        void ui_backend_theme_set(int id);
typedef enum { UI_USB_MENU_IDLE, UI_USB_MENU_PENDING, UI_USB_MENU_OK,
               UI_USB_MENU_FAILED } ui_usb_menu_t;
ui_usb_menu_t ui_backend_usb_menu_open(void);
ui_usb_menu_t ui_backend_usb_menu_poll(void);
int ui_backend_usb_plugins(usb_plugin_t *out, int capacity);
int ui_backend_usb_launch(const usb_plugin_t *plugin);
bool ui_backend_usb_flight_mode(void);

// ---- 干员列表 ----
typedef struct {
    char name[40];
    char desc[256];
    char logo_path[128];
    bool        sd;        // 来自 SD 卡
    const char *res;       // 分辨率角标文字 "360"/"480"/"720"，NULL 不显示
    uuid_t uuid;
    bool deletable;
} ui_op_entry_t;
int  ui_backend_oplist_count(void);
bool ui_backend_oplist_get(int idx, ui_op_entry_t *out);
// 当前选中干员索引 (进屏时聚焦用)；无则 0。
int  ui_backend_oplist_current(void);
// 选中干员 (设备=prts_request_set_operator)。调用方随后切到 spinner。
void ui_backend_oplist_select(int idx);
// 重新加载干员素材 (设备=prts_request_reload_assets)。调用方随后切到 spinner。
void ui_backend_oplist_refresh(void);
// 停掉当前解码并挂起干员切换。格式化卸盘前调用。
void ui_backend_playback_hold(void);
// 允许下一次素材重载解开挂起。本身不开播。
void ui_backend_playback_resume(void);

// ---- 应用列表 ----
typedef enum { UI_APP_FG, UI_APP_BG, UI_APP_STOPPED } ui_app_state_t;
typedef enum {
    UI_APP_AUTOSTART_UNAVAILABLE, UI_APP_AUTOSTART_OFF, UI_APP_AUTOSTART_ON,
} ui_app_autostart_t;
typedef struct {
    const char    *name;
    const char    *desc;
    const char    *logo_path;
    const char    *version;
    const char    *kind;
    ui_app_state_t state;
    ui_app_autostart_t autostart;
    bool           sd;
    bool           extension_only;
    uuid_t         uuid;
    bool           deletable;
} ui_app_entry_t;
int  ui_backend_applist_count(void);
bool ui_backend_applist_get(int idx, ui_app_entry_t *out);
// 选中应用 (设备=按 type 启动/切后台/告警)。调用方随后切到 spinner。
bool ui_backend_applist_select(int idx);
bool ui_backend_applist_set_autostart(int idx, const uuid_t *uuid, bool enabled);
// 从磁盘重扫应用列表。必须在 LVGL 线程调用(列表由本线程读取)。
void ui_backend_reload_applist(void);

bool ui_backend_catalog_move(bool applications, int from, int to, const uuid_t *uuid, bool sd);
void ui_backend_catalog_save_order(bool applications);
bool ui_backend_catalog_delete(bool applications, int index, const uuid_t *uuid, bool sd);

// ---- 日志查看 ----
// 是否有 APP 关联了 ".log"，有才值得问用户"要不要看日志"。
bool ui_backend_log_viewer_available(void);
// 用关联 APP 打开日志文件 (绝对路径)。
void ui_backend_open_log(const char *abs_path);

// ---- 扩列图按键导航 (←/→ 翻页) ----
void ui_backend_displayimg_key(uint32_t key);

#ifdef __cplusplus
}
#endif
