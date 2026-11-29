#pragma once
#include <lvgl/lvgl.h>

lv_obj_t *screen_filemanager_create(void);
void screen_filemanager_tick(void);
bool screen_filemanager_key(uint32_t key);
