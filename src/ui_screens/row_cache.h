#pragma once
#include <lvgl/lvgl.h>

void menu_row_cache_use_display(lv_display_t *display);
void menu_row_cache_bind(lv_obj_t *root, lv_obj_t *window, lv_obj_t *track,
                         lv_obj_t *const rows[], unsigned count, const int *selected,
                         const int32_t *focus_y, unsigned border, lv_color_t ink);
void menu_row_cache_selection_changed(int old_index, int new_index);
void menu_row_cache_content_changed(lv_obj_t *row);
bool menu_row_cache_draws_focus(const lv_obj_t *window);
size_t menu_row_cache_bytes(void);
bool menu_row_cache_flush(lv_display_t *display, const lv_area_t *area, const uint8_t *argb,
                          size_t stride, uint8_t *dst, size_t pitch);
