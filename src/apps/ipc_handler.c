#include "apps/ipc_handler.h"
#include "apps/ipc_common.h"
#include "apps/apps_types.h"
#include "ui_enums.h"
#include <overlay/overlay.h>
#include <overlay/spine.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <ui_screens/ui_services.h>
#include <ui_screens/ui_backend.h>
#include <ui/ipc_helper.h>
#include <ui/uix_session.h>
#include <utils/log.h>
#include <utils/settings.h>
#include <render/mediaplayer.h>
#include <overlay/transitions.h>
extern settings_t g_settings;
extern mediaplayer_t g_mediaplayer;
// =========================================
// UI 子模块 处理方法
// =========================================
inline static int handle_ui_warning(ipc_req_t *req, ipc_resp_t *resp){
    /* 格式化重写分区表时 sd-hotplug 会误报「无法识别的存储卡」。 */
    if (mediaplayer_playback_held(&g_mediaplayer)) {
        resp->type = IPC_RESP_OK;
        return calculate_ipc_resp_size_by_req(req->type);
    }
    ui_warning_custom(
        req->ui_warning.title, 
        req->ui_warning.desc, 
        req->ui_warning.icon, 
        req->ui_warning.color
    );
    resp->type = IPC_RESP_OK;
    return calculate_ipc_resp_size_by_req(req->type);
}

inline static int handle_ui_get_current_screen(ipc_req_t *req, ipc_resp_t *resp){
    resp->ui_current_screen.screen = ui_get_current_screen();
    resp->type = IPC_RESP_OK;
    return calculate_ipc_resp_size_by_req(req->type);
}

inline static int handle_ui_set_current_screen(ipc_req_t *req, ipc_resp_t *resp){
    ui_ipc_helper_req_t* helper_req = (ui_ipc_helper_req_t*)malloc(sizeof(ui_ipc_helper_req_t));
    if(helper_req == NULL){
        log_error("handle_ui_set_current_screen: malloc failed");
        resp->type = IPC_RESP_ERROR_NOMEM;
        return sizeof(ipc_resp_type_t);
    }
    helper_req->type = UI_IPC_HELPER_REQ_TYPE_SET_CURRENT_SCREEN;
    helper_req->target_screen = req->ui_set_current_screen.screen;
    helper_req->on_heap = true;
    ui_ipc_helper_request(helper_req);
    resp->type = IPC_RESP_OK;
    return calculate_ipc_resp_size_by_req(req->type);
}

inline static int handle_ui_force_dispimg(ipc_req_t *req, ipc_resp_t *resp){
    ui_ipc_helper_req_t* helper_req = (ui_ipc_helper_req_t*)malloc(sizeof(ui_ipc_helper_req_t));
    if(helper_req == NULL){
        log_error("handle_ui_force_dispimg: malloc failed");
        resp->type = IPC_RESP_ERROR_NOMEM;
        return sizeof(ipc_resp_type_t);
    }
    helper_req->type = UI_IPC_HELPER_REQ_TYPE_FORCE_DISPIMG;
    strncpy(helper_req->dispimg_path, req->ui_force_dispimg.path, sizeof(helper_req->dispimg_path));
    helper_req->on_heap = true;
    ui_ipc_helper_request(helper_req);
    resp->type = IPC_RESP_OK;
    return calculate_ipc_resp_size_by_req(req->type);
}

// =========================================
// PRTS 子模块 处理方法
// =========================================
inline static int handle_prts_get_status(apps_t *apps, ipc_req_t *req, ipc_resp_t *resp){
    if(apps->prts == NULL){
        log_error("handle_prts_get_status: prts is NULL");
        resp->type = IPC_RESP_ERROR_INVALID_REQUEST;
        return sizeof(ipc_resp_type_t);
    }
    prts_t *prts = apps->prts;
    pthread_mutex_lock(&prts->catalog_lock);
    resp->prts_status.state = prts->state;
    resp->prts_status.operator_count = prts->operator_count;
    resp->prts_status.operator_index = prts->operator_index;
    pthread_mutex_unlock(&prts->catalog_lock);
    resp->type = IPC_RESP_OK;
    return calculate_ipc_resp_size_by_req(req->type);
}

inline static int handle_prts_set_operator(apps_t *apps, ipc_req_t *req, ipc_resp_t *resp){
    if(apps->prts == NULL){
        log_error("handle_prts_set_operator: prts is NULL");
        resp->type = IPC_RESP_ERROR_INVALID_REQUEST;
        return sizeof(ipc_resp_type_t);
    }
    prts_t *prts = apps->prts;
    int operator_index = req->prts_set_operator.operator_index;
    
    // 验证索引有效性
    if(!prts_request_set_operator(prts, operator_index)){
        log_error("handle_prts_set_operator: invalid operator_index: %d (count: %d)", 
                  operator_index, prts->operator_count);
        resp->type = IPC_RESP_ERROR_INVALID_REQUEST;
        return sizeof(ipc_resp_type_t);
    }
    
    resp->type = IPC_RESP_OK;
    return calculate_ipc_resp_size_by_req(req->type);
}

inline static int handle_prts_get_operator_info(apps_t *apps, ipc_req_t *req, ipc_resp_t *resp){
    if(apps->prts == NULL){
        log_error("handle_prts_get_operator_info: prts is NULL");
        resp->type = IPC_RESP_ERROR_INVALID_REQUEST;
        return sizeof(ipc_resp_type_t);
    }
    prts_t *prts = apps->prts;
    int operator_index = req->prts_get_operator.operator_index;
    pthread_mutex_lock(&prts->catalog_lock);
    // 验证索引有效性
    if(operator_index < 0 || operator_index >= prts->operator_count){
        log_error("handle_prts_get_operator_info: invalid operator_index: %d (count: %d)", 
                  operator_index, prts->operator_count);
        pthread_mutex_unlock(&prts->catalog_lock);
        resp->type = IPC_RESP_ERROR_INVALID_REQUEST;
        return sizeof(ipc_resp_type_t);
    }
    
    prts_operator_entry_t *operator = prts->operators[operator_index];
    resp->prts_operator_info.operator_index = operator->index;
    strncpy(resp->prts_operator_info.operator_name, operator->operator_name, 
            sizeof(resp->prts_operator_info.operator_name));
    resp->prts_operator_info.uuid = operator->uuid;
    strncpy(resp->prts_operator_info.description, operator->description, 
            sizeof(resp->prts_operator_info.description));
    strncpy(resp->prts_operator_info.icon_path, operator->icon_path, 
            sizeof(resp->prts_operator_info.icon_path));
    resp->prts_operator_info.source = operator->source;
    pthread_mutex_unlock(&prts->catalog_lock);
    resp->type = IPC_RESP_OK;
    return calculate_ipc_resp_size_by_req(req->type);
}

inline static int handle_prts_set_blocked_auto_switch(apps_t *apps, ipc_req_t *req, ipc_resp_t *resp){
    if(apps->prts == NULL){
        log_error("handle_prts_set_blocked_auto_switch: prts is NULL");
        resp->type = IPC_RESP_ERROR_INVALID_REQUEST;
        return sizeof(ipc_resp_type_t);
    }
    prts_t *prts = apps->prts;
    bool is_blocked = req->prts_set_blocked_auto_switch.is_blocked;
    atomic_store(&prts->is_auto_switch_blocked, is_blocked ? 1 : 0);
    resp->type = IPC_RESP_OK;
    return calculate_ipc_resp_size_by_req(req->type);
}

inline static int handle_prts_reload_assets(apps_t *apps, ipc_req_t *req, ipc_resp_t *resp){
    if(apps->prts == NULL){
        log_error("handle_prts_reload_assets: prts is NULL");
        resp->type = IPC_RESP_ERROR_INVALID_REQUEST;
        return sizeof(ipc_resp_type_t);
    }
    if (atomic_load(&apps->prts->reload_suppressed)) {
        resp->type = IPC_RESP_OK;
        return calculate_ipc_resp_size_by_req(req->type);
    }
    ui_ipc_helper_req_t* helper_req = (ui_ipc_helper_req_t*)malloc(sizeof(ui_ipc_helper_req_t));
    if(helper_req == NULL){
        log_error("handle_prts_reload_assets: malloc failed");
        resp->type = IPC_RESP_ERROR_NOMEM;
        return sizeof(ipc_resp_type_t);
    }
    helper_req->type = UI_IPC_HELPER_REQ_TYPE_SET_CURRENT_SCREEN;
    helper_req->target_screen = curr_screen_t_SCREEN_SPINNER;
    helper_req->on_heap = true;
    ui_ipc_helper_request(helper_req);

    prts_request_reload_assets(apps->prts);
    resp->type = IPC_RESP_OK;
    return calculate_ipc_resp_size_by_req(req->type);
}

inline static int handle_apps_reload_list(apps_t *apps, ipc_req_t *req, ipc_resp_t *resp){
    if (apps != NULL && apps->prts != NULL &&
        atomic_load(&apps->prts->reload_suppressed)) {
        resp->type = IPC_RESP_OK;
        return calculate_ipc_resp_size_by_req(req->type);
    }
#if !EPASS_PLATFORM_F1C && !defined(EPASS_PC_TARGET) && !defined(_WIN32)
    /* A package commit may itself be waiting for this IPC acknowledgement. */
    if (system("/rom/usr/bin/epass-packages try-refresh") != 0)
        log_warn("cannot refresh package catalog");
#endif
    // 应用列表由 LVGL 线程读取,重扫也必须在该线程做。投递一个 helper 请求过去,
    // 由 ui_ipc_helper_timer_cb 在 LVGL 线程内 apps_reload + 重建应用列表屏。
    ui_ipc_helper_req_t* helper_req = (ui_ipc_helper_req_t*)malloc(sizeof(ui_ipc_helper_req_t));
    if(helper_req == NULL){
        log_error("handle_apps_reload_list: malloc failed");
        resp->type = IPC_RESP_ERROR_NOMEM;
        return sizeof(ipc_resp_type_t);
    }
    helper_req->type = UI_IPC_HELPER_REQ_TYPE_RELOAD_APPS;
    helper_req->on_heap = true;
    ui_ipc_helper_request(helper_req);

    resp->type = IPC_RESP_OK;
    return calculate_ipc_resp_size_by_req(req->type);
}

// =========================================
// Settings 子模块 处理方法
// =========================================
#if !EPASS_PLATFORM_F1C
static int handle_menu_settings(const ipc_req_t *req, ipc_resp_t *resp)
{
    enum { BRIGHTNESS, THEME, SKIP_INTRO, HIDE_OVERLAY, MODE, INTERVAL, LOW_BATTERY, BOOT, READ = 255 };
    static const uint8_t maximum[] = {9, 1, 1, 1, 2, 4, 1, 2};
    unsigned field = req->menu_settings.field, value = req->menu_settings.value;
    if (field != READ && (field >= sizeof(maximum) || value > maximum[field] ||
                          (field == BRIGHTNESS && !value))) {
        resp->type = IPC_RESP_ERROR_INVALID_REQUEST;
        return sizeof(resp->type);
    }
    resp->type = IPC_RESP_ERROR_STATE_CONFLICT;
    if (field == BOOT && !ui_backend_boot_mode_save(value)) return sizeof(resp->type);
    int boot = ui_backend_boot_mode_last_saved();
    if (boot < 0) boot = ui_backend_boot_mode_active();
    settings_t *s = &g_settings;
    settings_lock(s);
    if (field < BOOT) {
        uint8_t before[SETTINGS_LENGTH];
        memcpy(before, s, sizeof(before));
        switch (field) {
        case BRIGHTNESS: s->brightness = value; break;
        case THEME: s->theme_id = value; break;
        case SKIP_INTRO: s->ctrl_word.no_intro_block = value; break;
        case HIDE_OVERLAY: s->ctrl_word.no_overlay_block = value; break;
        case MODE: s->switch_mode = (sw_mode_t)value; break;
        case INTERVAL: s->switch_interval = (sw_interval_t)value; break;
        case LOW_BATTERY: s->ctrl_word.lowbat_trip = value; break;
        }
        if (!settings_save_locked(s)) {
            memcpy(s, before, sizeof(before));
            settings_unlock(s);
            return sizeof(resp->type);
        }
        if (field == BRIGHTNESS) settings_set_brightness(value);
    }
    uint8_t *out = resp->menu_settings;
    out[BRIGHTNESS] = s->brightness;
    out[THEME] = s->theme_id;
    out[SKIP_INTRO] = s->ctrl_word.no_intro_block;
    out[HIDE_OVERLAY] = s->ctrl_word.no_overlay_block;
    out[MODE] = s->switch_mode;
    out[INTERVAL] = s->switch_interval;
    out[LOW_BATTERY] = s->ctrl_word.lowbat_trip;
    out[BOOT] = boot < 0 ? 255 : boot;
    settings_unlock(s);
    resp->type = IPC_RESP_OK;
    return calculate_ipc_resp_size_by_req(IPC_REQ_MENU_SETTINGS);
}
#endif

inline static int handle_settings_get(ipc_req_t *req, ipc_resp_t *resp){
    settings_lock(&g_settings);
    resp->settings.brightness = g_settings.brightness;
    resp->settings.switch_interval = g_settings.switch_interval;
    resp->settings.switch_mode = g_settings.switch_mode;
    resp->settings.usb_mode = g_settings.usb_mode;
    resp->settings.ctrl_word = g_settings.ctrl_word;
    settings_unlock(&g_settings);
    resp->type = IPC_RESP_OK;
    return calculate_ipc_resp_size_by_req(req->type);
}

inline static int handle_settings_set(ipc_req_t *req, ipc_resp_t *resp){
    settings_lock(&g_settings);
    g_settings.brightness = req->settings.brightness;
    g_settings.switch_interval = req->settings.switch_interval;
    g_settings.switch_mode = req->settings.switch_mode;
    // usb_mode 字段保留落盘占位但不再触发 usbctl：USB 由 usb_aio_handler 接管
    g_settings.usb_mode = req->settings.usb_mode;
    g_settings.ctrl_word = req->settings.ctrl_word;
    settings_unlock(&g_settings);

    // 保存设置并应用（设置亮度）
    settings_update(&g_settings);
    resp->type = IPC_RESP_OK;
    return calculate_ipc_resp_size_by_req(req->type);
}

// =========================================
// MediaPlayer 子模块 处理方法
// =========================================
inline static int handle_mediaplayer_get_video_path(ipc_req_t *req, ipc_resp_t *resp){
    // 检查 mediaplayer 是否已初始化（通过检查 drm_warpper 指针）
    if(g_mediaplayer.drm_warpper == NULL){
        log_error("handle_mediaplayer_get_video_path: mediaplayer not initialized");
        resp->type = IPC_RESP_ERROR_INVALID_REQUEST;
        return sizeof(ipc_resp_type_t);
    }
    strncpy(resp->mediaplayer_video_path.path, g_mediaplayer.video_path, 
            sizeof(resp->mediaplayer_video_path.path));
    resp->mediaplayer_video_path.path[sizeof(resp->mediaplayer_video_path.path) - 1] = '\0';
    resp->type = IPC_RESP_OK;
    return calculate_ipc_resp_size_by_req(req->type);
}

inline static int handle_mediaplayer_set_video_path(ipc_req_t *req, ipc_resp_t *resp){
    // 检查 mediaplayer 是否已初始化（通过检查 drm_warpper 指针）
    if(g_mediaplayer.drm_warpper == NULL){
        log_error("handle_mediaplayer_set_video_path: mediaplayer not initialized");
        resp->type = IPC_RESP_ERROR_INVALID_REQUEST;
        return sizeof(ipc_resp_type_t);
    }
    // 这是"直接设置并播放"
    mediaplayer_stop(&g_mediaplayer);
    int ret = mediaplayer_play_video(&g_mediaplayer, req->mediaplayer_video_path.path, false);
    if(ret != 0){
        log_error("handle_mediaplayer_set_video_path: mediaplayer_play_video failed");
        ui_warning_playback(ret);
        resp->type = IPC_RESP_ERROR_INVALID_REQUEST;
        return sizeof(ipc_resp_type_t);
    }
    resp->type = IPC_RESP_OK;
    return calculate_ipc_resp_size_by_req(req->type);
}

// =========================================
// Overlay 子模块 处理方法
// =========================================

// 用于存储视频路径的结构体（用于 middle_cb）
typedef struct {
    char video_path[128];
} overlay_video_userdata_t;

// 用于存储过渡参数的结构体（用于 end_cb 释放图片）
typedef struct {
    oltr_params_t* params;
    overlay_video_userdata_t* middle_userdata;  // 如果有视频切换，需要释放
} overlay_params_userdata_t;

// middle_cb: 在过渡中间切换视频
static void overlay_transition_middle_cb_video(void* userdata, bool is_last){
    overlay_video_userdata_t* data = (overlay_video_userdata_t*)userdata;
    log_trace("overlay_transition_middle_cb_video: switching video to %s", data->video_path);
    // 检查 mediaplayer 是否已初始化（通过检查 drm_warpper 指针）
    if(g_mediaplayer.drm_warpper == NULL){
        log_error("overlay_transition_middle_cb_video: mediaplayer not initialized");
        return;
    }
    mediaplayer_stop(&g_mediaplayer);
    int rc = mediaplayer_play_video(&g_mediaplayer, data->video_path, false);
    if(rc != 0){
        log_error("overlay_transition_middle_cb_video: play_video failed: %s", data->video_path);
        ui_warning_playback(rc);
    }
}

// end_cb: 释放图片资源和其他资源
static void overlay_transition_end_cb_free_image(void* userdata, bool is_last){
    overlay_params_userdata_t* data = (overlay_params_userdata_t*)userdata;
    log_trace("overlay_transition_end_cb_free_image: freeing image and resources");
    overlay_transition_free_image(data->params);
    // 释放 params
    free(data->params);
    // 如果有 middle_userdata，也需要释放
    if(data->middle_userdata != NULL){
        free(data->middle_userdata);
    }
    // 释放 userdata 结构体
    free(data);
}

inline static int handle_overlay_schedule_transition(apps_t *apps, ipc_req_t *req, ipc_resp_t *resp){
    if(apps->prts == NULL || apps->prts->overlay == NULL){
        log_error("handle_overlay_schedule_transition: prts or overlay is NULL");
        resp->type = IPC_RESP_ERROR_INVALID_REQUEST;
        return sizeof(ipc_resp_type_t);
    }
    
    overlay_t* overlay = apps->prts->overlay;
    // 先终止overlay上的其他操作。
    overlay_abort(overlay);
    
    // 分配并填充 oltr_params_t
    oltr_params_t* params = (oltr_params_t*)malloc(sizeof(oltr_params_t));
    if(params == NULL){
        log_error("handle_overlay_schedule_transition: malloc failed for params");
        resp->type = IPC_RESP_ERROR_NOMEM;
        return sizeof(ipc_resp_type_t);
    }
    
    params->duration = req->overlay_schedule_transition.duration;
    params->type = req->overlay_schedule_transition.type;
    strncpy(params->image_path, req->overlay_schedule_transition.image_path, sizeof(params->image_path));
    params->image_path[sizeof(params->image_path) - 1] = '\0';
    params->background_color = req->overlay_schedule_transition.background_color;
    params->image_w = 0;
    params->image_h = 0;
    params->image_addr = NULL;
    // IPC 路径不带 epconfig，图片视为当前分辨率基准，不放大
    params->src_upscale = 1;
    params->src_downscale = 1;
    
    // 加载图片。如果image_path为空 自动不加载。
    overlay_transition_load_image(params);
    
    // 分配 callback 结构体
    oltr_callback_t* callback = (oltr_callback_t*)malloc(sizeof(oltr_callback_t));
    if(callback == NULL){
        log_error("handle_overlay_schedule_transition: malloc failed for callback");
        overlay_transition_free_image(params);
        free(params);
        resp->type = IPC_RESP_ERROR_NOMEM;
        return sizeof(ipc_resp_type_t);
    }
    
    // 分配用于 end_cb 的 userdata
    overlay_params_userdata_t* end_userdata = (overlay_params_userdata_t*)malloc(sizeof(overlay_params_userdata_t));
    if(end_userdata == NULL){
        log_error("handle_overlay_schedule_transition: malloc failed for end_userdata");
        overlay_transition_free_image(params);
        free(params);
        free(callback);
        resp->type = IPC_RESP_ERROR_NOMEM;
        return sizeof(ipc_resp_type_t);
    }
    
    end_userdata->params = params;
    end_userdata->middle_userdata = NULL;  // 纯过渡，没有视频切换
    
    // 设置 callback
    callback->middle_cb = NULL;  // 纯过渡，不需要视频切换
    callback->middle_cb_userdata = NULL;
    callback->end_cb = overlay_transition_end_cb_free_image;
    callback->end_cb_userdata = end_userdata;
    callback->on_heap = true;
    callback->end_cb_userdata_on_heap = false;  // end_cb 自己处理释放，cleanup 不需要

    // 根据类型调用对应的过渡函数
    switch(params->type){
        case TRANSITION_TYPE_FADE:
            overlay_transition_fade(overlay, callback, params);
            break;
        case TRANSITION_TYPE_MOVE:
            overlay_transition_move(overlay, callback, params);
            break;
        case TRANSITION_TYPE_SWIPE:
            overlay_transition_swipe(overlay, callback, params);
            break;
        default:
            log_error("handle_overlay_schedule_transition: invalid transition type: %d", params->type);
            overlay_transition_free_image(params);
            free(params);
            free(callback);
            free(end_userdata);
            resp->type = IPC_RESP_ERROR_INVALID_REQUEST;
            return sizeof(ipc_resp_type_t);
    }
    
    resp->type = IPC_RESP_OK;
    return calculate_ipc_resp_size_by_req(req->type);
}

inline static int handle_overlay_schedule_transition_video(apps_t *apps, ipc_req_t *req, ipc_resp_t *resp){
    if(apps->prts == NULL || apps->prts->overlay == NULL){
        log_error("handle_overlay_schedule_transition_video: prts or overlay is NULL");
        resp->type = IPC_RESP_ERROR_INVALID_REQUEST;
        return sizeof(ipc_resp_type_t);
    }
    
    overlay_t* overlay = apps->prts->overlay;

    // 先终止overlay上的其他操作。
    overlay_abort(overlay);
    
    // 分配并填充 oltr_params_t
    oltr_params_t* params = (oltr_params_t*)malloc(sizeof(oltr_params_t));
    if(params == NULL){
        log_error("handle_overlay_schedule_transition_video: malloc failed for params");
        resp->type = IPC_RESP_ERROR_NOMEM;
        return sizeof(ipc_resp_type_t);
    }
    
    params->duration = req->overlay_schedule_transition_video.duration;
    params->type = req->overlay_schedule_transition_video.type;
    strncpy(params->image_path, req->overlay_schedule_transition_video.image_path, sizeof(params->image_path));
    params->image_path[sizeof(params->image_path) - 1] = '\0';
    params->background_color = req->overlay_schedule_transition_video.background_color;
    params->image_w = 0;
    params->image_h = 0;
    params->image_addr = NULL;
    // IPC 路径不带 epconfig，图片视为当前分辨率基准，不放大
    params->src_upscale = 1;
    params->src_downscale = 1;
    
    // 加载图片
    overlay_transition_load_image(params);
    
    // 分配 callback 结构体
    oltr_callback_t* callback = (oltr_callback_t*)malloc(sizeof(oltr_callback_t));
    if(callback == NULL){
        log_error("handle_overlay_schedule_transition_video: malloc failed for callback");
        overlay_transition_free_image(params);
        free(params);
        resp->type = IPC_RESP_ERROR_NOMEM;
        return sizeof(ipc_resp_type_t);
    }
    
    // 分配用于 middle_cb 的 userdata（视频路径）
    overlay_video_userdata_t* middle_userdata = (overlay_video_userdata_t*)malloc(sizeof(overlay_video_userdata_t));
    if(middle_userdata == NULL){
        log_error("handle_overlay_schedule_transition_video: malloc failed for middle_userdata");
        overlay_transition_free_image(params);
        free(params);
        free(callback);
        resp->type = IPC_RESP_ERROR_NOMEM;
        return sizeof(ipc_resp_type_t);
    }
    strncpy(middle_userdata->video_path, req->overlay_schedule_transition_video.video_path, sizeof(middle_userdata->video_path));
    middle_userdata->video_path[sizeof(middle_userdata->video_path) - 1] = '\0';
    
    // 分配用于 end_cb 的 userdata
    overlay_params_userdata_t* end_userdata = (overlay_params_userdata_t*)malloc(sizeof(overlay_params_userdata_t));
    if(end_userdata == NULL){
        log_error("handle_overlay_schedule_transition_video: malloc failed for end_userdata");
        overlay_transition_free_image(params);
        free(params);
        free(callback);
        free(middle_userdata);
        resp->type = IPC_RESP_ERROR_NOMEM;
        return sizeof(ipc_resp_type_t);
    }
    end_userdata->params = params;
    end_userdata->middle_userdata = middle_userdata;  // 保存 middle_userdata，在 end_cb 中释放
    
    // 设置 callback
    callback->middle_cb = overlay_transition_middle_cb_video;  // 在过渡中间切换视频
    callback->middle_cb_userdata = middle_userdata;
    callback->end_cb = overlay_transition_end_cb_free_image;  // 在过渡结束时释放图片
    callback->end_cb_userdata = end_userdata;
    callback->on_heap = true;
    callback->end_cb_userdata_on_heap = false;  // end_cb 自己处理释放，cleanup 不需要

    // 根据类型调用对应的过渡函数
    switch(params->type){
        case TRANSITION_TYPE_FADE:
            overlay_transition_fade(overlay, callback, params);
            break;
        case TRANSITION_TYPE_MOVE:
            overlay_transition_move(overlay, callback, params);
            break;
        case TRANSITION_TYPE_SWIPE:
            overlay_transition_swipe(overlay, callback, params);
            break;
        default:
            log_error("handle_overlay_schedule_transition_video: invalid transition type: %d", params->type);
            overlay_transition_free_image(params);
            free(params);
            free(callback);
            free(middle_userdata);
            free(end_userdata);
            resp->type = IPC_RESP_ERROR_INVALID_REQUEST;
            return sizeof(ipc_resp_type_t);
    }
    
    resp->type = IPC_RESP_OK;
    return calculate_ipc_resp_size_by_req(req->type);
}

// =========================================
// UIX 子模块 处理方法（外部交互会话，轮询式）
// =========================================
// handler 只登记会话 + 通知 LVGL 线程弹屏，立即返回；结果靠 SESSION_POLL 取。

static int uix_post_helper(ui_ipc_helper_req_type_t type, ipc_resp_t *resp, int ok_len){
    ui_ipc_helper_req_t* helper_req = (ui_ipc_helper_req_t*)malloc(sizeof(ui_ipc_helper_req_t));
    if(helper_req == NULL){
        log_error("uix_post_helper: malloc failed");
        resp->type = IPC_RESP_ERROR_NOMEM;
        return sizeof(ipc_resp_type_t);
    }
    helper_req->type = type;
    helper_req->on_heap = true;
    ui_ipc_helper_request(helper_req);
    resp->type = IPC_RESP_OK;
    return ok_len;
}

inline static int handle_uix_confirm_start(ipc_req_t *req, ipc_resp_t *resp){
    uint32_t id = uix_session_confirm_start(&req->uix_confirm_start);
    if(id == 0){
        resp->type = IPC_RESP_ERROR_STATE_CONFLICT;
        return sizeof(ipc_resp_type_t);
    }
    resp->uix_session_start.session_id = id;
    return uix_post_helper(UI_IPC_HELPER_REQ_TYPE_UIX_SHOW, resp,
                           calculate_ipc_resp_size_by_req(req->type));
}

inline static int handle_uix_usb_select_start(ipc_req_t *req, ipc_resp_t *resp){
    uint32_t id = uix_session_usb_select_start(&req->uix_usb_select_start);
    if(id == 0){
        resp->type = IPC_RESP_ERROR_STATE_CONFLICT;
        return sizeof(ipc_resp_type_t);
    }
    resp->uix_session_start.session_id = id;
    return uix_post_helper(UI_IPC_HELPER_REQ_TYPE_UIX_SHOW, resp,
                           calculate_ipc_resp_size_by_req(req->type));
}

inline static int handle_uix_session_poll(ipc_req_t *req, ipc_resp_t *resp){
    uint32_t state = UIX_NOT_FOUND, choice = 0;
    uix_session_poll(req->uix_session.session_id, &state, &choice);
    resp->uix_session_poll.state = state;
    resp->uix_session_poll.choice = choice;
    resp->type = IPC_RESP_OK;
    return calculate_ipc_resp_size_by_req(req->type);
}

inline static int handle_uix_session_cancel(ipc_req_t *req, ipc_resp_t *resp){
    if(uix_session_cancel(req->uix_session.session_id)){
        // 撤回屏上的交互界面
        return uix_post_helper(UI_IPC_HELPER_REQ_TYPE_UIX_DISMISS, resp,
                               calculate_ipc_resp_size_by_req(req->type));
    }
    resp->type = IPC_RESP_OK;
    return calculate_ipc_resp_size_by_req(req->type);
}

// =========================================
// 全局请求 处理方法
// =========================================
extern int g_exitcode;
extern int g_running;
inline static int handle_app_exit(ipc_req_t *req, ipc_resp_t *resp){
    g_exitcode = req->app_exit.exit_code;
    g_running = 0;
    resp->type = IPC_RESP_OK;
    return calculate_ipc_resp_size_by_req(req->type);
}

static int handle_spine_status(ipc_resp_t *resp)
{
    overlay_spine_status_t status;
    overlay_spine_status(&status);
    ipc_resp_spine_status_data_t *out = &resp->spine_status;
    memset(out, 0, sizeof(*out));
    out->active = status.active;
    out->interactive = status.interactive;
    out->pending = status.pending;
    memcpy(out->animation, status.animation, sizeof(out->animation));
    out->animation[sizeof(out->animation) - 1] = '\0';
    out->time = status.time;
    out->duration = status.duration;
    out->transitions_low = (uint32_t)status.transitions;
    out->transitions_high = (uint32_t)(status.transitions >> 32);
    out->interactions_low = (uint32_t)status.interactions;
    out->interactions_high = (uint32_t)(status.interactions >> 32);
    resp->type = IPC_RESP_OK;
    return calculate_ipc_resp_size_by_req(IPC_REQ_SPINE_STATUS);
}

int apps_ipc_handler(apps_t *apps, uint8_t* rxbuf, size_t rxlen,uint8_t* txbuf, size_t txcap){
    ipc_req_t *req = (ipc_req_t *)rxbuf;
    ipc_resp_t *resp = (ipc_resp_t *)txbuf;
    size_t rx_expected_len = calculate_ipc_req_size(req->type);
    if (rxlen != rx_expected_len) {
        resp->type = IPC_RESP_ERROR_LENGTH_MISMATCH;
        return sizeof(ipc_resp_type_t);
    }

    switch(req->type){
        case IPC_REQ_UI_WARNING:
            return handle_ui_warning(req, resp);
        case IPC_REQ_UI_GET_CURRENT_SCREEN:
            return handle_ui_get_current_screen(req, resp);
        case IPC_REQ_UI_SET_CURRENT_SCREEN:
            return handle_ui_set_current_screen(req, resp);
        case IPC_REQ_UI_FORCE_DISPIMG:
            return handle_ui_force_dispimg(req, resp);
        case IPC_REQ_PRTS_GET_STATUS:
            return handle_prts_get_status(apps, req, resp);
        case IPC_REQ_PRTS_SET_OPERATOR:
            return handle_prts_set_operator(apps, req, resp);
        case IPC_REQ_PRTS_GET_OPERATOR_INFO:
            return handle_prts_get_operator_info(apps, req, resp);
        case IPC_REQ_PRTS_SET_BLOCKED_AUTO_SWITCH:
            return handle_prts_set_blocked_auto_switch(apps, req, resp);
        case IPC_REQ_PRTS_RELOAD_ASSETS:
            return handle_prts_reload_assets(apps, req, resp);
        case IPC_REQ_SETTINGS_GET:
            return handle_settings_get(req, resp);
#if !EPASS_PLATFORM_F1C
        case IPC_REQ_MENU_SETTINGS:
            return handle_menu_settings(req, resp);
#endif
        case IPC_REQ_SETTINGS_SET:
            return handle_settings_set(req, resp);
        case IPC_REQ_MEDIAPLAYER_GET_VIDEO_PATH:
            return handle_mediaplayer_get_video_path(req, resp);
        case IPC_REQ_MEDIAPLAYER_SET_VIDEO_PATH:
            return handle_mediaplayer_set_video_path(req, resp);
        case IPC_REQ_OVERLAY_SCHEDULE_TRANSITION:
            return handle_overlay_schedule_transition(apps, req, resp);
        case IPC_REQ_OVERLAY_SCHEDULE_TRANSITION_VIDEO:
            return handle_overlay_schedule_transition_video(apps, req, resp);
        case IPC_REQ_APP_EXIT:
            return handle_app_exit(req, resp);
        case IPC_REQ_APPS_RELOAD_LIST:
            return handle_apps_reload_list(apps, req, resp);
        case IPC_REQ_UIX_CONFIRM_START:
            return handle_uix_confirm_start(req, resp);
        case IPC_REQ_UIX_USB_SELECT_START:
            return handle_uix_usb_select_start(req, resp);
        case IPC_REQ_UIX_SESSION_POLL:
            return handle_uix_session_poll(req, resp);
        case IPC_REQ_UIX_SESSION_CANCEL:
            return handle_uix_session_cancel(req, resp);
        case IPC_REQ_SPINE_INTERACT:
            resp->type = overlay_spine_interact() ? IPC_RESP_OK : IPC_RESP_ERROR_STATE_CONFLICT;
            return sizeof(ipc_resp_type_t);
        case IPC_REQ_SPINE_STATUS:
            return handle_spine_status(resp);
        default:
            log_error("apps_ipc_handler: unknown request type: %d", req->type);
            resp->type = IPC_RESP_ERROR_UNKNOWN;
            return sizeof(ipc_resp_type_t);
    }
}
