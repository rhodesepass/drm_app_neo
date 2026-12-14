#pragma once
#include <lvgl/lvgl.h>

lv_obj_t *screen_streetpass_create(void);
void screen_streetpass_tick(void);
bool screen_streetpass_key(uint32_t key);
bool screen_streetpass_supports_extra_hold(void);
void screen_streetpass_extra_hold(void);
