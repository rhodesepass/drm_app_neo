#pragma once
#include <lvgl/lvgl.h>

lv_obj_t *screen_oplist_create(void);
void screen_oplist_tick(void);
bool screen_oplist_key(uint32_t key);
bool screen_oplist_supports_extra_hold(void);
void screen_oplist_extra_hold(void);
