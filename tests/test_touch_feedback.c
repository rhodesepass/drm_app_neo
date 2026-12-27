#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "ui/ui_theme.h"
#include "ui_metrics.h"
#include "ui_screens/screen_manager.h"
#include "ui_screens/ui_plane.h"

static unsigned acquisitions, releases, positions;
static bool owns_plane, hidden_latched, fail_hide_once, fail_acquire_once, fail_palette_once;
static bool fail_release_once;
static uint32_t now, rail_pixel, rail_bottom_pixel, beside_rail_pixel, loading_ink;
static unsigned extra_holds;
static int requested_theme, theme, plane_alpha, entrance_x;
static unsigned loaded_frames, hidden_chunks, hidden_steps, partial_steps, palettes;
static int rows_flushed;
static lv_obj_t *rendering;

bool ui_plane_acquire(void)
{
    assert(!owns_plane);
    if (fail_acquire_once) {
        fail_acquire_once = false;
        return false;
    }
    owns_plane = hidden_latched = true;
    plane_alpha = 0;
    ++acquisitions;
    return true;
}

bool ui_plane_release(void)
{
    assert(owns_plane && hidden_latched && !rendering);
    if (fail_release_once) {
        fail_release_once = false;
        rendering = lv_screen_active();
        rows_flushed = 0;
        return false;
    }
    owns_plane = false;
    ++releases;
    return true;
}

bool ui_plane_hide_step(int x, int alpha)
{
    assert(owns_plane);
    if (!alpha && fail_hide_once) {
        fail_hide_once = false;
        return false;
    }
    plane_alpha = alpha;
    hidden_latched = alpha == 0;
    if (!alpha) ++hidden_steps;
    else if (alpha < 255 && x) ++partial_steps;
    return true;
}

void ui_plane_position(int x, int y, int alpha)
{
    assert(owns_plane && !y);
    if (alpha) {
        assert(!rendering);
        hidden_latched = false;
    }
    if (!entrance_x && x && alpha && alpha < 255) entrance_x = x;
    plane_alpha = alpha;
    ++positions;
}

bool ui_plane_fade_active(void) { return false; }

bool ui_plane_palette(void)
{
    assert(owns_plane && hidden_latched);
    if (fail_palette_once) {
        fail_palette_once = false;
        return false;
    }
    ++palettes;
    return true;
}

static void page_loading(lv_event_t *event)
{
    if (!owns_plane) return;
    assert(hidden_latched && plane_alpha == 0 && !rendering);
    rendering = lv_event_get_target_obj(event);
    loading_ink = (uint32_t)(uintptr_t)lv_event_get_user_data(event);
    rows_flushed = 0;
    entrance_x = 0;
}

static lv_obj_t *test_screen(void)
{
    static uint32_t ink = 0xff123400;
    ++ink;
    lv_obj_t *screen = lv_obj_create(NULL);
    lv_obj_remove_style_all(screen);
    lv_obj_t *mark = lv_obj_create(screen);
    lv_obj_remove_style_all(mark);
    lv_obj_set_size(mark, 2, UI_BASE_HEIGHT);
    lv_obj_set_style_bg_color(mark, lv_color_hex(ink & 0xffffff), 0);
    lv_obj_set_style_bg_opa(mark, LV_OPA_COVER, 0);
    lv_obj_add_event_cb(screen, page_loading, LV_EVENT_SCREEN_LOAD_START, (void *)(uintptr_t)ink);
    return screen;
}

/* 左边色条识别每个页面实例，右侧测试像素仅由触摸反馈绘制。 */
#define SCREEN(name) lv_obj_t *screen_##name##_create(void) { return test_screen(); }
#define LIST(name) SCREEN(name) \
    bool screen_##name##_key(uint32_t key) { return false; } \
    void screen_##name##_tick(void) {}
LIST(oplist)
bool screen_oplist_supports_extra_hold(void) { return true; }
void screen_oplist_extra_hold(void) { ++extra_holds; }
LIST(applist)
bool screen_applist_supports_extra_hold(void) { return true; }
void screen_applist_extra_hold(void) { ++extra_holds; }
void catalog_invalidate(bool applications) { (void)applications; }
LIST(settings)
LIST(clock)
LIST(bluetooth)
LIST(streetpass)
static bool local_badge_selected;
bool screen_streetpass_supports_extra_hold(void) { return local_badge_selected; }
void screen_streetpass_extra_hold(void) { ++extra_holds; }
LIST(packages)
LIST(sysinfo)
LIST(displayimg)
LIST(filemanager)
LIST(fido)
LIST(maintain)
bool screen_maintain_busy(void) { return false; }
SCREEN(mainmenu)
SCREEN(about)
SCREEN(spinner)
SCREEN(warning)
SCREEN(confirm)
SCREEN(usbselect)
bool screen_mainmenu_key(uint32_t key) { return false; }
bool screen_about_key(uint32_t key) { return true; }
bool screen_confirm_is_shutdown(void) { return false; }
void screen_confirm_escape(void) {}
void screen_usbselect_tick(void) {}
bool screen_usbselect_key(uint32_t key) { (void)key; return false; }
void screen_confirm_show_shutdown(void (*yes)(void), void (*no)(void)) {}
int ui_theme_current(void) { return theme; }
int ui_backend_theme_get(void) { return requested_theme; }
void ui_theme_apply(int id)
{
    assert(!owns_plane || (hidden_latched && !plane_alpha));
    theme = id;
}
bool ui_theme_is_dark(void) { return !theme; }
lv_color_t ui_color(ui_color_role_t role)
{
    if (role == UI_C_ACCENT) return lv_color_hex(0xffa11f);
    return lv_color_hex(0x319bff);
}

static uint32_t ticks(void) { return now; }

static void sample_pixel(const lv_area_t *area, const uint8_t *pixels, unsigned stride,
                         int x, int y, uint32_t *sample)
{
    if (area->x1 <= x && x <= area->x2 && area->y1 <= y && y <= area->y2)
        *sample = ((const uint32_t *)(pixels + (y - area->y1) * stride))[x - area->x1];
}

static void flush(lv_display_t *display, const lv_area_t *area, uint8_t *pixels)
{
    if (rendering) {
        assert(owns_plane && hidden_latched && !plane_alpha);
        assert(rendering == lv_screen_active());
        assert(area->x1 == 0 && area->x2 == UI_BASE_WIDTH - 1);
        assert(area->y1 == rows_flushed);
        assert(((uint32_t *)pixels)[0] == loading_ink);
        ++hidden_chunks;
        rows_flushed = area->y2 + 1;
        if (lv_display_flush_is_last(display)) {
            assert(rows_flushed == UI_BASE_HEIGHT);
            rendering = NULL;
            ++loaded_frames;
        }
    }
    unsigned stride = lv_display_get_buf_active(display)->header.stride;
    sample_pixel(area, pixels, stride, 353, UI_TOUCH_TOP + 10, &rail_pixel);
    sample_pixel(area, pixels, stride, 353, UI_TOUCH_TOP + UI_TOUCH_HEIGHT - 11, &rail_bottom_pixel);
    sample_pixel(area, pixels, stride, 327, UI_TOUCH_TOP + 119, &beside_rail_pixel);
    lv_display_flush_ready(display);
}

static void advance(unsigned ms)
{
    for (unsigned i = 0; i < ms; ++i) {
        ++now;
        lv_timer_handler();
    }
    lv_refr_now(NULL);
}

static void page_transitions(void)
{
    unsigned frames = loaded_frames, hides = hidden_steps, partials = partial_steps;
    unsigned acquired = acquisitions, released = releases;
    screen_show(SCREEN_SETTINGS);
    assert(screens_current() == SCREEN_SETTINGS && loaded_frames == frames + 1);
    assert(hidden_steps > hides && partial_steps > partials);
    advance(220);
    assert(entrance_x > 0 && plane_alpha == 255);

    screen_show(SCREEN_MAINMENU);
    assert(loaded_frames == frames + 2);
    advance(40);
    assert(entrance_x < 0 && plane_alpha > 0 && plane_alpha < 255);
    screen_show(SCREEN_SETTINGS);
    assert(screens_current() == SCREEN_SETTINGS && loaded_frames == frames + 3);
    advance(220);
    assert(entrance_x > 0 && plane_alpha == 255);

    lv_obj_t *old = lv_screen_active();
    fail_hide_once = true;
    screen_show(SCREEN_MAINMENU);
    assert(!fail_hide_once && lv_screen_active() == old);
    assert(screens_current() == SCREEN_SETTINGS && loaded_frames == frames + 3);
    advance(220);
    screen_show(SCREEN_MAINMENU);
    assert(screens_current() == SCREEN_MAINMENU && loaded_frames == frames + 4);
    advance(220);
    assert(plane_alpha == 255);

    unsigned palette_updates = palettes;
    requested_theme = 1;
    fail_hide_once = true;
    screens_tick();
    assert(!fail_hide_once && theme == 0 && loaded_frames == frames + 4);
    screens_tick();
    assert(theme == requested_theme);
    assert(loaded_frames == frames + 5 && palettes == palette_updates + 1);
    advance(220);
    assert(plane_alpha == 255 && !rendering && !hidden_latched);
    requested_theme = 0;
    fail_palette_once = true;
    screens_tick();
    assert(!fail_palette_once && hidden_latched && plane_alpha == 0);
    requested_theme = 1;
    screens_tick();
    advance(220);
    assert(theme == requested_theme && plane_alpha == 255 && !rendering);
    assert(acquisitions == acquired && releases == released);

    const screen_id_t entries[] = {SCREEN_OPLIST, SCREEN_DISPLAYIMG, SCREEN_APPLIST,
        SCREEN_FILEMANAGER, SCREEN_SETTINGS, SCREEN_SYSINFO, SCREEN_ABOUT, SCREEN_FIDO,
        SCREEN_MAINTAIN};
    for (size_t i = 0; i < sizeof(entries) / sizeof(entries[0]); ++i) {
        frames = loaded_frames;
        screen_show(entries[i]);
        assert(screens_current() == entries[i] && loaded_frames == frames + 1);
        advance(220);
        assert(entrance_x > 0 && plane_alpha == 255);
        screen_show(SCREEN_MAINMENU);
        assert(screens_current() == SCREEN_MAINMENU && loaded_frames == frames + 2);
        advance(220);
        assert(entrance_x < 0 && plane_alpha == 255);
    }
    assert(acquisitions == acquired && releases == released);

    fail_release_once = true;
    screen_show(SCREEN_SPINNER);
    assert(!fail_release_once && owns_plane && screens_current() == SCREEN_MAINMENU);
    screens_tick();
    advance(220);
    assert(!rendering && plane_alpha == 255 && releases == released);
    screen_show(SCREEN_SPINNER);
    assert(!owns_plane && screens_current() == SCREEN_SPINNER && releases == released + 1);
}

static void hold_progress(unsigned progress)
{
    screens_touch_feedback(true, 511, progress);
    advance(120);
    assert(!beside_rail_pixel);
}

static void hold_laps(void)
{
    screens_extra_hold();
    assert(!extra_holds && !screens_supports_extra_hold());
    screen_show(SCREEN_OPLIST);
    advance(220);
    assert(screens_supports_extra_hold());
    hold_progress(0);
    uint32_t track = rail_pixel;
    assert((track >> 24) > 0 && (track >> 24) < 128 && rail_bottom_pixel == track);
    hold_progress(50);
    uint32_t first_fill = rail_bottom_pixel;
    assert(rail_pixel == track && (first_fill >> 24) > (track >> 24));
    assert((first_fill & 0xff) > 230 && ((first_fill >> 16) & 0xff) < 70);
    hold_progress(100);
    assert(rail_pixel == first_fill && rail_bottom_pixel == first_fill);
    hold_progress(150);
    uint32_t second_fill = rail_bottom_pixel;
    assert(rail_pixel == first_fill && (second_fill & 0xff) < 70 && ((second_fill >> 16) & 0xff) > 220);
    hold_progress(200);
    assert(rail_pixel == second_fill && rail_bottom_pixel == second_fill);
    screens_extra_hold();
    assert(extra_holds == 1);
    screens_touch_feedback(false, 511, 0);
    advance(120);
    assert(!rail_pixel && !rail_bottom_pixel && !beside_rail_pixel);
    screen_show(SCREEN_APPLIST);
    advance(220);
    assert(screens_supports_extra_hold());
    screens_extra_hold();
    assert(extra_holds == 2);
    screen_show(SCREEN_STREETPASS);
    advance(220);
    assert(!screens_supports_extra_hold());
    screens_extra_hold();
    assert(extra_holds == 2);
    local_badge_selected = true;
    assert(screens_supports_extra_hold());
    screens_extra_hold();
    assert(extra_holds == 3);
    local_badge_selected = false;
}

int main(void)
{
    static uint32_t stripe[UI_BASE_WIDTH * 16];
    lv_init();
    lv_tick_set_cb(ticks);
    lv_display_t *display = lv_display_create(UI_BASE_WIDTH, UI_BASE_HEIGHT);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_ARGB8888);
    lv_display_set_buffers(display, stripe, NULL, sizeof(stripe), LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(display, flush);
    lv_obj_remove_style_all(lv_layer_bottom());
    screens_init();
    assert(screens_current() == SCREEN_SPINNER);

    screens_touch_feedback(true, 511, 0);
    advance(120);
    screens_touch_feedback(true, 600, 100);
    advance(150);
    assert(!acquisitions && !positions && !rail_pixel);
    screens_touch_feedback(false, 600, 0);
    advance(150);
    assert(!releases && !rail_pixel);

    screens_power_short();
    advance(220);
    assert(owns_plane && acquisitions == 1 && !rail_pixel);
    screens_touch_feedback(true, 511, 0);
    advance(120);
    assert(rail_pixel >> 24);
    screens_touch_feedback(false, 511, 0);
    advance(120);
    assert(!rail_pixel && owns_plane);

    screens_touch_feedback(true, 511, 10);
    advance(120);
    assert(rail_pixel >> 24);
    screens_power_short();
    screens_touch_feedback(true, 511, 80);
    advance(220);
    assert(screens_current() == SCREEN_SPINNER);
    assert(!owns_plane && acquisitions == 1 && releases == 1 && !rail_pixel);
    screens_touch_feedback(false, 511, 0);
    advance(120);
    fail_acquire_once = true;
    screens_power_short();
    advance(220);
    assert(!fail_acquire_once && !owns_plane && screens_current() == SCREEN_SPINNER);
    screens_power_short();
    advance(220);
    assert(owns_plane && acquisitions == 2 && !rail_pixel);
    page_transitions();
    hold_laps();
    printf("PASS: %u 次切页首帧、%u 个分块全部在隐藏确认后写入，触摸纵条两段填充、快速反转和失败重试通过\n",
           loaded_frames, hidden_chunks);
    return 0;
}
