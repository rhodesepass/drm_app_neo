#pragma once

#include <lvgl/lvgl.h>
#include <stdbool.h>
#include <stdint.h>

lv_obj_t *screen_bluetooth_create(void);
void screen_bluetooth_tick(void);
bool screen_bluetooth_key(uint32_t key);
