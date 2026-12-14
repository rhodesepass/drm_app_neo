#pragma once

#include <lvgl/lvgl.h>

lv_obj_t *screen_clock_create(void);
void screen_clock_tick(void);
bool screen_clock_key(uint32_t key);
void screen_clock_text(char text[6]);
void screen_clock_timestamp(uint32_t ts, char text[16]);
