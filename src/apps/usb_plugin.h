#pragma once
#include "utils/uuid.h"
#include <stdbool.h>

// UI 持有配置快照。重扫、排序或移除应用都可能改写 apps[] 的原槽位。
typedef struct {
    uuid_t uuid;
    char id[32];
    char name[40];
    char description[384];
    bool hide_from_apps;
    bool requires_bmc_hci;
} usb_plugin_t;
