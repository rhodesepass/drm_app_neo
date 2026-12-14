#pragma once
#include <lvgl/lvgl.h>

lv_obj_t *screen_applist_create(void);
void screen_applist_tick(void);
bool screen_applist_key(uint32_t key);
bool screen_applist_supports_extra_hold(void);
void screen_applist_extra_hold(void);
