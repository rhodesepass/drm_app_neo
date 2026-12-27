#include <apps/apps.h>
#include <stdbool.h>
#include <stdio.h>
#include <time.h>
#include <ui/ipc_helper.h>
#include <unistd.h>
#include <string.h>
#include <stdlib.h>

#include <lvgl/lvgl.h>
#include <lvgl/src/draw/sw/lv_draw_sw.h>
#include "render/lvgl_drm_warp.h"
#include "render/ui_palette.h"
#include "ui_screens/row_cache.h"
#include "config.h"
#include "render/layer_animation.h"
#include "utils/log.h"
#include "utils/misc.h"
#include "utils/compat.h"
#include "driver/key_enc_evdev.h"
#include "ui/filemanager.h"
#include "ui/font_registry.h"
#include "ui/ui_theme.h"
#include "prts/prts.h"
#include "ui/battery.h"

#include "ui_screens/screen_manager.h"
#include "ui_screens/ui_backend.h"
#include "ui_screens/ui_services.h"
#include "ui_screens/ui_preview.h"
#include "ui_screens/ui_plane.h"

#ifndef EPASS_UI_DRAW_LINES
#define EPASS_UI_DRAW_LINES 16
#endif

static uint32_t lvgl_drm_warp_tick_get_cb(void)
{
    return (uint32_t)(get_mono_us() / 1000);
}

static void lvgl_drm_warp_flush_cb(lv_display_t * disp, const lv_area_t * area, uint8_t * px_map)
{
    lvgl_drm_warp_t *lvgl_drm_warp = (lvgl_drm_warp_t *)lv_display_get_driver_data(disp);
    if (lvgl_drm_warp->ui_owns_plane && screens_palette_ready()) {
        buffer_object_t *fb = &lvgl_drm_warp->overlay->overlay_buf;
        uint32_t stride = lv_display_get_buf_active(disp)->header.stride;
        uint8_t *dst = fb->vaddr + (size_t)area->y1 * fb->pitch + area->x1;
        if (!menu_row_cache_flush(disp, area, px_map, stride, dst, fb->pitch)) {
            for (int y = area->y1; y <= area->y2; ++y, px_map += stride, dst += fb->pitch)
                ui_palette_row(dst, (const uint32_t *)px_map, lv_area_get_width(area));
        }
        if (lv_display_flush_is_last(disp))
            atomic_store(&lvgl_drm_warp->drm_warpper->ui_drawn, true);
    }

    if (lv_display_flush_is_last(disp))
        atomic_store(&lvgl_drm_warp->frame_ready, 1);
    lv_display_flush_ready(disp);
}

static void* lvgl_drm_warp_thread_entry(void *arg){
    lvgl_drm_warp_t *lvgl_drm_warp = (lvgl_drm_warp_t *)arg;
    log_info("==> LVGL Thread Started!");
    while(atomic_load(&lvgl_drm_warp->running)){
        uint32_t idle_time = lv_timer_handler();
        screens_tick();
        usleep(idle_time * 1000);
    }
    log_info("==> LVGL Thread Ended!");
    return NULL;
}


// key_enc_evdev 的 input_cb：转发到手写屏的导航状态机。
static bool screen_key_event_cb(uint32_t key){
    return screens_handle_key(key);
}

int lvgl_drm_warp_init(lvgl_drm_warp_t *lvgl_drm_warp,drm_warpper_t *drm_warpper,layer_animation_t *layer_animation,prts_t *prts,apps_t *apps){

    lvgl_drm_warp->drm_warpper = drm_warpper;
    lvgl_drm_warp->layer_animation = layer_animation;
    atomic_store(&lvgl_drm_warp->frame_ready, 0);

    lvgl_drm_warp->overlay = prts->overlay;

#if defined(LV_DRAW_SW_HAS_SET_THREADED) && (defined(EPASS_PC_TARGET) || !EPASS_PLATFORM_F1C)
    lv_draw_sw_set_threaded(false);
#endif
    lv_init();
    lv_tick_set_cb(lvgl_drm_warp_tick_get_cb);

    const size_t partial_sz = (size_t)UI_WIDTH * EPASS_UI_DRAW_LINES * sizeof(uint32_t);
    lvgl_drm_warp->partial_buf = malloc(partial_sz);
    if (!lvgl_drm_warp->partial_buf) return -1;

    lv_display_t * disp;
    disp = lv_display_create(UI_WIDTH, UI_HEIGHT);
    if (!disp) return -1;
    lv_display_set_color_format(disp, LV_COLOR_FORMAT_ARGB8888);
    lv_obj_set_style_bg_opa(lv_display_get_layer_bottom(disp), LV_OPA_TRANSP, 0);
    lv_display_set_buffers(disp,
        lvgl_drm_warp->partial_buf,
        NULL,
        partial_sz,
        LV_DISPLAY_RENDER_MODE_PARTIAL);

    lvgl_drm_warp->disp = disp;
    lv_display_set_driver_data(disp, lvgl_drm_warp);
    lv_display_set_flush_cb(disp, lvgl_drm_warp_flush_cb);
    menu_row_cache_use_display(disp);

    lvgl_drm_warp->key_enc_evdev.input_cb = screen_key_event_cb;
    /* dev_path 置空：扫描所有 /dev/input/event* 中带导航键的设备 */
    lvgl_drm_warp->key_enc_evdev.dev_path[0] = '\0';
    if (!key_enc_evdev_init(&lvgl_drm_warp->key_enc_evdev)) return -1;
    lvgl_drm_warp->keypad_indev = lvgl_drm_warp->key_enc_evdev.indev;

    // 手写 UI 起步：字体 -> 后端数据/动作 -> 平面滑动绑定 -> 建屏 -> 绑定导航 group。
    font_registry_init();
    ui_backend_init(prts, apps);
    ui_theme_apply(ui_backend_theme_get());   // 按存档应用深/浅主题(顺带把中文字体设成主题默认)
    ui_plane_device_bind(lvgl_drm_warp);
    filemanager_init(apps);
    screens_init();
    lv_indev_set_group(lvgl_drm_warp->keypad_indev, screens_group());

    // 跨线程服务桥 (告警/确认队列 + timer) 与电量/IPC 组件
    ui_services_init();
    if (ui_battery_init() != 0) return -1;
    // 副屏退出时 USB 服务可能立即发来 UIX 请求。先建好队列再监听，
    // 否则唯一的 IPC 线程会在容量仍为零的队列上等待。
    if (ui_ipc_helper_init(apps) != 0 || apps_start_ipc(apps) != 0) return -1;
    ui_preview_start();   // 命令行 `preview` 时轮播弹窗预览,否则 no-op
    char autostart_notice[256];
    apps_autostart_boot(apps, autostart_notice, sizeof(autostart_notice));

    atomic_store(&lvgl_drm_warp->running, 1);
    if (pthread_create(&lvgl_drm_warp->lvgl_thread, NULL, lvgl_drm_warp_thread_entry, lvgl_drm_warp) != 0) {
        log_error("Failed to create LVGL thread");
        atomic_store(&lvgl_drm_warp->running, 0);
        return -1;
    }
    if (*autostart_notice)
        ui_warning_custom("开机自启动错误", autostart_notice, UI_ICON_TRIANGLE_EXCLAMATION, UI_COLOR_WARNING);
    log_info("==> LVGL warpper Initalized!");
    return 0;
}

void lvgl_drm_warp_destroy(lvgl_drm_warp_t *lvgl_drm_warp){
    atomic_store(&lvgl_drm_warp->running, 0);
    pthread_join(lvgl_drm_warp->lvgl_thread, NULL);
    ui_plane_release();
    free(lvgl_drm_warp->partial_buf);
    key_enc_evdev_destroy(&lvgl_drm_warp->key_enc_evdev);
    ui_services_destroy();
    ui_battery_destroy();
    ui_ipc_helper_destroy();
}
