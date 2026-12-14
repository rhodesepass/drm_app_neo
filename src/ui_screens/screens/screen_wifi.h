#pragma once
#include <lvgl.h>
lv_obj_t *screen_wifi_create(void);
void screen_wifi_tick(void);
bool screen_wifi_key(uint32_t key);
