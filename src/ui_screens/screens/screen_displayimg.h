#pragma once
#include <lvgl/lvgl.h>

lv_obj_t *screen_displayimg_create(void);
void screen_displayimg_tick(void);
bool screen_displayimg_key(uint32_t key);
