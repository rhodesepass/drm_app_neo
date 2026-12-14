#pragma once
#include <lvgl.h>

void radio_init(lv_obj_t *layer);
void radio_destroy(void);
void radio_sample(void);
int radio_render(void);
int radio_flight(void);
void radio_toggle(void);
