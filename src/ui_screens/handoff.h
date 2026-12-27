#pragma once
#include "ui/ui_theme.h"

lv_obj_t *hf_panel(lv_obj_t *parent, int x, int y, int w, int h, lv_opa_t opacity);
lv_obj_t *hf_label(lv_obj_t *parent, int x, int y, int w, int px, const char *text);
lv_obj_t *hf_label_unclipped(lv_obj_t *parent, int x, int y, int w, int px, const char *text);
void hf_label_outline(lv_obj_t *label);
void hf_center_label(lv_obj_t *label, int x, int center_y);
lv_obj_t *hf_row(lv_obj_t *parent, int x, int y, int w, int h);
void hf_row_selected(lv_obj_t *row, bool selected);
lv_obj_t *hf_corner_icon(lv_obj_t *row, const char *glyph);
typedef struct {
    lv_obj_t *row, *number, *arrow, *name;
} hf_menu_item_t;

void hf_menu_item_create(hf_menu_item_t *item, lv_obj_t *parent, int x, const char *text);
void hf_menu_item_place(hf_menu_item_t *item, int y, int number);
void hf_menu_item_select(hf_menu_item_t *item, bool selected);
lv_obj_t *hf_logo(lv_obj_t *parent, int x, int y, int width);
static inline lv_color_t hf_color(ui_color_role_t role) { return ui_color(role); }
