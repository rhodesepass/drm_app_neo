#include "screen_manager.h"
#include "ui_plane.h"
#include "ui_backend.h"
#include "config.h"
#include "ui_metrics.h"
#include "styles.h"
#include "utils/log.h"

#include <stdint.h>
#include <stdatomic.h>

#include "screens/screen_mainmenu.h"
#include "screens/screen_oplist.h"
#include "screens/screen_sysinfo.h"
#include "screens/screen_spinner.h"
#include "screens/screen_displayimg.h"
#include "screens/screen_filemanager.h"
#include "screens/screen_settings.h"
#ifdef EPASS_RADIO
#include <epass_ime.h>
#include "screens/screen_wifi.h"
#endif
#include "screens/screen_clock.h"
#include "screens/screen_bluetooth.h"
#include "screens/screen_streetpass.h"
#include "screens/screen_packages.h"
#include "system/streetpass.h"
#include "screens/screen_applist.h"
#include "screens/screen_catalog.h"
#include "screens/screen_warning.h"
#include "screens/screen_confirm.h"
#include "screens/screen_usbselect.h"
#include "screens/screen_fido.h"
#include "screens/screen_maintain.h"

#include "ui/ui_theme.h"

typedef struct {
    lv_obj_t *(*create)(void);
    void (*tick)(void);
    bool (*key)(uint32_t);
    lv_obj_t *obj;
    bool rebuild;
    bool (*supports_extra_hold)(void);
    void (*extra_hold)(void);
} screen_entry_t;

static screen_entry_t pages[SCREEN_COUNT] = {
    [SCREEN_MAINMENU] = {screen_mainmenu_create, NULL, screen_mainmenu_key},
    [SCREEN_OPLIST] = {screen_oplist_create, screen_oplist_tick, screen_oplist_key,
                       .supports_extra_hold = screen_oplist_supports_extra_hold,
                       .extra_hold = screen_oplist_extra_hold},
    [SCREEN_APPLIST] = {screen_applist_create, screen_applist_tick, screen_applist_key,
                        .supports_extra_hold = screen_applist_supports_extra_hold,
                        .extra_hold = screen_applist_extra_hold},
    [SCREEN_FILEMANAGER] = {screen_filemanager_create, screen_filemanager_tick, screen_filemanager_key},
#ifdef EPASS_RADIO
    [SCREEN_WIFI] = {screen_wifi_create, screen_wifi_tick, screen_wifi_key},
#endif
    [SCREEN_SETTINGS] = {screen_settings_create, screen_settings_tick, screen_settings_key},
    [SCREEN_SYSINFO] = {screen_sysinfo_create, screen_sysinfo_tick, screen_sysinfo_key},
    [SCREEN_DISPLAYIMG] = {screen_displayimg_create, screen_displayimg_tick, screen_displayimg_key},
    [SCREEN_ABOUT] = {screen_about_create, NULL, screen_about_key},
    [SCREEN_SPINNER] = {screen_spinner_create},
    [SCREEN_WARNING] = {screen_warning_create},
    [SCREEN_CONFIRM] = {screen_confirm_create},
    [SCREEN_USBSELECT] = {screen_usbselect_create},
    [SCREEN_FIDO] = {screen_fido_create, NULL, screen_fido_key},
    [SCREEN_MAINTAIN] = {screen_maintain_create, screen_maintain_tick, screen_maintain_key},
    [SCREEN_CLOCK] = {screen_clock_create, screen_clock_tick, screen_clock_key},
    [SCREEN_BLUETOOTH] = {screen_bluetooth_create, screen_bluetooth_tick, screen_bluetooth_key},
    [SCREEN_PACKAGES] = {screen_packages_create, screen_packages_tick, screen_packages_key},
    [SCREEN_STREETPASS] = {screen_streetpass_create, screen_streetpass_tick, screen_streetpass_key,
                         .supports_extra_hold = screen_streetpass_supports_extra_hold,
                         .extra_hold = screen_streetpass_extra_hold},
};
static _Atomic(screen_id_t) current = SCREEN_SPINNER;
static lv_group_t *group;
static bool owned, touch_down, palette_pending;
static int active_theme;
static lv_obj_t *touch_layer, *rail, *fill, *extra_fill, *point;
static int touch_opacity;
static lv_timer_t *motion;
static int opacity, plane_x, from_alpha, from_x;
static uint32_t motion_start;
enum { REVEAL_MS = 136 };

// ---- 平台服务钩子：弱符号默认空实现，设备侧覆盖 ----
__attribute__((weak)) void ui_hook_shutdown_request(void)
{
    log_debug("[nav] shutdown request (no platform handler)");
    screen_confirm_show_shutdown(NULL, NULL);
}
__attribute__((weak)) void ui_hook_format_sd(void)
{
    log_debug("[nav] format SD request (no platform handler)");
}
lv_group_t *screens_group(void) { return group; }
screen_id_t screens_current(void) { return current; }
bool screens_palette_ready(void) { return !palette_pending; }

static void load(screen_id_t id)
{
    screen_entry_t *page = &pages[id];
    lv_obj_t *old = NULL;
    if (!page->obj || page->rebuild) {
        old = page->obj;
        page->obj = page->create();
        page->rebuild = false;
    }
    lv_screen_load(page->obj);
    if (old) lv_obj_delete(old);
}

static void position(int x, int alpha)
{
    opacity = alpha;
    plane_x = x;
    ui_plane_position(x, 0, alpha);
}

static void animate_step(lv_timer_t *timer)
{
    uint32_t elapsed = lv_tick_elaps(motion_start);
    int left = elapsed < REVEAL_MS ? REVEAL_MS - (int)elapsed : 0;
    int weight = left * left;
    position(from_x * weight / (REVEAL_MS * REVEAL_MS),
             255 - (255 - from_alpha) * weight / (REVEAL_MS * REVEAL_MS));
    if (!left) lv_timer_pause(timer);
}

static void reveal(int x)
{
    from_x = x;
    from_alpha = opacity;
    motion_start = lv_tick_get();
    lv_timer_reset(motion);
    lv_timer_resume(motion);
}

static bool hide_page(int edge)
{
    static const int remaining[] = {192, 80, 0};
    int start_x = plane_x, start_alpha = opacity;
    lv_timer_pause(motion);
    /* 每步由显示提交驱动；最后一笔确认后才允许改写共用扫描缓冲。 */
    for (unsigned i = 0; i < sizeof(remaining) / sizeof(remaining[0]); ++i) {
        int weight = remaining[i];
        int x = edge + (start_x - edge) * weight / 256;
        int alpha = start_alpha * weight / 256;
        if (weight && !alpha) continue;
        if (!ui_plane_hide_step(x, alpha)) {
            log_warn("UI plane hide failed; keeping the current page");
            if (!palette_pending) reveal(plane_x);
            return false;
        }
        plane_x = x;
        opacity = alpha;
    }
    return true;
}

static void draw_page(screen_id_t id, int entrance)
{
    load(id);
#if !EPASS_PLATFORM_F1C
    if (id == SCREEN_MAINMENU) screen_mainmenu_set_unread(streetpass_unread_count());
#endif
    if (pages[id].tick) pages[id].tick();
    lv_obj_t *root = lv_screen_active();
    lv_obj_invalidate(root);
    lv_display_t *display = lv_obj_get_display(root);
    lv_refr_now(display);
    /* 首帧绘制期间可能已有异步数据到达，仍在隐藏状态下补齐它产生的脏区。 */
    if (pages[id].tick) {
        pages[id].tick();
        lv_refr_now(display);
    }
    reveal(entrance);
}

static void touch_colors(void)
{
    lv_color_t ink = ui_color(ui_theme_is_dark() ? UI_C_INFO : UI_C_SURFACE);
    lv_obj_set_style_bg_color(rail, ink, 0);
    lv_obj_set_style_bg_color(point, ink, 0);
    lv_obj_set_style_bg_color(fill, ink, 0);
    lv_obj_set_style_bg_color(extra_fill, ui_color(UI_C_ACCENT), 0);
}

static bool apply_theme(int requested)
{
    if (requested != active_theme) {
        ui_theme_apply(requested);
        active_theme = requested;
        for (int i = 0; i < SCREEN_COUNT; ++i)
            pages[i].rebuild = pages[i].obj != NULL;
        if (touch_down) touch_colors();
        palette_pending = owned;
    }
    if (palette_pending && owned && !ui_plane_palette()) return false;
    palette_pending = false;
    return true;
}

static lv_obj_t *indicator(int w, lv_opa_t alpha)
{
    lv_obj_t *obj = lv_obj_create(touch_layer);
    lv_obj_remove_style_all(obj);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(obj, S(w), S(1));
    lv_obj_set_style_bg_opa(obj, alpha, 0);
    return obj;
}

void screens_init(void)
{
    group = lv_group_create();
    active_theme = ui_theme_current();
    motion = lv_timer_create(animate_step, UI_PLANE_MOTION_MS, NULL);
    lv_timer_pause(motion);
    load(SCREEN_SPINNER);
    touch_layer = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(touch_layer);
    lv_obj_remove_flag(touch_layer, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(touch_layer, S(350), S(UI_TOUCH_TOP));
    lv_obj_set_size(touch_layer, S(9), S(UI_TOUCH_HEIGHT));
    lv_obj_add_flag(touch_layer, LV_OBJ_FLAG_HIDDEN);
    rail = indicator(5, 64);
    lv_obj_set_pos(rail, S(2), 0);
    lv_obj_set_height(rail, S(UI_TOUCH_HEIGHT));
    fill = indicator(5, 235);
    lv_obj_set_align(fill, LV_ALIGN_BOTTOM_MID);
    extra_fill = indicator(5, LV_OPA_COVER);
    lv_obj_set_align(extra_fill, LV_ALIGN_BOTTOM_MID);
    point = indicator(9, 255);
    lv_obj_set_height(point, S(UI_TOUCH_POINT));
}

static void touch_fade_step(void *obj, int32_t opacity_value)
{
    touch_opacity = opacity_value;
    lv_obj_set_style_opa(obj, opacity_value, 0);
}

static void touch_fade_done(lv_anim_t *anim)
{
    (void)anim;
    if (touch_down) return;
    lv_obj_add_flag(touch_layer, LV_OBJ_FLAG_HIDDEN);
}

void screens_touch_feedback(bool down, int position_raw, unsigned progress)
{
    if (ui_plane_fade_active() || screen_confirm_is_shutdown()) {
        if (touch_down && touch_layer) {
            touch_down = false;
            lv_anim_delete(touch_layer, touch_fade_step);
            lv_obj_add_flag(touch_layer, LV_OBJ_FLAG_HIDDEN);
            touch_fade_step(touch_layer, 0);
        }
        return;
    }
    if (!rail || current == SCREEN_SPINNER || (!down && !touch_down)) return;
    bool changed = down != touch_down;
    touch_down = down;
    if (changed) {
        if (down) touch_colors();
        lv_obj_remove_flag(touch_layer, LV_OBJ_FLAG_HIDDEN);
        lv_anim_delete(touch_layer, touch_fade_step);
        lv_anim_t fade;
        lv_anim_init(&fade);
        lv_anim_set_var(&fade, touch_layer);
        lv_anim_set_exec_cb(&fade, touch_fade_step);
        lv_anim_set_values(&fade, touch_opacity, down ? 255 : 0);
        lv_anim_set_duration(&fade, 90);
        lv_anim_set_completed_cb(&fade, touch_fade_done);
        lv_anim_start(&fade);
    }
    if (down) {
        unsigned first = LV_MIN(progress, 100u);
        unsigned second = LV_MIN(progress - first, 100u);
        lv_obj_set_height(fill, first * S(UI_TOUCH_HEIGHT) / 100);
        lv_obj_set_height(extra_fill, second * S(UI_TOUCH_HEIGHT) / 100);
        lv_obj_set_y(point, position_raw * S(UI_TOUCH_HEIGHT - UI_TOUCH_POINT) / 1023);
    }
}

void screen_show(screen_id_t id)
{
    if (ui_plane_fade_active() || (unsigned)id >= SCREEN_COUNT || current == id) return;
#ifdef EPASS_RADIO
    if (epass_ime_active()) epass_ime_close();
#endif
    bool back = id == SCREEN_SPINNER || (id == SCREEN_MAINMENU && current != SCREEN_SPINNER);
    int direction = back ? -1 : 1;
    if (owned) {
        if (!hide_page(-direction * S(12))) return;
        if (id == SCREEN_SPINNER && !ui_plane_release()) {
            palette_pending = true;
            return;
        }
        if (id != SCREEN_SPINNER && !apply_theme(ui_backend_theme_get())) return;
    } else {
        apply_theme(ui_backend_theme_get());
        if (!ui_plane_acquire()) return;
        owned = true;
        opacity = 0;
    }
    lv_indev_t *input = lv_indev_active();
    if (input) lv_indev_reset(input, NULL);
    lv_group_remove_all_objs(group);
    lv_group_set_editing(group, false);
    lv_group_set_wrap(group, id != SCREEN_CONFIRM && id != SCREEN_USBSELECT);
    current = id;
    if (id == SCREEN_SPINNER) {
        touch_down = false;
        lv_anim_delete(touch_layer, touch_fade_step);
        lv_obj_add_flag(touch_layer, LV_OBJ_FLAG_HIDDEN);
        touch_fade_step(touch_layer, 0);
        owned = false;
        plane_x = 0;
        load(SCREEN_SPINNER);
        return;
    }
    draw_page(id, direction * S(16));
}

void screens_tick(void)
{
    if (ui_plane_fade_active()) return;
    int theme = ui_backend_theme_get();
    if (theme != active_theme || palette_pending) {
        if (owned && !hide_page(-S(12))) return;
        if (!apply_theme(theme)) return;
        if (owned) draw_page(current, S(16));
        else load(current);
        return;
    }
    if (pages[current].tick) pages[current].tick();
#if !EPASS_PLATFORM_F1C
    if (current != SCREEN_STREETPASS) {
        static uint32_t last_sp_check;
        if (!last_sp_check || lv_tick_elaps(last_sp_check) >= 5000) {
            last_sp_check = lv_tick_get();
            if (streetpass_peek_bmc_unread() > 0)
                (void)streetpass_sync_inbox();
            if (current == SCREEN_MAINMENU) screen_mainmenu_set_unread(streetpass_unread_count());
        }
    }
#endif
}

void screens_rebuild(screen_id_t id)
{
    if (id == current && (id == SCREEN_OPLIST || id == SCREEN_APPLIST))
        catalog_invalidate(id == SCREEN_APPLIST);
    if ((unsigned)id < SCREEN_COUNT && pages[id].obj) pages[id].rebuild = true;
}

void screens_power_short(void)
{
    if (ui_plane_fade_active() || screen_confirm_is_shutdown() || screen_maintain_busy()) return;
    screen_show(current == SCREEN_SPINNER ? SCREEN_MAINMENU : SCREEN_SPINNER);
}

void screens_power_double(void)
{
    if (ui_plane_fade_active() || screen_confirm_is_shutdown() || screen_maintain_busy()) return;
    screen_show(SCREEN_DISPLAYIMG);
}

void screens_power_long(void)
{
    if (ui_plane_fade_active() || screen_confirm_is_shutdown() || screen_maintain_busy()) return;
    ui_hook_shutdown_request();
}

bool screens_supports_extra_hold(void)
{
#ifdef EPASS_RADIO
    if (epass_ime_active()) return false;
#endif
    const screen_entry_t *page = &pages[current];
    return page->extra_hold && !ui_plane_fade_active() && !screen_confirm_is_shutdown() &&
           (!page->supports_extra_hold || page->supports_extra_hold());
}

void screens_extra_hold(void)
{
    if (screens_supports_extra_hold()) pages[current].extra_hold();
}

bool screens_handle_key(uint32_t key)
{
#ifdef EPASS_RADIO
    if (epass_ime_active()) return true;
#endif
    if (ui_plane_fade_active() || screen_confirm_is_shutdown() || key == LV_KEY_END) return true;
    if (pages[current].key) return pages[current].key(key);
    if (current == SCREEN_SPINNER) {
        switch (key) {
        case LV_KEY_LEFT: case LV_KEY_RIGHT: screen_show(SCREEN_OPLIST); break;
        case LV_KEY_ENTER: screen_show(SCREEN_DISPLAYIMG); break;
        case LV_KEY_ESC: screen_show(SCREEN_MAINMENU); break;
        }
        return true;
    }
    if (key == LV_KEY_ESC) {
        if (current == SCREEN_CONFIRM) screen_confirm_escape();
        else if (current == SCREEN_USBSELECT) screen_usbselect_escape();
        else screen_show(SCREEN_MAINMENU);
        return true;
    }
    return false;
}
