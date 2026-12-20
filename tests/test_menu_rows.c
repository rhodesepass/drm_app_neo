#include "render/ui_palette.h"
#include "screen_manager.h"
#include "screens/screen_mainmenu.h"
#include "ui/font_registry.h"
#include "ui/ui_theme.h"
#include "ui_metrics.h"
#include "ui_screens/row_cache.h"
#include "utils/respath.h"
#include <lvgl/src/draw/sw/lv_draw_sw.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

static uint8_t image[UI_HEIGHT][UI_WIDTH];
static uint32_t ticks;
static bool in_cache_flush;
static int fail_page, allocated;
static screen_id_t destination;

void *__real_malloc(size_t bytes);
void *__wrap_malloc(size_t bytes)
{
    if (in_cache_flush && bytes == 32 * S(UI_MENU_WIDTH) && fail_page && ++allocated == fail_page)
        return NULL;
    return __real_malloc(bytes);
}

lv_group_t *screens_group(void) { return NULL; }
void screen_show(screen_id_t id) { destination = id; }
static uint32_t tick(void) { return ticks; }

static void flush(lv_display_t *d, const lv_area_t *a, uint8_t *src)
{
    unsigned stride = lv_display_get_buf_active(d)->header.stride;
    in_cache_flush = true;
    bool cached = menu_row_cache_flush(d, a, src, stride, &image[a->y1][a->x1], UI_WIDTH);
    in_cache_flush = false;
    if (!cached) for (int y = a->y1; y <= a->y2; ++y, src += stride)
        ui_palette_row(&image[y][a->x1], (const uint32_t *)src, lv_area_get_width(a));
    lv_display_flush_ready(d);
}

static void render(const char *name, uint32_t advance)
{
    ticks += advance;
    lv_refr_now(NULL);
    printf("frame %s %u %08lx\n", name, ticks,
           (unsigned long)crc32(0, (const Bytef *)image, sizeof(image)));
}

static void swipe(void)
{
    const uint32_t deltas[] = {9, 18, 55, 120, 200};
    for (int i = 0; i < 20; ++i) {
        screen_mainmenu_key(i < 10 ? LV_KEY_RIGHT : LV_KEY_LEFT);
        render("swipe", deltas[i % 5]);
    }
}

static lv_obj_t *panel(lv_obj_t *parent, int x)
{
    lv_obj_t *p = lv_obj_create(parent);
    lv_obj_set_pos(p, S(x), S(UI_TOUCH_TOP + 4));
    lv_obj_set_size(p, S(70), S(80));
    lv_obj_set_style_bg_color(p, lv_color_hex(0xadf42b), 0);
    lv_obj_set_style_bg_opa(p, 160, 0);
    return p;
}

int main(int argc, char **argv)
{
    int theme = argc > 1 ? atoi(argv[1]) : 0;
    int lines = argc > 2 ? atoi(argv[2]) : 16;
    fail_page = argc > 3 ? atoi(argv[3]) : 0;
    respath_init();
#ifdef LV_DRAW_SW_HAS_SET_THREADED
    lv_draw_sw_set_threaded(false);
#endif
    lv_init();
    lv_tick_set_cb(tick);
    lv_display_t *d = lv_display_create(UI_WIDTH, UI_HEIGHT);
    size_t size = (size_t)UI_WIDTH * lines * sizeof(uint32_t);
    void *buf = malloc(size);
    if (!buf || !d) return 1;
    lv_display_set_color_format(d, LV_COLOR_FORMAT_ARGB8888);
    lv_display_set_buffers(d, buf, NULL, size, LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(d, flush);
    menu_row_cache_use_display(d);
    font_registry_init();
    ui_theme_apply(theme);
    ui_palette_prepare();
    lv_obj_t *menu = screen_mainmenu_create();
    lv_screen_load(menu);
    render("open", 1);
#if !EPASS_PLATFORM_F1C
    screen_mainmenu_set_unread(1);
    render("unread", 20);
    screen_mainmenu_set_unread(12);
    render("unread-changed", 20);
    screen_mainmenu_key(LV_KEY_RIGHT);
    screen_mainmenu_key(LV_KEY_RIGHT);
    render("unread-selected", 200);
    screen_mainmenu_set_unread(100);
    render("unread-overflow", 30);
    screen_mainmenu_set_unread(0);
    render("unread-cleared", 30);
    screen_mainmenu_key(LV_KEY_LEFT);
    screen_mainmenu_key(LV_KEY_LEFT);
    render("unread-back", 200);
#endif
    swipe();
    if (menu_row_cache_bytes() && !fail_page && menu_row_cache_bytes() < 32 * 1024) abort();
    lv_obj_t *touch = panel(lv_layer_top(), 350);
    render("touch-strip", 35);
    lv_obj_set_x(touch, S(UI_MENU_X + 10));
    render("top-cover", 35);
    swipe();
    lv_obj_add_flag(touch, LV_OBJ_FLAG_HIDDEN);
    render("top-hidden", 35);
    lv_obj_remove_flag(touch, LV_OBJ_FLAG_HIDDEN);
    render("top-back", 35);
    lv_obj_delete(touch);
    lv_obj_t *sibling = panel(menu, UI_MENU_X + 8);
    render("sibling-cover", 35);
    lv_obj_move_to_index(sibling, 0);
    render("behind-rows", 35);
    lv_obj_delete(sibling);
    lv_obj_t *sys = panel(lv_layer_sys(), UI_MENU_X);
    render("system-cover", 35);
    lv_obj_delete(sys);
    render("uncovered", 35);
    lv_obj_t *other = screen_about_create();
    lv_screen_load(other);
    render("about", 35);
    unsigned long original = crc32(0, (const Bytef *)image, sizeof(image));
    if (!getenv("EPASS_CREDITS_FILE")) setenv("EPASS_CREDITS_FILE", __FILE__, 1);
    screen_about_key(LV_KEY_ENTER);
    render("credits", 35);
    unsigned long first = crc32(0, (const Bytef *)image, sizeof(image));
    screen_about_key(LV_KEY_RIGHT);
    render("credits-scroll", 35);
    if (first == original || first == crc32(0, (const Bytef *)image, sizeof(image))) abort();
    screen_about_key(LV_KEY_ESC);
    render("credits-back", 35);
    lv_obj_t *credits = lv_obj_get_child(other, -1);
    if (!lv_obj_has_flag(credits, LV_OBJ_FLAG_HIDDEN) ||
        lv_obj_has_flag(lv_obj_get_child(other, 0), LV_OBJ_FLAG_HIDDEN)) abort();
    setenv("EPASS_CREDITS_FILE", "/dev/null/missing", 1);
    screen_about_key(LV_KEY_ENTER);
    render("credits-missing", 35);
    lv_obj_t *body = lv_obj_get_child(lv_obj_get_child(credits, -2), 0);
    if (strcmp(lv_label_get_text(body), "暂时无法读取致谢内容")) abort();
    screen_about_key(LV_KEY_ENTER);
    screen_about_key(LV_KEY_ESC);
    if (destination != SCREEN_MAINMENU) abort();
    lv_screen_load(menu);
    for (int i = 0; i < 3; ++i) {
        lv_screen_load(other);
        render("away", 35);
        lv_screen_load(menu);
        render("return", 35);
        screen_mainmenu_key(LV_KEY_RIGHT);
        render("moving", 25);
    }
    lv_screen_load_anim(other, LV_SCREEN_LOAD_ANIM_OVER_LEFT, 90, 0, false);
    render("transition", 35);
    render("transition-done", 120);
    lv_screen_load(menu);
    render("transition-return", 35);
    for (int i = 0; i < 4; ++i) {
        ui_theme_apply(i % 2 ? theme : 1 - theme);
        ui_palette_prepare();
        lv_obj_t *old = menu;
        menu = screen_mainmenu_create();
        lv_screen_load(menu);
        lv_obj_delete(old);
        render("new-theme", 35);
        swipe();
    }
    screen_mainmenu_key(LV_KEY_RIGHT);
    screen_mainmenu_key(LV_KEY_RIGHT);
#if !EPASS_PLATFORM_F1C
    screen_mainmenu_key(LV_KEY_ENTER);
    if (destination != SCREEN_STREETPASS) abort();
    screen_mainmenu_key(LV_KEY_RIGHT);
#endif
    screen_mainmenu_key(LV_KEY_ENTER);
    if (destination != SCREEN_APPLIST) abort();
    if (menu_row_cache_bytes() > 256 * 1024) abort();
    lv_display_delete(d);
    if (menu_row_cache_bytes()) abort();
    free(buf);
    return 0;
}
