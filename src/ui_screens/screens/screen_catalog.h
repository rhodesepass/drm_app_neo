#pragma once
#include <lvgl/lvgl.h>

lv_obj_t *catalog_create(bool applications);
bool catalog_key(bool applications, uint32_t key);
void catalog_tick(bool applications);
