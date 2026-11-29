#pragma once

#include "lvgl.h"
#include "driver/drm_warpper.h"
#include <prts/prts.h>
#include <pthread.h>
#include <stdatomic.h>
#include "render/layer_animation.h"
#include "driver/key_enc_evdev.h"
#include "apps/apps_types.h"
typedef struct {
    drm_warpper_t *drm_warpper;
    layer_animation_t *layer_animation;

    lv_display_t * disp;

    overlay_t *overlay;
    bool ui_owns_plane;
    uint8_t *partial_buf;

    lv_indev_t *keypad_indev;
    key_enc_evdev_t key_enc_evdev;

    pthread_t lvgl_thread;
    atomic_int running;
    atomic_int frame_ready;

} lvgl_drm_warp_t;

int lvgl_drm_warp_init(lvgl_drm_warp_t *lvgl_drm_warp,drm_warpper_t *drm_warpper,layer_animation_t *layer_animation,prts_t* prts,apps_t *apps);
void lvgl_drm_warp_destroy(lvgl_drm_warp_t *lvgl_drm_warp);
void lvgl_drm_warp_tick(lvgl_drm_warp_t *lvgl_drm_warp);
