#pragma once
//
// 主菜单屏。
//
#include <lvgl/lvgl.h>

#ifdef __cplusplus
extern "C" {
#endif

lv_obj_t *screen_mainmenu_create(void);
void screen_mainmenu_set_unread(uint32_t count);
bool screen_mainmenu_key(uint32_t key);
lv_obj_t *screen_about_create(void);
bool screen_about_key(uint32_t key);

#ifdef __cplusplus
}
#endif
