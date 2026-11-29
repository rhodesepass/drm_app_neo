#pragma once
#include <lvgl/lvgl.h>
#include <stdbool.h>

typedef enum {
    MAINTAIN_FORMAT = 0,
    MAINTAIN_FACTORY,
    MAINTAIN_REBOOT
} maintain_page_t;

void screen_maintain_open(maintain_page_t page);
lv_obj_t *screen_maintain_create(void);
void screen_maintain_tick(void);
bool screen_maintain_key(uint32_t key);
/* 格式化已经开始写盘时，电源键不能把这一页掀掉。 */
bool screen_maintain_busy(void);
