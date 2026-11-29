#include "ui_screens/ui_plane.h"
#include "render/lvgl_drm_warp.h"
#include "render/ui_palette.h"
#include "app_leave.h"
#include "config.h"
#include <string.h>

static lvgl_drm_warp_t *ctx;
static bool offscreen, confirm_on_retry;
static struct {
    int from;
    void (*done)(void);
    bool active;
} fade;

void ui_plane_device_bind(void *context) { ctx = context; }

static void ui_frame_timers(bool active)
{
#ifdef UI_ACTIVE_FRAME_MS
    uint32_t period = active ? UI_ACTIVE_FRAME_MS : LV_DEF_REFR_PERIOD;
    lv_timer_set_period(lv_display_get_refr_timer(ctx->disp), period);
    lv_timer_set_period(lv_anim_get_timer(), period);
    lv_timer_set_period(lv_indev_get_read_timer(ctx->keypad_indev), period);
#else
    (void)active;
#endif
}

void ui_plane_position(int x, int y, int alpha)
{
    if (fade.active || !ctx || !ctx->ui_owns_plane) return;
    offscreen = false;
    drm_warpper_set_layer_pose(ctx->drm_warpper, DRM_WARPPER_LAYER_OVERLAY, x, y, alpha, false);
}

bool ui_plane_hide_step(int x, int alpha)
{
    if (fade.active) return false;
    if (!ctx || !ctx->ui_owns_plane) return false;
    /* 离屏位置也适用于随后接管前景、先恢复 alpha 再画内容的 overlay。 */
    int y = alpha ? 0 : OVERLAY_HEIGHT;
    if (drm_warpper_set_layer_pose(ctx->drm_warpper, DRM_WARPPER_LAYER_OVERLAY,
                                  x, y, alpha, true) != 0) return false;
    offscreen = !alpha;
    return true;
}

bool ui_plane_palette(void)
{
    if (fade.active) return false;
    return ctx && ctx->ui_owns_plane &&
           drm_warpper_set_palette(ctx->drm_warpper, ui_palette_prepare()) == 0;
}

void ui_plane_dim(int amount)
{
    if (fade.active || !ctx || !ctx->ui_owns_plane || !ctx->drm_warpper) return;
    if (amount <= 0) {
        drm_warpper_set_palette(ctx->drm_warpper, ui_palette_prepare());
        return;
    }
    uint32_t pal[256];
    ui_palette_dim(ui_palette_prepare(), pal, amount);
    drm_warpper_set_palette(ctx->drm_warpper, pal);
}

static void fade_exec(void *var, int32_t value)
{
    (void)var;
    ui_plane_blackout(fade.from, (int)value);
}

static void fade_complete(lv_anim_t *anim)
{
    (void)anim;
    ui_plane_blackout(fade.from, 255);
    void (*done)(void) = fade.done;
    fade.done = NULL;
    if (done) done();
}

void ui_plane_fade_black(int held_dim, void (*done)(void))
{
    if (fade.active) return;
    fade.active = true;
    if (held_dim < 0) held_dim = 0;
    if (held_dim > 255) held_dim = 255;
    fade.from = held_dim;
    fade.done = done;
    if (!ctx || !ctx->ui_owns_plane || !ctx->drm_warpper) {
        fade_complete(NULL);
        return;
    }
    lv_anim_t anim;
    lv_anim_init(&anim);
    lv_anim_set_var(&anim, &fade);
    lv_anim_set_exec_cb(&anim, fade_exec);
    lv_anim_set_values(&anim, 0, 255);
    lv_anim_set_duration(&anim, 640);
    lv_anim_set_path_cb(&anim, lv_anim_path_ease_in_out);
    lv_anim_set_completed_cb(&anim, fade_complete);
    lv_anim_start(&anim);
}

bool ui_plane_fade_active(void)
{
    return fade.active;
}

void ui_plane_blackout(int held_dim, int amount)
{
    if (!ctx || !ctx->ui_owns_plane || !ctx->drm_warpper) return;
    if (held_dim < 0) held_dim = 0;
    if (held_dim > 255) held_dim = 255;
    uint32_t held[256], pal[256];
    ui_palette_dim(ui_palette_prepare(), held, held_dim);
    ui_palette_blackout(held, pal, amount);
    drm_warpper_set_palette(ctx->drm_warpper, pal);
}

bool ui_plane_acquire(void)
{
    if (!ctx) return false;
    if (ctx->ui_owns_plane) return true;
    if (!overlay_ui_acquire(ctx->overlay)) return false;
    if (confirm_on_retry && drm_warpper_set_layer_pose(ctx->drm_warpper,
            DRM_WARPPER_LAYER_OVERLAY, 0, OVERLAY_HEIGHT, 0, true) != 0) return false;
    confirm_on_retry = false;
    if (drm_warpper_set_palette(ctx->drm_warpper, ui_palette_prepare()) != 0) {
        confirm_on_retry = !overlay_ui_release(ctx->overlay);
        return false;
    }
    ctx->ui_owns_plane = true;
    offscreen = false;
    ui_frame_timers(true);
    memset(ctx->overlay->overlay_buf.vaddr, 0, ctx->overlay->overlay_buf.size);
    return true;
}

bool ui_plane_release(void)
{
    if (g_planes_down || fade.active) return true;
    if (!ctx || !ctx->ui_owns_plane) return true;
    if (!offscreen && !ui_plane_hide_step(0, 0)) return false;
    memset(ctx->overlay->overlay_buf.vaddr, 0, ctx->overlay->overlay_buf.size);
    if (!overlay_ui_release(ctx->overlay)) {
        offscreen = false;
        return false;
    }
    ctx->ui_owns_plane = false;
    ui_frame_timers(false);
    return true;
}
