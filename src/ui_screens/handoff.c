#include "handoff.h"
#include "ui/font_registry.h"
#include "ui_metrics.h"
#include "utils/respath.h"
#include <lvgl/src/misc/lv_text_private.h>

static lv_obj_t *box(lv_obj_t *parent, int x, int y, int w, int h)
{
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(obj, S(x), S(y));
    lv_obj_set_size(obj, S(w), S(h));
    return obj;
}

static lv_obj_t *pattern(lv_obj_t *parent, int w, int h)
{
    int ph = h < 96 ? h : 96;
    lv_obj_t *img = lv_image_create(parent);
    lv_obj_remove_flag(img, LV_OBJ_FLAG_CLICKABLE);
    const char *file = ui_theme_is_dark()
        ? (UI_SCALE == 2 ? "sable-tile-2x.png" : "sable-tile-1x.png")
        : (UI_SCALE == 2 ? "lone-tile-2x.png" : "lone-tile-1x.png");
    lv_image_set_src(img, respath_lvfs(file));
    lv_obj_set_size(img, S(w), S(ph));
    lv_obj_set_style_max_height(img, LV_PCT(100), 0);
    lv_obj_align(img, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    lv_image_set_inner_align(img, LV_IMAGE_ALIGN_TILE);
    return img;
}

lv_obj_t *hf_panel(lv_obj_t *parent, int x, int y, int w, int h, lv_opa_t opacity)
{
    lv_obj_t *panel = box(parent, x, y, w, h);
    lv_obj_set_style_bg_color(panel, ui_color(UI_C_SURFACE), 0);
    lv_obj_set_style_bg_opa(panel, ui_theme_is_dark() ? opacity : 245, 0);
    lv_obj_set_style_border_width(panel, S(1), 0);
    lv_obj_set_style_border_color(panel, ui_color(UI_C_NEUTRAL), 0);
    pattern(panel, w - 2, h - 2);
    return panel;
}

lv_obj_t *hf_label(lv_obj_t *parent, int x, int y, int w, int px, const char *text)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_obj_set_pos(label, S(x), S(y));
    lv_obj_set_width(label, S(w));
    lv_obj_set_style_text_font(label, font_get(FONT_BODY, px), 0);
    lv_obj_set_style_text_color(label, ui_color(UI_C_TEXT), 0);
    lv_label_set_text(label, text);
    return label;
}

lv_obj_t *hf_label_unclipped(lv_obj_t *parent, int x, int y, int w, int px, const char *text)
{
    lv_obj_t *label = hf_label(parent, x, y, w, px, text);
    const lv_font_t *compact = lv_obj_get_style_text_font(label, 0);
    const lv_font_t *natural = font_natural_metrics(compact);
    int extra = natural->line_height - compact->line_height;
    if (extra > 0) {
        // LVGL 按行框跳过脏区以外的文字。保留完整行框，同时将基线和多行行距对回设计位置。
        int spacing = lv_obj_get_style_text_line_space(label, 0);
        lv_obj_set_style_text_font(label, natural, 0);
        lv_obj_set_style_text_line_space(label, spacing - extra, 0);
        lv_obj_set_y(label, S(y) - extra);
    }
    return label;
}

static void draw_label_outline(lv_event_t *event)
{
    lv_obj_t *label = lv_event_get_target_obj(event);
    const char *text = lv_label_get_text(label);
    if (!*text) return;

    lv_layer_t *layer = lv_event_get_layer(event);
    lv_draw_label_dsc_t stroke;
    lv_draw_label_dsc_init(&stroke);
    stroke.base.layer = layer;
    lv_obj_init_draw_label_dsc(label, LV_PART_MAIN, &stroke);
    stroke.color = lv_color_black();
    stroke.text = text;

    lv_area_t content;
    lv_obj_get_content_coords(label, &content);
    static const int offsets[][2] = {
        {-1, -1}, {0, -1}, {1, -1}, {-1, 0}, {1, 0}, {-1, 1}, {0, 1}, {1, 1},
    };
    for (size_t i = 0; i < sizeof(offsets) / sizeof(offsets[0]); ++i) {
        lv_area_t area = content;
        lv_area_move(&area, S(offsets[i][0]), S(offsets[i][1]));
        lv_draw_label(layer, &stroke, &area);
    }
}

void hf_label_outline(lv_obj_t *label)
{
    lv_obj_add_event_cb(label, draw_label_outline, LV_EVENT_DRAW_MAIN_BEGIN, NULL);
}

void hf_center_label(lv_obj_t *label, int x, int center_y)
{
    lv_obj_update_layout(label);
    const lv_font_t *font = lv_obj_get_style_text_font(label, 0);
    int line_step = font->line_height + lv_obj_get_style_text_line_space(label, 0);
    int height = lv_obj_get_content_height(label);
    lv_text_attributes_t attr = {
        .letter_space = lv_obj_get_style_text_letter_space(label, 0),
        .max_width = lv_obj_get_content_width(label)
    };
    int top = INT32_MAX, bottom = INT32_MIN;
    const char *text = lv_label_get_text(label);
    // LVGL 的基线相对行框底边；中英文、数字、图标在同样高的行框内有不同的墨迹中心。
    for (int y = 0; *text && y < height && attr.max_width > 0; y += line_step) {
        uint32_t bytes = lv_text_get_next_line(text, LV_TEXT_LEN_MAX, font, NULL, &attr);
        if (!bytes) break;
        for (uint32_t offset = 0; offset < bytes;) {
            uint32_t cp = lv_text_encoded_next(text, &offset);
            lv_font_glyph_dsc_t glyph;
            lv_font_get_glyph_dsc(font, &glyph, cp, 0);
            if (!glyph.box_h || !glyph.box_w || lv_text_is_marker(cp)) continue;
            int end = y + font->line_height - font->base_line - glyph.ofs_y;
            top = LV_MIN(top, end - glyph.box_h);
            bottom = LV_MAX(bottom, end);
        }
        text += bytes;
    }
    int middle = top < bottom ? (top + bottom) / 2 : font->line_height / 2;
    lv_obj_set_pos(label, S(x), S(center_y) - middle);
}

lv_obj_t *hf_row(lv_obj_t *parent, int x, int y, int w, int h)
{
    lv_obj_t *row = hf_panel(parent, x, y, w, h, 209);
    lv_obj_set_style_border_width(row, 0, 0);
    lv_obj_set_style_bg_color(row, ui_color(ui_theme_is_dark() ? UI_C_BG : UI_C_SURFACE), 0);
    lv_obj_set_style_bg_opa(row, ui_theme_is_dark() ? 209 : 245, 0);
    lv_obj_set_style_outline_color(row, ui_color(ui_theme_is_dark() ? UI_C_ACCENT : UI_C_TEXT), LV_STATE_CHECKED);
    lv_obj_set_style_outline_width(row, S(2), LV_STATE_CHECKED);
    lv_obj_set_style_outline_pad(row, -S(2), LV_STATE_CHECKED);
    lv_obj_set_style_bg_color(row, ui_color(ui_theme_is_dark() ? UI_C_SURFACE : UI_C_ACCENT), LV_STATE_CHECKED);
    lv_obj_set_style_bg_opa(row, ui_theme_is_dark() ? 225 : 255, LV_STATE_CHECKED);
    return row;
}

void hf_row_selected(lv_obj_t *row, bool selected)
{
    if (lv_obj_has_state(row, LV_STATE_CHECKED) == selected) return;
    lv_obj_set_state(row, LV_STATE_CHECKED, selected);
    lv_obj_set_flag(lv_obj_get_child(row, 0), LV_OBJ_FLAG_HIDDEN, selected);
}

static void draw_corner(lv_event_t *event)
{
    lv_area_t area;
    lv_obj_get_coords(lv_event_get_target(event), &area);
    lv_draw_triangle_dsc_t triangle;
    lv_draw_triangle_dsc_init(&triangle);
    triangle.p[0] = (lv_point_precise_t){area.x1, area.y1};
    triangle.p[1] = (lv_point_precise_t){area.x2, area.y1};
    triangle.p[2] = (lv_point_precise_t){area.x2, area.y2};
    triangle.color = ui_color(UI_C_INFO);
    lv_draw_triangle(lv_event_get_layer(event), &triangle);
}

lv_obj_t *hf_corner_icon(lv_obj_t *row, const char *glyph)
{
    lv_obj_t *badge = box(row, 0, 0, 32, 32);
    lv_obj_align(badge, LV_ALIGN_TOP_RIGHT, -S(2), S(2));
    lv_obj_add_event_cb(badge, draw_corner, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_t *icon = hf_label(badge, 15, 0, 15, 11, glyph);
    lv_obj_set_style_text_font(icon, font_get(FONT_ICON, 11), 0);
    lv_obj_set_style_text_color(icon, ui_color(ui_theme_is_dark() ? UI_C_ON_ACCENT : UI_C_SURFACE), 0);
    lv_obj_set_style_text_align(icon, LV_TEXT_ALIGN_CENTER, 0);
    hf_center_label(icon, 15, 9);
    lv_obj_add_flag(badge, LV_OBJ_FLAG_HIDDEN);
    return badge;
}

void hf_menu_item_create(hf_menu_item_t *item, lv_obj_t *parent, int x, const char *text)
{
    item->row = hf_row(parent, x, 0, UI_MENU_WIDTH, UI_MENU_ROW_HEIGHT);
    item->number = hf_label_unclipped(item->row, 12, 0, 27, UI_FONT_META, "");
    lv_obj_set_style_text_color(item->number, ui_color(UI_C_MUTED), 0);
    item->name = hf_label_unclipped(item->row, 42, 0, 122, UI_FONT_HEAD, text);
    hf_center_label(item->name, 42, UI_MENU_ROW_HEIGHT / 2);
    item->arrow = hf_label_unclipped(item->row, 172, 0, 20, UI_FONT_HEAD, "›");
    hf_center_label(item->arrow, 172, UI_MENU_ROW_HEIGHT / 2);
    lv_obj_add_flag(item->arrow, LV_OBJ_FLAG_HIDDEN);
}

void hf_menu_item_place(hf_menu_item_t *item, int y, int number)
{
    lv_obj_set_y(item->row, S(y));
    lv_label_set_text_fmt(item->number, "%02d", number);
    hf_center_label(item->number, 12, UI_MENU_ROW_HEIGHT / 2);
}

void hf_menu_item_select(hf_menu_item_t *item, bool selected)
{
    hf_row_selected(item->row, selected);
    lv_obj_set_flag(item->arrow, LV_OBJ_FLAG_HIDDEN, !selected);
}

lv_obj_t *hf_logo(lv_obj_t *parent, int x, int y, int width)
{
    lv_obj_t *img = lv_image_create(parent);
    lv_image_set_src(img, respath_lvfs(UI_SCALE == 2 ? "epass-logo-2x.png" : "epass-logo-1x.png"));
    lv_image_set_pivot(img, 0, 0);
    lv_image_set_scale(img, width * LV_SCALE_NONE / 180);
    lv_obj_set_pos(img, S(x), S(y));
    return img;
}
