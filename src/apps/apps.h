#pragma once
#include <prts/prts.h>
#include <utils/uuid.h>
#include "apps/apps_types.h"

int apps_init(apps_t *apps,prts_t *prts);
// UI 转发队列初始化成功后、启动后台应用前调用。
int apps_start_ipc(apps_t *apps);
void apps_stop_ipc(apps_t *apps);
int apps_destroy(apps_t *apps, bool handoff);

// 依次稳定排列普通应用、仅扩展名应用、隐藏的 USB 插件，
// 并同步更新各条目的 index 与 extmap 中的 app 指针。
void apps_sort_extension_only_last(apps_t *apps);
bool apps_move(apps_t *apps, int from, int to, const uuid_t *expected);
void apps_order_load(apps_t *apps);
bool apps_order_save(apps_t *apps);

// 从磁盘重新扫描并刷新应用列表(SD 热插拔,无条件 NAND+SD 两边都扫)。
// 运行中的后台应用 pid 按 uuid 保留。必须在读取该列表的 LVGL 线程内调用
// (见 ui_backend_reload_applist)。返回扫描错误数。
int apps_reload(apps_t *apps);

int apps_try_launch_by_file(apps_t *apps,const char* working_dir,const char *basename);
int apps_try_launch_by_index(apps_t *apps,int index);
int apps_toggle_bg_app_by_index(apps_t *apps,int index);
bool apps_start_background(app_entry_t *app);
void apps_autostart_boot(apps_t *apps, char *notice, size_t capacity);
bool apps_autostart_enabled(const apps_t *apps, const uuid_t *uuid);
bool apps_autostart_set(apps_t *apps, const uuid_t *uuid, bool enabled);
int apps_usb_plugins(apps_t *apps, usb_plugin_t *out, int capacity);
int apps_launch_usb_plugin(apps_t *apps, const usb_plugin_t *plugin);
