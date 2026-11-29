#pragma once
#include <lvgl/lvgl.h>
lv_obj_t *screen_settings_create(void);
void      screen_settings_tick(void);
bool      screen_settings_key(uint32_t key);
