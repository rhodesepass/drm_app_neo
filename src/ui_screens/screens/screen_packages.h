#pragma once
#include <lvgl/lvgl.h>

lv_obj_t *screen_packages_create(void);
void screen_packages_tick(void);
bool screen_packages_key(uint32_t key);
