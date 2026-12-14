#include "row_cache.h"
#include "render/ui_palette.h"
#include "ui/ui_theme.h"
#include "ui_metrics.h"
#include <stdlib.h>
#include <string.h>

#ifndef EPASS_MENU_ROW_CACHE
#define EPASS_MENU_ROW_CACHE 0
#endif

enum {
    WIDTH = S(UI_MENU_WIDTH), HEIGHT = S(UI_MENU_ROW_HEIGHT), STEP = S(UI_MENU_ROW_STEP),
    LIMIT = 256 * 1024, PAGE_LINES = 32, PAGE_BYTES = PAGE_LINES * WIDTH,
    MAX_PAGES = LIMIT / PAGE_BYTES, HASH_SLOTS = 2048,
};

typedef struct {
    lv_obj_t *widget;
    uint16_t ids[2][HEIGHT], filled[2];
} row_t;

typedef struct {
    lv_obj_t *root, *window, *track;
    lv_display_t *display;
    lv_area_t bounds;
    const int *selected;
    const int32_t *focus_y;
    unsigned count, border, unique, pages;
    int theme;
    uint32_t ink;
    bool active, saturated;
    uint8_t *page[MAX_PAGES];
    uint16_t hash[HASH_SLOTS];
    row_t rows[];
} menu_cache_t;

static menu_cache_t *cache;
static lv_display_t *c8_display;

static void display_deleted(lv_event_t *e)
{
    if (lv_event_get_target(e) == c8_display) c8_display = NULL;
}

void menu_row_cache_use_display(lv_display_t *display)
{
    if (display == c8_display) return;
    c8_display = display;
    lv_display_add_event_cb(display, display_deleted, LV_EVENT_DELETE, NULL);
}

static size_t overhead(const menu_cache_t *c)
{
    return sizeof(*c) + c->count * sizeof(row_t);
}

static uint8_t *scanline(const menu_cache_t *c, unsigned id)
{
    return c->page[(id - 1) / PAGE_LINES] + ((id - 1) % PAGE_LINES) * WIDTH;
}

static unsigned intern(menu_cache_t *c, const uint8_t *line)
{
    /* 各行共享大片纯色和相同底纹，索引命中后仍逐字节确认。 */
    uint32_t hash = 2166136261u;
    for (size_t x = 0; x < WIDTH; ++x) hash = (hash ^ line[x]) * 16777619u;
    unsigned slot = (hash ^ (hash >> 16)) & (HASH_SLOTS - 1);
    while (c->hash[slot]) {
        if (!memcmp(scanline(c, c->hash[slot]), line, WIDTH)) return c->hash[slot];
        slot = (slot + 1) & (HASH_SLOTS - 1);
    }
    if (c->saturated) return 0;
    if (c->unique % PAGE_LINES == 0) {
        if (overhead(c) + (c->pages + 1) * PAGE_BYTES > LIMIT ||
            !(c->page[c->pages] = malloc(PAGE_BYTES))) {
            c->saturated = true;
            return 0;
        }
        ++c->pages;
    }
    unsigned id = ++c->unique;
    memcpy(scanline(c, id), line, WIDTH);
    c->hash[slot] = id;
    return id;
}

static void release_pages(menu_cache_t *c)
{
    for (unsigned i = 0; i < c->pages; ++i) free(c->page[i]);
    c->unique = c->pages = 0;
    c->active = c->saturated = false;
    memset(c->hash, 0, sizeof(c->hash));
    for (unsigned i = 0; i < c->count; ++i) {
        memset(c->rows[i].ids, 0, sizeof(c->rows[i].ids));
        memset(c->rows[i].filled, 0, sizeof(c->rows[i].filled));
        lv_obj_remove_flag(c->rows[i].widget, LV_OBJ_FLAG_HIDDEN);
    }
}

static bool covers(lv_obj_t *obj, const lv_area_t *window)
{
    if (lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN)) return false;
    lv_area_t area = *window;
    if (lv_obj_area_is_visible(obj, &area)) return true;
    if (lv_obj_has_flag(obj, LV_OBJ_FLAG_OVERFLOW_VISIBLE)) {
        for (uint32_t i = 0; i < lv_obj_get_child_count(obj); ++i)
            if (covers(lv_obj_get_child(obj, i), window)) return true;
    }
    return false;
}

static bool layer_covers(lv_obj_t *layer, const lv_area_t *window)
{
    /* 顶层自身的自绘回调可以越过子对象的包围盒。 */
    if (lv_obj_get_event_count(layer) || lv_obj_get_style_bg_opa(layer, 0) ||
        lv_obj_get_style_bg_image_src(layer, 0) || lv_obj_get_style_border_width(layer, 0))
        return true;
    if (!lv_obj_get_child_count(layer)) return false;
    lv_obj_update_layout(layer);
    for (uint32_t i = 0; i < lv_obj_get_child_count(layer); ++i)
        if (covers(lv_obj_get_child(layer, i), window)) return true;
    return false;
}

static bool can_draw(menu_cache_t *c)
{
    if (c != cache || (c->saturated && !c->pages) ||
        lv_display_get_screen_active(c->display) != c->root ||
        lv_display_get_screen_prev(c->display) || ui_theme_current() != c->theme) return false;
    lv_obj_update_layout(c->root);
    lv_obj_get_coords(c->window, &c->bounds);
    if (lv_area_get_width(&c->bounds) != WIDTH || lv_obj_get_style_bg_opa(c->root, 0) ||
        lv_obj_get_style_bg_image_src(c->root, 0)) return false;
    for (unsigned i = 0; i < lv_obj_get_child_count(c->root); ++i) {
        lv_obj_t *sibling = lv_obj_get_child(c->root, i);
        if (sibling != c->window && covers(sibling, &c->bounds)) return false;
    }
    return !layer_covers(lv_display_get_layer_bottom(c->display), &c->bounds) &&
           !layer_covers(lv_display_get_layer_top(c->display), &c->bounds) &&
           !layer_covers(lv_display_get_layer_sys(c->display), &c->bounds);
}

static void refresh_start(lv_event_t *e)
{
    menu_cache_t *c = lv_event_get_user_data(e);
    bool allowed = can_draw(c);
    if (!allowed && !c->active) return;
    if (allowed != c->active) lv_obj_invalidate(c->window);
    c->active = allowed;
    for (unsigned i = 0; i < c->count; ++i) {
        row_t *r = &c->rows[i];
        bool hide = allowed && r->filled[i == (unsigned)*c->selected] == HEIGHT;
        if (lv_obj_has_flag(r->widget, LV_OBJ_FLAG_HIDDEN) != hide)
            lv_obj_set_flag(r->widget, LV_OBJ_FLAG_HIDDEN, hide);
    }
}

static void screen_event(lv_event_t *e)
{
    menu_cache_t *c = lv_event_get_user_data(e);
    if (lv_event_get_target_obj(e) != c->root) return;
    if (lv_event_get_code(e) == LV_EVENT_SCREEN_UNLOAD_START) {
        release_pages(c);
    } else if (lv_event_get_code(e) == LV_EVENT_DELETE) {
        lv_display_remove_event_cb_with_user_data(c->display, refresh_start, c);
        if (cache == c) cache = NULL;
        for (unsigned i = 0; i < c->pages; ++i) free(c->page[i]);
        free(c);
    }
}

void menu_row_cache_bind(lv_obj_t *root, lv_obj_t *window, lv_obj_t *track,
                         lv_obj_t *const rows[], unsigned count, const int *selected,
                         const int32_t *focus_y, unsigned border, lv_color_t ink)
{
    const char *setting = getenv("EPASS_MENU_ROW_CACHE");
    if (!EPASS_MENU_ROW_CACHE || lv_obj_get_display(root) != c8_display ||
        (setting && !strcmp(setting, "0"))) return;
    menu_cache_t *c = calloc(1, sizeof(*c) + count * sizeof(row_t));
    if (!c) return;
    c->root = root;
    c->display = lv_obj_get_display(root);
    c->window = window;
    c->track = track;
    c->count = count;
    c->selected = selected;
    c->focus_y = focus_y;
    c->border = border;
    c->ink = lv_color_to_u32(ink);
    c->theme = ui_theme_current();
    for (unsigned i = 0; i < count; ++i) c->rows[i].widget = rows[i];
    lv_obj_add_event_cb(root, screen_event, LV_EVENT_SCREEN_UNLOAD_START, c);
    lv_obj_add_event_cb(root, screen_event, LV_EVENT_DELETE, c);
    lv_display_add_event_cb(c->display, refresh_start, LV_EVENT_REFR_START, c);
    cache = c;
}

void menu_row_cache_selection_changed(int old_index, int new_index)
{
    if (!cache || !cache->active || old_index == new_index) return;
    int indices[] = {old_index, new_index};
    for (unsigned i = 0; i < 2; ++i) {
        lv_area_t area = cache->bounds;
        area.y1 += lv_obj_get_y(cache->track) + indices[i] * STEP;
        area.y2 = area.y1 + HEIGHT - 1;
        lv_obj_invalidate_area(cache->window, &area);
    }
}

void menu_row_cache_content_changed(lv_obj_t *row)
{
    if (!cache) return;
    for (unsigned i = 0; i < cache->count; ++i) {
        row_t *r = &cache->rows[i];
        if (r->widget != row) continue;
        // 两种选中状态的扫描行都含旧角标。
        memset(r->ids, 0, sizeof(r->ids));
        memset(r->filled, 0, sizeof(r->filled));
        lv_obj_remove_flag(row, LV_OBJ_FLAG_HIDDEN);
        lv_obj_invalidate(row);
        break;
    }
}

bool menu_row_cache_draws_focus(const lv_obj_t *window)
{
    return cache && cache->active && cache->window == window;
}

size_t menu_row_cache_bytes(void)
{
    return cache ? overhead(cache) + cache->pages * PAGE_BYTES : 0;
}

static void copy_body(menu_cache_t *c, uint8_t *out, const uint32_t *src,
                      int local_x, int track_y, int count)
{
    int row = track_y / STEP, y = track_y % STEP;
    if (track_y < 0 || (unsigned)row >= c->count || y >= HEIGHT) {
        memset(out, 0, count);
        return;
    }
    row_t *r = &c->rows[row];
    unsigned state = row == *c->selected;
    unsigned id = r->ids[state][y];
    if (id) {
        memcpy(out, scanline(c, id) + local_x, count);
    } else if (count == WIDTH && !c->saturated) {
        uint8_t line[WIDTH];
        ui_palette_row(line, src, WIDTH);
        memcpy(out, line, WIDTH);
        if ((id = intern(c, line))) {
            r->ids[state][y] = id;
            ++r->filled[state];
        }
    } else ui_palette_row(out, src, count);
}

static void copy_focus(const menu_cache_t *c, uint8_t *out, int x, int y, int count)
{
    if (y < 0 || y >= HEIGHT) return;
    uint8_t ink;
    ui_palette_row(&ink, &c->ink, 1);
    int border = c->border;
    if (y < border || y >= HEIGHT - border) memset(out, ink, count);
    else {
        int left = LV_MIN(x + count, border) - x;
        int right = LV_MAX(x, WIDTH - border) - x;
        if (left > 0) memset(out, ink, left);
        if (right < count) memset(out + right, ink, count - right);
    }
}

bool menu_row_cache_flush(lv_display_t *display, const lv_area_t *area, const uint8_t *argb,
                          size_t stride, uint8_t *dst, size_t pitch)
{
    menu_cache_t *c = cache;
    if (!c || !c->active || c->display != display) return false;
    const lv_area_t *window = &c->bounds;
    int left = LV_MAX(area->x1, window->x1), right = LV_MIN(area->x2, window->x2) + 1;
    if (left >= right || area->y2 < window->y1 || area->y1 > window->y2) return false;
    int width = lv_area_get_width(area), prefix = left - area->x1, suffix = area->x2 + 1 - right;
    int track = lv_obj_get_y(c->track);
    for (int y = area->y1; y <= area->y2; ++y, argb += stride, dst += pitch) {
        const uint32_t *src = (const uint32_t *)argb;
        if (y < window->y1 || y > window->y2) {
            ui_palette_row(dst, src, width);
            continue;
        }
        if (prefix) ui_palette_row(dst, src, prefix);
        copy_body(c, dst + prefix, src + prefix, left - window->x1, y - window->y1 - track, right - left);
        copy_focus(c, dst + prefix, left - window->x1, y - window->y1 - *c->focus_y, right - left);
        if (suffix) ui_palette_row(dst + width - suffix, src + width - suffix, suffix);
    }
    return true;
}
