#pragma once
#include <lvgl/lvgl.h>
lv_obj_t *screen_sysinfo_create(void);
void      screen_sysinfo_tick(void);
bool      screen_sysinfo_key(uint32_t key);
