#pragma once
//
// screen_manager —— 极小的屏导航/调度器，取代 EEZ 的 objects 索引表 + loadScreen。
//
// 每个屏是一个自包含模块 (screens/screen_xxx.c)，对外只暴露 create()/tick()。
// 这里维护 {create, tick, 缓存 obj} 一张表，外加键盘导航 group。
// 导航就一行：screen_show(SCREEN_OPLIST)。
//
#include <lvgl/lvgl.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    SCREEN_MAINMENU = 0,
    SCREEN_OPLIST,
    SCREEN_SYSINFO,
    SCREEN_SPINNER,
    SCREEN_DISPLAYIMG,
    SCREEN_FILEMANAGER,
    SCREEN_SETTINGS,
    SCREEN_APPLIST,
    SCREEN_WARNING,
    SCREEN_CONFIRM,
    SCREEN_USBSELECT,
    SCREEN_ABOUT,
    SCREEN_FIDO,
    SCREEN_MAINTAIN,
    SCREEN_CLOCK,
    SCREEN_BLUETOOTH,
    SCREEN_STREETPASS,
    SCREEN_PACKAGES,
#ifdef EPASS_RADIO
    SCREEN_WIFI,
#endif
    SCREEN_COUNT
} screen_id_t;

// 建 group、注册各屏、显示首屏 (须在 font_registry_init 之后)。
void screens_init(void);

// 菜单可见期间独占 C8 前景。
void screen_show(screen_id_t id);

// 驱动当前屏的 tick (若该屏注册了 tick)。
void screens_tick(void);

// 当前屏。
screen_id_t screens_current(void);
bool screens_palette_ready(void);

// 键盘导航分组 (各屏在 SCREEN_LOAD_START 时把自己的可聚焦控件加进来)。
lv_group_t *screens_group(void);

// 标记某屏缓存过期；下次实际加载该屏时安全重建，读到最新后端数据。
void screens_rebuild(screen_id_t id);

// 返回 true 时，按键已经由页面消费。
bool screens_handle_key(uint32_t key);
bool screens_supports_extra_hold(void);
void screens_extra_hold(void);
// 0..100 为普通长按进度，100..200 为超长按的第二段进度。
void screens_touch_feedback(bool down, int position, unsigned progress);
void screens_power_short(void);
void screens_power_double(void);
void screens_power_long(void);

// ---- 平台服务钩子 (弱符号默认空实现，设备侧用强符号覆盖) ----
// 关机确认 (设备 -> ui_confirm(SHUTDOWN))
void ui_hook_shutdown_request(void);
// 格式化 SD 卡 (设备 -> EXITCODE_FORMAT_SD_CARD)，作为 confirm 的 proceed 回调
void ui_hook_format_sd(void);

#ifdef __cplusplus
}
#endif
