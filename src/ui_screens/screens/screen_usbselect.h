#pragma once
#include <lvgl/lvgl.h>
#include <stdint.h>

lv_obj_t *screen_usbselect_create(void);
void screen_usbselect_show(uint32_t session_id, uint32_t func_mask);
void screen_usbselect_dismiss(void);
void screen_usbselect_escape(void);
