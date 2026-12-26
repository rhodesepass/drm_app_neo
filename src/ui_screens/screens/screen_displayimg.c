#include "screen_displayimg.h"
#include "screen_common.h"
#include "screen_manager.h"
#include "ui_screens/handoff.h"
#include "ui_screens/ui_backend.h"
#include "ui_metrics.h"
#include <limits.h>
#include <string.h>

static struct {
    lv_obj_t *root, *image, *empty, *message, *counter, *path;
    char shown[PATH_MAX + 3];
    unsigned revision;
} view;

static void update_image(void)
{
    const char *src = ui_backend_dispimg_path();
    if (view.image) {
        lv_obj_delete(view.image);
        view.image = NULL;
    }
    lv_strlcpy(view.shown, src, sizeof(view.shown));
    const char *path = src[0] && src[1] == ':' ? src + 2 : src;
    lv_label_set_text(view.path, path);
    bool loaded = false;
    if (*src) {
        if (ui_backend_dispimg_is_gif()) {
            view.image = lv_gif_create(view.root);
            lv_gif_set_color_format(view.image, LV_COLOR_FORMAT_ARGB8888);
            lv_gif_set_src(view.image, view.shown);
            loaded = lv_gif_is_loaded(view.image);
        } else {
            lv_image_header_t info;
            loaded = lv_image_decoder_get_info(src, &info) == LV_RESULT_OK;
            if (loaded) {
                view.image = lv_image_create(view.root);
                lv_image_set_src(view.image, src);
            }
        }
        if (loaded) {
            lv_obj_set_size(view.image, S(360), S(640));
            lv_image_set_inner_align(view.image, LV_IMAGE_ALIGN_CONTAIN);
            lv_obj_move_background(view.image);
        }
    }
    if (loaded) lv_obj_add_flag(view.empty, LV_OBJ_FLAG_HIDDEN);
    else {
        lv_label_set_text(view.message, *src ? "图片无法读取" : "设备内没有扩列信息图\n请将图片复制到 /dispimg/");
        lv_obj_remove_flag(view.empty, LV_OBJ_FLAG_HIDDEN);
    }
}

static void screen_event(lv_event_t *event)
{
    if (lv_event_get_target(event) != view.root) return;
    if (lv_event_get_code(event) == LV_EVENT_SCREEN_LOAD_START) {
        lv_group_remove_all_objs(screens_group());
        update_image();
        view.revision = ui_backend_dispimg_revision();
        screen_displayimg_tick();
    } else if (lv_event_get_code(event) == LV_EVENT_SCREEN_UNLOADED && view.image) {
        lv_obj_delete(view.image);
        view.image = NULL;
    }
}

lv_obj_t *screen_displayimg_create(void)
{
    memset(&view, 0, sizeof(view));
    view.root = ui_screen_root_bare();
    view.empty = hf_panel(view.root, 24, 160, 312, 92, ui_theme_is_dark() ? 230 : 245);
    view.message = hf_label(view.empty, 15, 18, 280, UI_FONT_BODY, "");
    lv_obj_t *footer = hf_panel(view.root, 12, 556, 336, 72, ui_theme_is_dark() ? 225 : 245);
    hf_label(footer, 12, 9, 196, UI_FONT_BODY, "扩列信息");
    view.counter = hf_label(footer, 222, 10, 98, UI_FONT_META, "");
    lv_obj_set_style_text_align(view.counter, LV_TEXT_ALIGN_RIGHT, 0);
    view.path = hf_label(footer, 12, 38, 310, UI_FONT_META, "");
    lv_obj_set_height(view.path, S(23));
    lv_label_set_long_mode(view.path, LV_LABEL_LONG_DOT);
    lv_obj_add_event_cb(view.root, screen_event, LV_EVENT_SCREEN_LOAD_START, NULL);
    lv_obj_add_event_cb(view.root, screen_event, LV_EVENT_SCREEN_UNLOADED, NULL);
    return view.root;
}

void screen_displayimg_tick(void)
{
    const char *count = ui_backend_dispimg_size();
    if (strcmp(count, lv_label_get_text(view.counter))) lv_label_set_text(view.counter, count);
    unsigned revision = ui_backend_dispimg_revision();
    if (revision != view.revision || strcmp(view.shown, ui_backend_dispimg_path())) {
        update_image();
        view.revision = revision;
    }
}

bool screen_displayimg_key(uint32_t key)
{
    if (key == LV_KEY_ESC || key == LV_KEY_ENTER) screen_show(SCREEN_SPINNER);
    else if (key == LV_KEY_LEFT || key == LV_KEY_RIGHT) {
        ui_backend_displayimg_key(key);
        screen_displayimg_tick();
    } else return false;
    return true;
}
