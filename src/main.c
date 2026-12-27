#include <apps/apps.h>
#include <ui_screens/ui_preview.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ui_screens/ui_services.h>
#include <unistd.h>
#include <stdint.h>
#include <stdbool.h>
#include <signal.h>
#include <sys/time.h>
#ifndef _WIN32
#include <sys/wait.h>  // Windows 无子进程回收（后台 app 走 POSIX，见 apps.c）
#endif

#include "config.h"
#if !EPASS_PLATFORM_F1C && !defined(EPASS_PC_TARGET) && !defined(_WIN32)
#include <spawn.h>
extern char **environ;
#endif
#include "driver/drm_warpper.h"
#include "utils/log.h"
#include "utils/compat.h"
#include "render/mediaplayer.h"
#include "render/lvgl_drm_warp.h"
#include "overlay/overlay.h"
#include "render/c8pal.h"
#include "utils/timer.h"
#include "render/layer_animation.h"
#include "utils/settings.h"
#include "utils/timer.h"
#include "utils/cacheassets.h"
#include "utils/respath.h"
#include "prts/prts.h"
#include "utils/misc.h"
#include "utils/bmc.h"
#include "ui_screens/ui_plane.h"
#include "app_leave.h"

/* global variables */
drm_warpper_t g_drm_warpper;
mediaplayer_t g_mediaplayer;
lvgl_drm_warp_t g_lvgl_drm_warp;
prts_timer_t g_prts_timer;
layer_animation_t g_layer_animation;
settings_t g_settings;
overlay_t g_overlay;
cacheassets_t g_cacheassets;
prts_t g_prts;
apps_t g_apps;

int g_running = 1;
int g_exitcode = 0;
volatile sig_atomic_t g_leave_committed;
volatile sig_atomic_t g_planes_down;

static int s_leave_code;
static bool s_leave_started;

static void leave_planes(void)
{
    // overlay 还盖着屏幕时先拆 video，再拆 overlay，CRTC 落到黑背景。
    mediaplayer_stop(&g_mediaplayer);
    drm_warpper_disable_layer_sync(&g_drm_warpper, DRM_WARPPER_LAYER_OVERLAY);
    g_planes_down = 1;
    g_exitcode = s_leave_code;
    g_running = 0;
}

void app_leave(int held_dim, int exitcode)
{
    if (s_leave_started) return;
    s_leave_started = true;
    s_leave_code = exitcode;
    g_leave_committed = 1;
    ui_plane_fade_black(held_dim, leave_planes);
}

void signal_handler(int sig)
{
    if (g_leave_committed) return;
    log_info("received signal %d, shutting down", sig);
    g_running = 0;
    g_exitcode = 0;
}

// video 层按解码尺寸记录挂载几何(惰性：plane 由显示线程随首帧启用，
// 不占黑 buffer；stop 后 plane disable，露出 DEBE 黑背景)。
// 任意有效解码尺寸均可挂载；已知旧素材仍按约定裁掉编码 padding。
//
// vdec fb 宽为 VE 输出宽(32 对齐)，通常 > 屏幕真实宽度。统一走 src 裁窗 +
// dst=屏幕真实尺寸:
//   当代素材:crop 左 SCREEN_WIDTH×SCREEN_HEIGHT，1:1 不缩放(裁掉右侧 padding)。
//   旧素材(384x640,真实 360x640)@720 档:crop 左 360×640，DEFE 放大到 720×1280(等比 2x)。
//   高清素材(736x1280,真实 720x1280)@360 档:crop 左 720×1280，DEFE 缩小到 360×640(等比 1/2)。
//   其他尺寸:取完整编码画面，由 DEFE 直接拉伸到全屏。
//   已知素材的 padding 均被裁窗排除，不参与缩放采样。
int video_layer_ensure_mount(int src_w, int src_h){
    if (src_w <= 0 || src_h <= 0) {
        log_error("invalid video size %dx%d", src_w, src_h);
        return -1;
    }

    if (src_w == VIDEO_WIDTH && src_h == VIDEO_HEIGHT) {
        drm_warpper_set_layer_geometry(&g_drm_warpper, DRM_WARPPER_LAYER_VIDEO, 0, 0,
                                       SCREEN_WIDTH, SCREEN_HEIGHT,
                                       SCREEN_WIDTH, SCREEN_HEIGHT);
#ifdef VIDEO_LEGACY_WIDTH
    } else if (src_w == VIDEO_LEGACY_WIDTH && src_h == VIDEO_LEGACY_HEIGHT) {
        drm_warpper_set_layer_geometry(&g_drm_warpper, DRM_WARPPER_LAYER_VIDEO, 0, 0,
                                       VIDEO_LEGACY_CROP_WIDTH, VIDEO_LEGACY_HEIGHT,
                                       SCREEN_WIDTH, SCREEN_HEIGHT);
#endif
#ifdef VIDEO_HIRES_WIDTH
    } else if (src_w == VIDEO_HIRES_WIDTH && src_h == VIDEO_HIRES_HEIGHT) {
        drm_warpper_set_layer_geometry(&g_drm_warpper, DRM_WARPPER_LAYER_VIDEO, 0, 0,
                                       VIDEO_HIRES_CROP_WIDTH, VIDEO_HIRES_HEIGHT,
                                       SCREEN_WIDTH, SCREEN_HEIGHT);
#endif
    } else {
        drm_warpper_set_layer_geometry(&g_drm_warpper, DRM_WARPPER_LAYER_VIDEO, 0, 0,
                                       src_w, src_h,
                                       SCREEN_WIDTH, SCREEN_HEIGHT);
        log_info("video %dx%d stretched to screen %dx%d",
                 src_w, src_h, SCREEN_WIDTH, SCREEN_HEIGHT);
    }
    return 0;
}


// ============ 组件依赖关系： ============
// LayerAnimation 依赖 PRTS定时器 与 drm warpper
// mediaplayer 依赖 drm warpper
// overlay 依赖 drm warpper 与 layer animation
// prts 依赖 overlay
// apps 依赖 prts
// lvgl_drm_warp 依赖 drm_warpper,prts,apps

// ============ 组件初始化顺序： ============
// 1. drm warpper
// 2. prts timer
// 3. settings
// 4. layer animation
// 5. mediaplayer
// 6. overlay
// 7. prts
// 8. cacheassets
// 9. apps
// 10. lvgl_drm_warp

int main(int argc, char *argv[]){
    if(argc >= 2){
        if(strcmp(argv[1], "version") == 0){
            printf("APP_VERSION: %s\n", APP_VERSION_STRING);
            printf("COMPILE_TIME: %s\n", COMPILE_TIME);
            return 0;
        }
        // 弹窗预览 (PC/sim 调试用):`preview [间隔ms]`,轮播 warning/confirm/fido-uix/usbselect 看排版。
        if(strcmp(argv[1], "preview") == 0){
            g_ui_preview_interval_ms = (argc >= 3) ? atoi(argv[2]) : 3000;
            if(g_ui_preview_interval_ms <= 0) g_ui_preview_interval_ms = 3000;
        }
    }


#ifdef APP_RELEASE
    log_warn("Release mode is enabled. Most logs are disabled.");
#endif // APP_RELEASE

    signal(SIGINT, signal_handler);
    signal(SIGTERM, signal_handler);

    fprintf(stderr,"APP_VERSION: %s\n", APP_VERSION_STRING);
    fprintf(stderr,"COMPILE_TIME: %s\n", COMPILE_TIME);

    fputs(APP_BARNER, stderr);
    log_info("==> Starting EPass DRM APP!");

    // ============ 资源目录解析 ===============
    // 解析可执行文件同级 res/ 目录, 后续所有内置资源路径都基于它。
    respath_init();

    // ============ DRM Warpper 初始化 ===============
    if (drm_warpper_init(&g_drm_warpper) != 0) {
        log_error("failed to initialize DRM; aborting before creating display layers");
        return 1;
    }

    // ============ PRTS 计时器 初始化 ===============
    if (prts_timer_init(&g_prts_timer) != 0) return 1;

    // ============ 设置 初始化 ===============
    settings_init(&g_settings);

    // ============ 图层动画 初始化 ===============
    if (layer_animation_init(&g_layer_animation, &g_drm_warpper) != 0) return 1;

    // ============ Mediaplayer 初始化 ===============
    if (drm_warpper_init_layer(
        &g_drm_warpper, 
        DRM_WARPPER_LAYER_VIDEO, 
        VIDEO_WIDTH, 
        VIDEO_HEIGHT, 
    DRM_WARPPER_LAYER_MODE_NV12) != 0) return 1;

    // 老 FIXME 里那两块"跑 modeset 用"的黑 buffer 已优化掉：video 层惰性
    // 挂载(首帧随 mount 属性一起 commit)，stop 后 disable plane 露出黑背景

    /* initialize mediaplayer */
    if (mediaplayer_init(&g_mediaplayer, &g_drm_warpper) != 0) {
        log_error("failed to initialize mediaplayer");
        drm_warpper_destroy(&g_drm_warpper);
        return -1;
    }

    // ============ OVERLAY 初始化 ===============
    if (drm_warpper_init_layer(
        &g_drm_warpper,
        DRM_WARPPER_LAYER_OVERLAY,
        UI_WIDTH, UI_HEIGHT,
#if OVERLAY_USE_C8
        DRM_WARPPER_LAYER_MODE_C8
#else
        DRM_WARPPER_LAYER_MODE_ARGB8888
#endif
    ) != 0) return 1;

#if OVERLAY_USE_C8
    // 烘焙段上表(此时 overlay 空,换表不可见)
    c8pal_init(&g_drm_warpper);
#endif

    if (overlay_init(&g_overlay, &g_drm_warpper, &g_layer_animation) != 0) return 1;

    // ============ PRTS 初始化===============
    prts_init(&g_prts, &g_overlay);

    // 内建前景条仅在干员信息层出现时使用，读盘可以与视频播放重叠。
    uint8_t* cache_buf = malloc(CACHED_ASSETS_MAX_SIZE);
    if(!cache_buf){
        log_error("failed to allocate cache buffer");
        return -1;
    }
    cacheassets_init(&g_cacheassets, cache_buf, CACHED_ASSETS_MAX_SIZE);
    cacheassets_put_asset(&g_cacheassets, CACHE_ASSETS_AK_BAR, (char *)respath(CACHED_ASSETS_FILE_AK_BAR));
    cacheassets_put_asset(&g_cacheassets, CACHE_ASSETS_BTM_LEFT_BAR, (char *)respath(CACHED_ASSETS_FILE_BTM_LEFT_BAR));
    cacheassets_put_asset(&g_cacheassets, CACHE_ASSETS_TOP_LEFT_RECT, (char *)respath(CACHED_ASSETS_FILE_TOP_LEFT_RECT));
    cacheassets_put_asset(&g_cacheassets, CACHE_ASSETS_TOP_LEFT_RHODES, (char *)respath(CACHED_ASSETS_FILE_TOP_LEFT_RHODES));
    cacheassets_put_asset(&g_cacheassets, CACHE_ASSETS_TOP_RIGHT_BAR, (char *)respath(CACHED_ASSETS_FILE_TOP_RIGHT_BAR));
    cacheassets_put_asset(&g_cacheassets, CACHE_ASSETS_TOP_RIGHT_ARROW, (char *)respath(CACHED_ASSETS_FILE_TOP_RIGHT_ARROW));
    log_info("Cached assets: %d", g_cacheassets.curr_size);

    // ============ APPS 初始化 ===============
    if (apps_init(&g_apps, &g_prts) != 0) return 1;

    if (lvgl_drm_warp_init(&g_lvgl_drm_warp, &g_drm_warpper,&g_layer_animation,&g_prts,&g_apps) != 0) {
        log_error("LVGL initialization failed; leaving BMC in recovery-safe mode");
        return 1;
    }
    if(prts_ui_ready(&g_prts) != 0) return 1;


    // ============ 主循环 ===============
#if !EPASS_PLATFORM_F1C && !defined(EPASS_PC_TARGET) && !defined(_WIN32)
    // 扫描和回收由同一线程管理，避免与下面的 waitpid(-1) 抢收子进程。
    pid_t catalog_pid = 0;
#endif
    while(g_running){
        if (bmc_boot_ready_poll(atomic_load(&g_drm_warpper.frame_presented) &&
                                atomic_load(&g_drm_warpper.thread_running) &&
                                atomic_load(&g_lvgl_drm_warp.frame_ready) &&
                                atomic_load(&g_lvgl_drm_warp.running)) > 0)
            log_info("BMC acknowledged complete application startup");
#ifndef _WIN32
        int status;
        pid_t pid;
        // 处理子进程（后台app）退出
        while ((pid = waitpid(-1, &status, WNOHANG)) > 0) {
#if !EPASS_PLATFORM_F1C && !defined(EPASS_PC_TARGET)
            if (pid == catalog_pid) {
                catalog_pid = 0;
                if (!WIFEXITED(status) || WEXITSTATUS(status))
                    log_warn("cannot refresh package catalog");
                // 持锁的安装器可能已发布新清单，即使 try-refresh 跳过也要重读。
                atomic_store(&g_apps.reload_pending, true);
            }
#endif
            if (WIFEXITED(status)) {
                log_info("child process %d exited with status %d", pid, WEXITSTATUS(status));
            }
        }
#if !EPASS_PLATFORM_F1C && !defined(EPASS_PC_TARGET)
        if (!catalog_pid && !atomic_load(&g_prts.reload_suppressed) &&
            atomic_exchange(&g_apps.catalog_requested, false)) {
            char *args[] = { "/rom/usr/bin/epass-packages", "try-refresh", NULL };
            int err = posix_spawn(&catalog_pid, args[0], NULL, NULL, args, environ);
            if (err) {
                catalog_pid = 0;
                log_warn("cannot start package catalog refresh: %s", strerror(err));
                atomic_store(&g_apps.reload_pending, true);
            }
        }
#endif
#endif
        usleep(1 * 1000 * 1000);
    }

    /* cleanup */
    log_info("==> Shutting down EPass DRM APP!");
    apps_stop_ipc(&g_apps);
    prts_stop(&g_prts);
    // overlay 的清理依赖定时器投递 worker，必须在销毁 timer 前完成。
    overlay_abort(&g_overlay);
    prts_timer_destroy(&g_prts_timer);
    lvgl_drm_warp_destroy(&g_lvgl_drm_warp);
    apps_destroy(&g_apps, g_exitcode == EXITCODE_APPSTART || g_exitcode == EXITCODE_WIFI_DISPLAY);
    overlay_destroy(&g_overlay);
    mediaplayer_stop(&g_mediaplayer);
    mediaplayer_destroy(&g_mediaplayer);
    drm_warpper_destroy(&g_drm_warpper);
    settings_destroy(&g_settings);

    free(cache_buf);    
    return g_exitcode;
}
