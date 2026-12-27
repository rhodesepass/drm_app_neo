#pragma once
#include "utils/uuid.h"
#include "apps/usb_plugin.h"
#include "utils/timer.h"
#include "config.h"
#include <prts/prts.h>
#include <stdatomic.h>
#include <stdio.h>
#include <pthread.h>

typedef enum {
    APP_SOURCE_NAND = 0,
    APP_SOURCE_SD = 1,
} app_source_t;

typedef enum {
    APP_TYPE_FOREGROUND = 0,
    // 只可以根据拓展名从文件模块中启动。
    APP_TYPE_FOREGROUND_EXTENSION_ONLY = 1,
    APP_TYPE_BACKGROUND = 2,
} app_type_t;

typedef struct {
    int index;
    char app_name[40];
    char app_version[32];
    uuid_t uuid;
    char description[256];
    char icon_path[128];
    app_source_t source;
    // executable path
    char executable_path[128];
    // also workdirectory
    char app_dir[128];
#if !EPASS_PLATFORM_F1C && !defined(EPASS_PC_TARGET)
    char package_id[128];
    bool manual_install, keep_running;
#endif
    app_type_t type;
    usb_plugin_t usb_mode;

    // background app 专属参数
    atomic_int pid;
} app_entry_t;

typedef struct {
    char ext[10];
    app_entry_t *app;
} apps_extmap_entry_t;

typedef struct {
    apps_extmap_entry_t extmap[APPS_EXTMAP_MAX];
    int extmap_count;
} apps_extmap_t;



typedef struct {
    app_entry_t apps[APPS_MAX];
    int app_count;
    bool order_changed;
    bool catalog_available;
    struct {
        uuid_t uuids[APPS_MAX];
        size_t count;
        bool loaded;
    } autostart;
    pthread_mutex_t scan_lock;

    apps_extmap_t extmap;

    // 维护后台应用的timer
    prts_timer_handle_t bg_app_check_timer;

    FILE* parse_log_f;

    pthread_t ipc_thread;
    atomic_int ipc_running;
#if !EPASS_PLATFORM_F1C && !defined(EPASS_PC_TARGET) && !defined(_WIN32)
    atomic_bool catalog_requested;
#endif
    atomic_bool reload_pending;
    prts_t* prts;
} apps_t;
