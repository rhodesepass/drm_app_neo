#include "screen_filemanager.h"
#include "screen_common.h"
#include "screen_manager.h"
#include "ui_screens/handoff.h"
#include "ui/filemanager.h"
#include "ui/font_registry.h"
#include "ui_metrics.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>

enum { FILE_ROWS = 9 };
static struct {
    lv_obj_t *root, *row[FILE_ROWS], *icon[FILE_ROWS], *name[FILE_ROWS], *path, *count;
} view;

static const char *type_icon(const char *name, bool directory)
{
    if (directory) return "\uf07b";
    const char *ext = strrchr(name, '.');
    if (ext) {
        static const struct { const char *exts, *icon; } kinds[] = {
            {".c.cpp.cc.py.js.sh.rs.lua.", "\ue13c"}, {".h.hpp.hh.", "\uf11c"},
            {".txt.log.md.rst.", "\uf00b"}, {".json.yml.yaml.ini.conf.toml.cfg.", "\uf013"},
            {".jpg.jpeg.png.gif.bmp.webp.", "\uf03e"}, {".mp4.mkv.mov.avi.webm.", "\uf008"},
            {".mp3.wav.ogg.flac.aac.", "\uf001"}, {".zip.tar.gz.xz.7z.bz2.", "\uf187"}
        };
        for (size_t i = 0; i < sizeof(kinds)/sizeof(kinds[0]); i++) {
            const char *p = kinds[i].exts;
            size_t n = strlen(ext);
            while (*p) {
                const char *next = strchr(p + 1, '.');
                if (!next) break;
                if ((size_t)(next - p) == n && !strncasecmp(p, ext, n)) return kinds[i].icon;
                p = next;
            }
        }
    }
    return "\uf15b";
}

static void refresh(void)
{
    int count = filemanager_count(), selected = filemanager_index();
    int first = selected - FILE_ROWS / 2;
    if (first > count - FILE_ROWS) first = count - FILE_ROWS;
    if (first < 0) first = 0;
    for (int i = 0; i < FILE_ROWS; i++) {
        int idx = first + i;
        if (idx >= count) { lv_obj_add_flag(view.row[i], LV_OBJ_FLAG_HIDDEN); continue; }
        bool directory;
        const char *name = filemanager_name(idx, &directory);
        lv_obj_remove_flag(view.row[i], LV_OBJ_FLAG_HIDDEN);
        hf_row_selected(view.row[i], idx == selected);
        const char *icon = idx ? type_icon(name, directory) : "\uf053";
        if (strcmp(lv_label_get_text(view.icon[i]), icon)) {
            lv_label_set_text(view.icon[i], icon);
            hf_center_label(view.icon[i], 9, 22);
        }
        if (strcmp(lv_label_get_text(view.name[i]), name)) {
            lv_label_set_text(view.name[i], name);
            hf_center_label(view.name[i], 35, 22);
        }
    }
    lv_label_set_text_fmt(view.count, "%d / %d", selected + 1, count);
    lv_obj_set_width(view.path, S(326 - 12 - 13 - 8) - lv_obj_get_self_width(view.count));
    const char *status = filemanager_status();
    lv_label_set_text(view.path, *status ? status : filemanager_path());
}

static void screen_event(lv_event_t *event)
{
    if (lv_event_get_target(event) != view.root) return;
    if (lv_event_get_code(event) == LV_EVENT_SCREEN_LOAD_START) {
        lv_group_remove_all_objs(screens_group());
        filemanager_enter();
        refresh();
    } else if (lv_event_get_code(event) == LV_EVENT_SCREEN_UNLOADED) filemanager_leave();
}

lv_obj_t *screen_filemanager_create(void)
{
    view.root = ui_screen_root_bare();
    lv_obj_t *panel = hf_panel(view.root, 16, 90, 328, 460, ui_theme_is_dark() ? 235 : 245);
    for (int i = 0; i < FILE_ROWS; i++) {
        view.row[i] = hf_row(panel, 8, 8 + i * 44, 310, 44);
        view.icon[i] = hf_label(view.row[i], 9, 0, 22, UI_FONT_BODY, "");
        lv_obj_set_style_text_font(view.icon[i], font_get(FONT_ICON, UI_FONT_BODY), 0);
        view.name[i] = hf_label(view.row[i], 35, 0, 261, UI_FONT_BODY, "");
        lv_obj_set_height(view.name[i], S(24));
        lv_label_set_long_mode(view.name[i], LV_LABEL_LONG_DOT);
    }
    view.path = hf_label(panel, 12, 422, 0, UI_FONT_META, "");
    lv_obj_set_height(view.path, S(25));
    lv_label_set_long_mode(view.path, LV_LABEL_LONG_DOT);
    view.count = hf_label(panel, 0, 0, 0, UI_FONT_META, "");
    lv_obj_set_width(view.count, LV_SIZE_CONTENT);
    lv_obj_align(view.count, LV_ALIGN_TOP_RIGHT, -S(13), S(423));
    lv_obj_add_event_cb(view.root, screen_event, LV_EVENT_SCREEN_LOAD_START, NULL);
    lv_obj_add_event_cb(view.root, screen_event, LV_EVENT_SCREEN_UNLOADED, NULL);
    return view.root;
}

bool screen_filemanager_key(uint32_t key)
{
    if (key == LV_KEY_LEFT || key == LV_KEY_RIGHT) filemanager_move(key == LV_KEY_RIGHT ? 1 : -1);
    else if (key == LV_KEY_ESC) {
        screen_show(SCREEN_MAINMENU);
        return true;
    } else if (key == LV_KEY_ENTER) {
        if (!filemanager_open()) {
            screen_show(SCREEN_MAINMENU);
            return true;
        }
    } else return false;
    refresh();
    return true;
}

void screen_filemanager_tick(void)
{
    if (filemanager_poll()) refresh();
}
