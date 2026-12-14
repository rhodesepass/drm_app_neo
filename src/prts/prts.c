#include "prts/prts.h"
#include <dirent.h>
#include <overlay/opinfo.h>
#include <overlay/spine.h>
#include <overlay/overlay.h>
#include <overlay/transitions.h>
#include <prts/operators.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/time.h>
#include <ui_screens/ui_services.h>
#include <utils/timer.h>
#include <fcntl.h>
#include <errno.h>
#include <time.h>
#include "utils/log.h"
#include <unistd.h>
#include <stdlib.h>
#include "config.h"
#include "utils/settings.h"
#include "render/mediaplayer.h"
#include "utils/misc.h"
#include "utils/respath.h"
#include "utils/stb_image.h"
#include "ui/ipc_helper.h"

extern settings_t g_settings;


inline static bool should_switch_by_interval(prts_t* prts){
    uint64_t interval_us = 0;
    if(atomic_load(&prts->is_auto_switch_blocked) != 0){
        return false;
    }
    switch(g_settings.switch_interval){
        case sw_interval_t_SW_INTERVAL_1MIN:
            interval_us = 1 * 60 * 1000 * 1000;
            break;
        case sw_interval_t_SW_INTERVAL_3MIN:
            interval_us = 3 * 60 * 1000 * 1000;
            break;
        case sw_interval_t_SW_INTERVAL_5MIN:
            interval_us = 5 * 60 * 1000 * 1000;
            break;
        case sw_interval_t_SW_INTERVAL_10MIN:
            interval_us = 10 * 60 * 1000 * 1000;
            break;
        case sw_interval_t_SW_INTERVAL_30MIN:
            interval_us = 30 * 60 * 1000 * 1000;
            break;
        default:
            log_error("invalid switch interval: %d", g_settings.switch_interval);
            return false;
    }


    if(g_settings.switch_mode == sw_mode_t_SW_MODE_MANUAL){
        return false;
    }
    else{
        return get_now_us() - prts->last_switch_time > interval_us;
    }
}

inline static int get_switch_target_index(prts_t* prts){

    if(prts->operator_count == 1){
        return 0;
    }
    if(prts->operator_index < 0) return 0;

    int target_index = -1;


    if(g_settings.switch_mode == sw_mode_t_SW_MODE_SEQUENCE){
        return (prts->operator_index + 1) % prts->operator_count;
    }
    else if(g_settings.switch_mode == sw_mode_t_SW_MODE_RANDOM){
        do{
            target_index = rand() % prts->operator_count;
        }while(target_index == prts->operator_index);
        return target_index;
    }
    else{
        log_error("invalid switch mode: %d", g_settings.switch_mode);
        return prts->operator_index;
    }
}


extern mediaplayer_t g_mediaplayer;

static int play_operator_video(prts_operator_entry_t *entry, const prts_video_t *video)
{
    int rc = mediaplayer_play_video(&g_mediaplayer, video->path, true);
    if (!rc) return 0;
    log_error("play_video failed: %s (%d)", video->path, rc);
    entry->video_error = rc;
    return rc;
}

#if PRTS_INDEXED
static void remember_loop(prts_t *prts, const prts_operator_entry_t *entry)
{
    prts->playing_path[0] = '\0';
    if (stat(entry->loop_video.path, &prts->playing_file) == 0)
        safe_strcpy(prts->playing_path, sizeof(prts->playing_path), entry->loop_video.path);
}

static bool same_playing_loop(prts_t *prts, const prts_operator_entry_t *entry)
{
    struct stat now;
    const struct stat *old = &prts->playing_file;
    return !strcmp(prts->playing_path, entry->loop_video.path) &&
        mediaplayer_get_status(&g_mediaplayer) == MP_STATUS_PLAYING &&
        stat(entry->loop_video.path, &now) == 0 && old->st_dev == now.st_dev &&
        old->st_ino == now.st_ino && old->st_size == now.st_size && old->st_mtime == now.st_mtime
#ifndef _WIN32
        && old->st_mtim.tv_nsec == now.st_mtim.tv_nsec
#endif
        ;
}
#endif

typedef struct {
    prts_t* prts;
    prts_video_t* video;
    prts_operator_entry_t *operator;
    uint64_t video_started_us;
} schedule_video_and_transitions_end_cb_data_t;

static void set_video_cb(void* userdata,bool is_last){
    log_trace("set_video_cb");
    schedule_video_and_transitions_end_cb_data_t* data = userdata;
    mediaplayer_stop(&g_mediaplayer);
    if (!data->operator->video_error)
        play_operator_video(data->operator, data->video);
    data->video_started_us = get_mono_us();
}

// 前向定义
static void schedule_video_and_transitions(prts_t* prts, prts_video_t* video, oltr_params_t* transition, prts_operator_entry_t *operator);

static void show_opinfo(prts_t *prts, prts_operator_entry_t *entry){
    log_info("showing opinfo for operator %d (%s)", entry->index, entry->operator_name);
    overlay_opinfo_show(prts->overlay, &entry->opinfo_params);
    prts->state = PRTS_STATE_IDLE;
}

static void finish_transition(prts_t *prts, prts_state_t state, uint64_t deadline_us)
{
    pthread_mutex_lock(&prts->tick_lock);
    prts->stage_deadline_us = deadline_us;
    prts->state = state;
    pthread_cond_signal(&prts->tick_wake);
    pthread_mutex_unlock(&prts->tick_lock);
}

static void schedule_video_and_transitions_end_cb(void* userdata,bool is_last){
    log_trace("schedule_video_and_transitions_end_cb");
    schedule_video_and_transitions_end_cb_data_t* cb_data = (schedule_video_and_transitions_end_cb_data_t*)userdata;
    prts_t* prts = cb_data->prts;
    prts_operator_entry_t* target_operator = cb_data->operator;

    log_info("schedule_video_and_transitions_end_cb: processing for operator %d (%s)",
             target_operator->index, target_operator->operator_name);

    prts_state_t curr_state = prts->state;


    if(target_operator->video_error){
        finish_transition(prts, PRTS_STATE_IDLE, 0);
        return;
    }
    if(curr_state == PRTS_STATE_TRANSITION_IN){
        // 预读循环转场及前景图片的时间也计入已播放的入场时间。
        int64_t delay = (int64_t)target_operator->intro_video.duration
                      - target_operator->transition_loop.duration;
        finish_transition(prts, PRTS_STATE_INTRO,
                          cb_data->video_started_us + (delay > 0 ? (uint64_t)delay : 0));
        return;
    }
    else if(prts->state == PRTS_STATE_TRANSITION_LOOP){
#if PRTS_INDEXED
        remember_loop(prts, target_operator);
#endif
        if(atomic_exchange(&prts->startup_no_assets_warning_pending, false))
            ui_warning(UI_WARNING_NO_ASSETS);
        // 排期opinfo
        if(target_operator->opinfo_params.type != OPINFO_TYPE_NONE && g_settings.ctrl_word.no_overlay_block == 0){
            finish_transition(prts, PRTS_STATE_PRE_OPINFO,
                              get_mono_us() + target_operator->opinfo_params.appear_time);
            return;
        }
    }
    else{
        log_error("schedule_video_and_transitions_end_cb: invalid state: %d", curr_state);
    }

    finish_transition(prts, PRTS_STATE_IDLE, 0);
}

static void schedule_video_and_transitions(prts_t* prts, prts_video_t* video, oltr_params_t* transition, prts_operator_entry_t *operator){
    oltr_callback_t* callback = malloc(sizeof(oltr_callback_t));

    log_trace("schedule_video_and_transitions: video: %s, transition: %d, target_operator: %d",
              video->path, transition->type, operator->index);

    // 创建 end_cb 的数据结构，包含目标干员索引
    schedule_video_and_transitions_end_cb_data_t* end_cb_data = malloc(sizeof(schedule_video_and_transitions_end_cb_data_t));
    if(!callback || !end_cb_data){
        log_error("schedule_video_and_transitions: malloc failed for end_cb_data");
        prts->state = PRTS_STATE_IDLE;
        free(end_cb_data);
        free(callback);
        return;
    }
    end_cb_data->prts = prts;
    end_cb_data->video = video;
    end_cb_data->video_started_us = 0;
    end_cb_data->operator = operator;

    callback->middle_cb_userdata = end_cb_data;
    callback->end_cb = schedule_video_and_transitions_end_cb;
    callback->end_cb_userdata = end_cb_data;
    callback->on_heap = true;
    callback->end_cb_userdata_on_heap = true;  // 标记 end_cb_userdata 需要释放

    callback->middle_cb = set_video_cb;
    switch(transition->type){
        case TRANSITION_TYPE_FADE:
            overlay_transition_fade(prts->overlay, callback, transition);
            return;
        case TRANSITION_TYPE_MOVE:
            overlay_transition_move(prts->overlay, callback, transition);
            return;
        case TRANSITION_TYPE_SWIPE:
            overlay_transition_swipe(prts->overlay, callback, transition);
            return;
        case TRANSITION_TYPE_NONE:
            break;
        default:
            log_error("invalid transition type: %d", transition->type);
            break;
    }
    set_video_cb(end_cb_data, true);
    schedule_video_and_transitions_end_cb(end_cb_data, true);
    free(end_cb_data);
    free(callback);
}


typedef struct {
    prts_t* prts;
    prts_operator_entry_t *operator;
} switch_operator_secound_stage_data_t;

static void switch_operator_secound_stage(void* userdata,bool is_last){
    switch_operator_secound_stage_data_t* data = (switch_operator_secound_stage_data_t*)userdata;
    prts_t* prts = data->prts;
    prts_operator_entry_t *target_operator = data->operator;
    free(data);
    overlay_opinfo_finish_exit(prts->overlay);
    size_t overlay_area = 0;
    const oltr_params_t *images[] = { &target_operator->transition_in, &target_operator->transition_loop };
    for(size_t i = 0; i < sizeof(images) / sizeof(images[0]); ++i){
        if(images[i]->image_addr)
            overlay_area += (size_t)images[i]->image_w * images[i]->image_h;
    }
    unsigned int budget = (overlay_area >= VDEC_CAPTURE_LARGE_AREA ||
                           target_operator->opinfo_params.type == OPINFO_TYPE_SPINE)
                        ? VDEC_CAPTURE_NV12_BUDGET_OVERLAY_D1S : 0;
    atomic_store(&g_mediaplayer.capture_nv12_budget, budget);
    pthread_mutex_lock(&prts->catalog_lock);
    prts->last_switch_time = get_now_us();
    prts->operator_index = target_operator->index;
    pthread_mutex_unlock(&prts->catalog_lock);

    // 第一步。 存在intro video，且闭锁入场动画软压板没投
    // 则做全量 transition_in -> intro video -> transition_loop -> loop video
    if(prts->state == PRTS_STATE_TRANSITION_IN){
        schedule_video_and_transitions(prts,
            &target_operator->intro_video,
            &target_operator->transition_in,
            target_operator
        );
    }
    // 不存在 intro video，则做 transition_in -> loop video
    // 我格式没设计好，所以明明使用的是transition_in 却进入了LOOP状态
    // 这个LOOP状态用于在回调中推进状态机。
    else{
        schedule_video_and_transitions(prts,
            &target_operator->loop_video,
            &target_operator->transition_in,
            target_operator
        );
    }

}

static bool switch_operator(prts_t* prts,int target_index){
    if(target_index < 0 || target_index >= prts->operator_count)
        return false;
    prts_operator_entry_t* target_operator = prts->operators[target_index];
    int current_index = prts->operator_index;
    prts_operator_entry_t* curr_operator = current_index >= 0 ? prts->operators[current_index] : NULL;
    bool use_intro = target_operator->intro_video.enabled && !g_settings.ctrl_word.no_intro_block;
    prts_state_t idle = PRTS_STATE_IDLE;
    if(!atomic_compare_exchange_strong(&prts->state, &idle,
            use_intro ? PRTS_STATE_TRANSITION_IN : PRTS_STATE_TRANSITION_LOOP)){
        log_error("switch_operator: prts is not idle?? curr_state: %d", prts->state);
        return false;
    }

    log_info("switching operator from %s to %s", curr_operator ? curr_operator->operator_name : "(none)",
             target_operator->operator_name);
    bool first = !prts->has_switched;
    uint64_t video_started_us = 0;
    if(first){
        // 解码池和后续转场共用内存；读图头即可确定预算，像素解码留到视频之后。
        bool reserve_overlay = target_operator->opinfo_params.type == OPINFO_TYPE_SPINE;
        const oltr_params_t *loop = &target_operator->transition_loop;
        int w, h;
        if(use_intro && loop->image_path[0] && stbi_info(loop->image_path, &w, &h, NULL)){
            int64_t scaled_w = (int64_t)w * loop->src_upscale / loop->src_downscale;
            int64_t scaled_h = (int64_t)h * loop->src_upscale / loop->src_downscale;
            reserve_overlay |= scaled_w * scaled_h >= VDEC_CAPTURE_LARGE_AREA;
        }
        atomic_store(&g_mediaplayer.capture_nv12_budget,
                     reserve_overlay ? VDEC_CAPTURE_NV12_BUDGET_OVERLAY_D1S : 0);
        const prts_video_t *video = use_intro ? &target_operator->intro_video : &target_operator->loop_video;
        if(play_operator_video(target_operator, video) != 0){
            prts->state = PRTS_STATE_IDLE;
            return false;
        }
        video_started_us = get_mono_us();
        prts->last_switch_time = get_now_us();
        prts->operator_index = target_index;
        prts->has_switched = true;
    } else {
        if(!overlay_opinfo_start_exit(prts->overlay)) overlay_abort(prts->overlay);
        if(curr_operator) overlay_opinfo_free_image(&curr_operator->opinfo_params);
        if(curr_operator && curr_operator != target_operator){
            overlay_transition_free_image(&curr_operator->transition_in);
            overlay_transition_free_image(&curr_operator->transition_loop);
        }
    }

    uint64_t earliest_start = get_us() + UI_LAYER_ANIMATION_DURATION;
    if(!first && !target_operator->transition_in.image_addr)
        overlay_transition_load_image(&target_operator->transition_in);
    if(use_intro){
        if(!target_operator->transition_loop.image_addr)
            overlay_transition_load_image(&target_operator->transition_loop);
    } else {
        overlay_transition_free_image(&target_operator->transition_loop);
    }
    overlay_opinfo_load_image(&target_operator->opinfo_params);

    if(first){
        schedule_video_and_transitions_end_cb_data_t started = {
            .prts = prts, .operator = target_operator, .video_started_us = video_started_us,
        };
        schedule_video_and_transitions_end_cb(&started, true);
        return true;
    }

    switch_operator_secound_stage_data_t *data = malloc(sizeof(*data));
    if(!data){
        prts->state = PRTS_STATE_IDLE;
        log_error("switch_operator: allocating transition failed");
        return false;
    }
    *data = (switch_operator_secound_stage_data_t){prts, target_operator};
    // 图可读且前一次退场已结束才允许定时器进入绘制。
    uint64_t now = get_us();
    prts_timer_handle_t timer;
    if(prts_timer_create(&timer, earliest_start > now ? earliest_start - now : 1,
                         0, 1, switch_operator_secound_stage, data)){
        free(data);
        prts->state = PRTS_STATE_IDLE;
        log_error("switch_operator: starting transition timer failed");
        return false;
    }
    return true;
}


static void order_save_locked(prts_t* prts){
    FILE *f = fopen(PRTS_ORDER_FILE, "w");
    if(!f){
        log_error("failed to open order file for write: %s", PRTS_ORDER_FILE);
        return;
    }
    char buf[37];
    for(int i = 0; i < prts->operator_count; i++){
        uuid_format(&prts->operators[i]->uuid, buf);
        fprintf(f, "%s\n", buf);
    }
    fclose(f);
    log_info("operator order saved (%d entries)", prts->operator_count);
}

void prts_order_save(prts_t* prts){
    pthread_mutex_lock(&prts->catalog_lock);
    order_save_locked(prts);
    pthread_mutex_unlock(&prts->catalog_lock);
}

static bool read_order_uuid(FILE *f, uuid_t *uuid){
    char line[64];
    while(f && fgets(line, sizeof(line), f)){
        line[strcspn(line, "\r\n")] = '\0';
        if(uuid_parse(line, uuid) == 0) return true;
    }
    return false;
}

// 按 PRTS_ORDER_FILE 的 UUID 清单重排 operators[]。清单里没有的干员(新增)排到末尾，
// 清单里有但已不存在的 UUID 自然被丢弃。用 placed[] 保证重复 UUID 也各只消费一个条目。
// 调用点在 operator_count 定稿之后、uuid 找回选中之前。
static void prts_order_apply(prts_t* prts, FILE *f){
    if(!f){
        return; // 无清单，保持 dirent 顺序
    }

    int n = prts->operator_count;
    rewind(f);
    prts_operator_entry_t *ordered[PRTS_OPERATORS_MAX];
    bool placed[PRTS_OPERATORS_MAX] = {false};
    int m = 0;
    bool stale = false;
    uuid_t u;
    while(read_order_uuid(f, &u)){
        int before = m;
        for(int i = 0; i < n; i++){
            if(!placed[i] && uuid_compare(&u, &prts->operators[i]->uuid)){
                ordered[m++] = prts->operators[i];
                placed[i] = true;
                break;
            }
        }
        if(m == before) stale = true;
    }
    fclose(f);

    if(m < n) stale = true;
    for(int i = 0; i < n && m < n; i++){
        if(!placed[i]) ordered[m++] = prts->operators[i];
    }
    for(int i = 0; i < n; i++){
        prts->operators[i] = ordered[i];
        ordered[i]->index = i;
    }

    // 回写：把清单里已死的 UUID 落盘剔除，重复也收敛到当前实际条目
    if(stale) order_save_locked(prts);
}

// 把 from 处的干员移动到 to 处(列表拖动)。仅改内存，不落盘(逐格移动，落盘留到排序退出)。
bool prts_move_operator(prts_t* prts, int from, int to, const uuid_t *expected, bool sd){
    pthread_mutex_lock(&prts->catalog_lock);
    if (from < 0 || from >= prts->operator_count || to < 0 ||
        to >= prts->operator_count || from == to ||
        !uuid_compare(expected, &prts->operators[from]->uuid) ||
        sd != (prts->operators[from]->source == PRTS_SOURCE_SD)) {
        pthread_mutex_unlock(&prts->catalog_lock);
        return false;
    }

    atomic_store(&prts->is_auto_switch_blocked, 1);

    prts_operator_entry_t *moved = prts->operators[from];
    if(from < to){
        memmove(&prts->operators[from], &prts->operators[from+1],
                (size_t)(to - from) * sizeof(moved));
    } else {
        memmove(&prts->operators[to+1], &prts->operators[to],
                (size_t)(from - to) * sizeof(moved));
    }
    prts->operators[to] = moved;

    int lo = from < to ? from : to;
    int hi = from < to ? to : from;
    for(int i = lo; i <= hi; i++) prts->operators[i]->index = i;

    // operator_index 跟随原来那个正在播放的干员一起搬
    if(prts->operator_index == from){
        prts->operator_index = to;
    } else if(from < to){
        if(prts->operator_index > from && prts->operator_index <= to) prts->operator_index--;
    } else {
        if(prts->operator_index >= to && prts->operator_index < from) prts->operator_index++;
    }

    atomic_store(&prts->is_auto_switch_blocked, 0);
    pthread_mutex_unlock(&prts->catalog_lock);
    return true;
}

static void free_operator(prts_operator_entry_t *entry)
{
    overlay_transition_free_image(&entry->transition_in);
    overlay_transition_free_image(&entry->transition_loop);
    prts_operator_entry_free(entry);
    free(entry);
}

static void free_catalog_entries(prts_t *prts){
    for(int i = 0; i < prts->operator_count; i++){
        free_operator(prts->operators[i]);
        prts->operators[i] = NULL;
    }
}

static bool video_rejected(int error)
{
    return error == MP_PLAY_ERROR || error == MP_PLAY_LIMIT || error == MP_PLAY_UNSUPPORTED;
}

static void remove_rejected_operator(prts_t *prts, int index)
{
    prts_operator_entry_t *entry = prts->operators[index];
    log_warn("prts: skipping operator %s (%d)", entry->operator_name, entry->video_error);
    ui_warning_operator_skipped(entry->operator_name, entry->video_error);
    if (prts->operator_index == index) {
        overlay_abort(prts->overlay);
        prts->operator_index = -1;
        prts->has_switched = false;
    } else if (prts->operator_index > index) {
        prts->operator_index--;
    }
    int count = prts->operator_count - 1;
    memmove(&prts->operators[index], &prts->operators[index + 1],
            (size_t)(count - index) * sizeof(prts->operators[0]));
    for (int i = index; i < count; i++) prts->operators[i]->index = i;
    prts->operators[count] = NULL;
    prts->operator_count = count;
    free_operator(entry);
}

static void refresh_operator_list(bool rescan_dispimg)
{
    ui_ipc_helper_req_t *req = malloc(sizeof(*req));
    if (!req) return;
    *req = (ui_ipc_helper_req_t){
        .type = rescan_dispimg ? UI_IPC_HELPER_REQ_TYPE_REFRESH_OPLIST : UI_IPC_HELPER_REQ_TYPE_REBUILD_OPLIST,
        .on_heap = true,
    };
    ui_ipc_helper_request(req);
}

typedef struct {
    bool ordered;
    uuid_t first_uuid;
    prts_operator_entry_t *failed_preference;
    prts_operator_entry_t *playing;
} startup_selection_t;

static void start_first_match(prts_t *prts, prts_operator_entry_t *entry, void *userdata){
    startup_selection_t *selection = userdata;
    if(selection->playing || selection->failed_preference ||
       (selection->ordered && !uuid_compare(&selection->first_uuid, &entry->uuid)))
        return;
    if(switch_operator(prts, entry->index))
        selection->playing = entry;
    else if(selection->ordered)
        selection->failed_preference = entry;
    else if (!video_rejected(entry->video_error)) {
        int error = atomic_exchange(&entry->video_error, 0);
        if (error && error != MP_PLAY_BUSY) ui_warning_playback(error);
    }
}

static bool load_fallback(prts_t *prts){
    prts_operator_entry_t *entry = calloc(1, sizeof(*entry));
    if(!entry) return false;
#if PRTS_INDEXED
    int result = prts_load_builtin_operator(prts, entry);
#else
    int result = prts_operator_try_load(prts, entry, (char *)respath(PRTS_FALLBACK_ASSET_SUBDIR),
                                        PRTS_SOURCE_NAND, 0);
#endif
    if(result != 0){
        prts_operator_entry_free(entry);
        free(entry);
        return false;
    }
    prts->operators[0] = entry;
    prts->operator_count = 1;
    prts->using_fallback = true;
    return true;
}

static bool switch_to_playable(prts_t *prts, int index, bool startup,
                               prts_operator_entry_t *failed_preference)
{
    while (prts->operator_count) {
        if (index >= prts->operator_count) {
            if (startup) break;
            index = 0;
        }
        prts_operator_entry_t *entry = prts->operators[index];
        if (entry != failed_preference && switch_operator(prts, index)) return true;
        int error = atomic_exchange(&entry->video_error, 0);
        if (video_rejected(error)) {
            entry->video_error = error;
            remove_rejected_operator(prts, index);
        } else {
            if (error && error != MP_PLAY_BUSY) ui_warning_playback(error);
            if (!startup) {
                if (error == MP_PLAY_SOURCE_LOST) prts->suspended = 1;
                break;
            }
            index++;
        }
    }
    return false;
}

static void play_next_operator(prts_t *prts, int index)
{
    if (!switch_to_playable(prts, index, false, NULL) && !prts->operator_count &&
        !prts->using_fallback && load_fallback(prts))
        switch_to_playable(prts, 0, false, NULL);
}

static void prts_reload_assets(prts_t* prts,bool is_first_load) {

    uuid_t operator_uuid_before;
    bool warn_no_assets = false;
#if PRTS_INDEXED
    cJSON *index = prts_index_read(PRTS_INDEX_DIR "/catalog.json");
    if (!index) {
        log_warn("operator index unavailable: %s/catalog.json", PRTS_INDEX_DIR);
        if (!is_first_load) return;
    }
#endif

    atomic_store(&prts->is_auto_switch_blocked,1);
    pthread_mutex_lock(&prts->catalog_lock);

    atomic_store(&prts->startup_no_assets_warning_pending, false);
    bool had_operator = prts->operator_index >= 0 && prts->operator_index < prts->operator_count;
    if(!is_first_load && had_operator){
        operator_uuid_before = prts->operators[prts->operator_index]->uuid;
        // entry 即将释放/重建，先停掉可能还持着旧 opinfo_params 指针的 overlay worker，
        // 否则下面的 free 就是 UAF
        overlay_abort(prts->overlay);
    }

    prts->parse_log_f = fopen(PRTS_OPERATOR_PARSE_LOG, "w");
    if(prts->parse_log_f == NULL){
        log_error("failed to open parse log file: %s", PRTS_OPERATOR_PARSE_LOG);
    }

    // 释放旧 entry 的堆资源（opinfo 元素列表与其中已加载的图片）
    free_catalog_entries(prts);
    prts->operator_count = 0;
    prts->operator_index = -1;
    prts->using_fallback = false;

    FILE *order = fopen(PRTS_ORDER_FILE, "r");
    startup_selection_t selection = {0};
    selection.ordered = is_first_load && read_order_uuid(order, &selection.first_uuid);
    prts_operator_found_cb found = is_first_load ? start_first_match : NULL;
#if PRTS_INDEXED
    int errcnt = index ? prts_operators_from_index(prts, index, found, &selection) : 0;
    cJSON_Delete(index);
#else
    int errcnt = prts_operator_scan_assets(prts, PRTS_ASSET_DIR, PRTS_SOURCE_NAND, found, &selection);

    // SD 热插拔:不依赖启动快照 use_sd,无条件也扫 SD 素材目录。
    // 目录打不开(SD 未插/已拔)时 prts_operator_scan_assets 返回 0,是安全的空操作。
    log_info("==> PRTS will scan SD assets directory: %s", PRTS_ASSET_DIR_SD);
    errcnt += prts_operator_scan_assets(prts, PRTS_ASSET_DIR_SD, PRTS_SOURCE_SD, found, &selection);
#endif

    if(is_first_load){
        log_info("startup catalog scanned: %d valid manifests, %d errors", prts->operator_count, errcnt);
#ifndef EPASS_PC_TARGET
        int fd = open("/dev/kmsg", O_WRONLY | O_CLOEXEC | O_NONBLOCK);
        if(fd >= 0){
            char marker[96];
            int len = snprintf(marker, sizeof(marker), "<7>epass_app_timing: catalog scanned valid=%d errors=%d\n",
                               prts->operator_count, errcnt);
            if(len > 0 && (size_t)len < sizeof(marker)) (void)write(fd, marker, (size_t)len);
            close(fd);
        }
#endif
    }
    if(errcnt != 0){
        log_warn("failed to load assets, error count: %d", errcnt);
    }

    if(prts->operator_count) prts_order_apply(prts, order);
    else if(order) fclose(order);
    if(is_first_load){
        if (selection.playing) prts->operator_index = selection.playing->index;
        for (int i = 0; i < prts->operator_count;) {
            prts_operator_entry_t *entry = prts->operators[i];
            if (video_rejected(entry->video_error)) {
                if (entry == selection.failed_preference) selection.failed_preference = NULL;
                remove_rejected_operator(prts, i);
            } else {
                i++;
            }
        }
        if(!selection.playing){
            switch_to_playable(prts, 0, true, selection.failed_preference);
        }
    }
    if(!prts->operator_count || (is_first_load && !prts->has_switched)){
        log_warn("no playable operator, using fallback");
        free_catalog_entries(prts);
        prts->operator_count = 0;
        prts->operator_index = -1;
        if(load_fallback(prts) && is_first_load){
            bool intro = prts->operators[0]->intro_video.enabled && !g_settings.ctrl_word.no_intro_block;
            atomic_store(&prts->startup_no_assets_warning_pending, intro);
            warn_no_assets = !switch_to_playable(prts, 0, true, NULL) || !intro;
        } else {
            warn_no_assets = true;
        }
    }
    if(prts->parse_log_f) fclose(prts->parse_log_f);
    prts->parse_log_f = NULL;

#ifndef APP_RELEASE
    for(int i = 0; i < prts->operator_count; i++){
        log_debug("========================");
        log_debug("operator[%d]:", i);
        prts_operator_log_entry(prts->operators[i]);
    }
#endif // APP_RELEASE

    if(!is_first_load){
        int i;
        for(i = 0; i < prts->operator_count; i++){
            if(had_operator && uuid_compare(&operator_uuid_before, &prts->operators[i]->uuid)){
                prts->operator_index = i;
                break;
            }
        }

        if(i == prts->operator_count
#if PRTS_INDEXED
           || !same_playing_loop(prts, prts->operators[i])
#endif
        ){
            mediaplayer_stop(&g_mediaplayer);
            prts->has_switched = false;
            play_next_operator(prts, i == prts->operator_count ? 0 : i);
        }
#if PRTS_INDEXED
        else {
            prts_operator_entry_t *entry = prts->operators[i];
            if (entry->opinfo_params.type != OPINFO_TYPE_NONE && !g_settings.ctrl_word.no_overlay_block) {
                overlay_opinfo_load_image(&entry->opinfo_params);
                show_opinfo(prts, entry);
            }
        }
#endif

    }

    atomic_store(&prts->is_auto_switch_blocked,0);
    pthread_mutex_unlock(&prts->catalog_lock);
    if(errcnt) ui_warning(UI_WARNING_ASSET_ERROR);
    if(warn_no_assets) ui_warning(UI_WARNING_NO_ASSETS);
    if(!is_first_load) refresh_operator_list(true);

}

static void record_decode_error(prts_t *prts, const char *path, int error)
{
    if (*path && video_rejected(error)) {
        for (int i = 0; i < prts->operator_count; i++) {
            prts_operator_entry_t *entry = prts->operators[i];
            if (!strcmp(entry->loop_video.path, path) || !strcmp(entry->intro_video.path, path)) {
                entry->video_error = error;
                return;
            }
        }
    }
    ui_warning_playback(error);
}

static bool skip_rejected_operators(prts_t *prts)
{
    int next = -1;
    bool removed = false;
    for (int i = 0; i < prts->operator_count;) {
        if (!video_rejected(prts->operators[i]->video_error)) {
            i++;
            continue;
        }
        if (i == prts->operator_index) next = i;
        remove_rejected_operator(prts, i);
        removed = true;
    }
    if (!removed) return false;
    atomic_store(&prts->requested_index, -1);
    if (next >= 0) {
        prts->state = PRTS_STATE_IDLE;
        if (!prts->suspended) play_next_operator(prts, next);
    }
    return true;
}

static void prts_tick(prts_t *prts){
#if PRTS_INDEXED
    if (prts_index_watch_changed(&prts->index_watch, PRTS_INDEX_DIR))
        atomic_store(&prts->reload_requested, true);
#endif
    char failed_path[sizeof(g_mediaplayer.input_path)];
    int play_error = mediaplayer_reap_decode_error(&g_mediaplayer, failed_path, sizeof(failed_path));
    settings_lock(&g_settings);
    pthread_mutex_lock(&prts->catalog_lock);
    if (play_error) record_decode_error(prts, failed_path, play_error);
    pthread_mutex_lock(&prts->tick_lock);
    prts_state_t state = prts->state;
    uint64_t deadline = prts->stage_deadline_us;
    pthread_mutex_unlock(&prts->tick_lock);
    bool transitioning = state == PRTS_STATE_TRANSITION_IN || state == PRTS_STATE_TRANSITION_LOOP;
    if (!transitioning && skip_rejected_operators(prts)) {
        pthread_mutex_unlock(&prts->catalog_lock);
        settings_unlock(&g_settings);
        refresh_operator_list(false);
        return;
    }

    int current = prts->operator_index;
    prts_operator_entry_t *entry = current >= 0 ? prts->operators[current] : NULL;
    if (!transitioning && !prts->suspended &&
        ((entry && entry->video_error == MP_PLAY_SOURCE_LOST) || mediaplayer_source_lost(&g_mediaplayer))) {
        if (entry) entry->video_error = 0;
        log_warn("prts: media source lost, suspend until asset reload");
        mediaplayer_stop(&g_mediaplayer);
        prts->suspended = 1;
        ui_warning_playback(MP_PLAY_SOURCE_LOST);
    }
    if (!transitioning && entry) {
        int error = atomic_exchange(&entry->video_error, 0);
        if (error && error != MP_PLAY_BUSY && error != MP_PLAY_SOURCE_LOST) ui_warning_playback(error);
    }
    if (state == PRTS_STATE_INTRO || state == PRTS_STATE_PRE_OPINFO) {
        if (prts->suspended || !entry) {
            prts->state = PRTS_STATE_IDLE;
        } else if (get_mono_us() >= deadline) {
            if (state == PRTS_STATE_INTRO) {
                prts->state = PRTS_STATE_TRANSITION_LOOP;
                schedule_video_and_transitions(prts, &entry->loop_video, &entry->transition_loop, entry);
            } else {
                show_opinfo(prts, entry);
            }
        }
        pthread_mutex_unlock(&prts->catalog_lock);
        settings_unlock(&g_settings);
        return;
    }

    if (atomic_load(&prts->reload_requested) && !atomic_load(&prts->reload_suppressed)) {
        pthread_mutex_unlock(&prts->catalog_lock);
        settings_unlock(&g_settings);
        if (state != PRTS_STATE_IDLE) return;
        if(atomic_exchange(&prts->reload_requested, false)){
            bool was_suspended = atomic_exchange(&prts->suspended, 0);
            mediaplayer_release(&g_mediaplayer);
            prts_reload_assets(prts, false);
            pthread_mutex_lock(&prts->catalog_lock);
            if(was_suspended && prts->state == PRTS_STATE_IDLE &&
               mediaplayer_get_status(&g_mediaplayer) == MP_STATUS_STOPPED)
                switch_operator(prts, prts->operator_index);
            pthread_mutex_unlock(&prts->catalog_lock);
        }
        return;
    }
    int target_operator_index = atomic_exchange(&prts->requested_index, -1);
    if(atomic_load(&prts->suspended) || !prts->operator_count) {
        pthread_mutex_unlock(&prts->catalog_lock);
        settings_unlock(&g_settings);
        return;
    }

    bool interval_sw = should_switch_by_interval(prts);
    // 应当发生干员切换
    if(target_operator_index != -1 || interval_sw){
        // 如果PRTS正在处理干员切换，则告警
        if(state != PRTS_STATE_IDLE){
            pthread_mutex_unlock(&prts->catalog_lock);
            settings_unlock(&g_settings);
            ui_warning(UI_WARNING_PRTS_CONFLICT);
            log_warn("prts is busy, skip switch");
            return;
        }
    }
    else{
        pthread_mutex_unlock(&prts->catalog_lock);
        settings_unlock(&g_settings);
        return;
    }

    // 由 时间触发
    if(target_operator_index == -1){
        if(!ui_is_hidden()){
            log_warn("switch_operator: ui is not hidden, skip switch");
            pthread_mutex_unlock(&prts->catalog_lock);
            settings_unlock(&g_settings);
            return;
        }
        target_operator_index = get_switch_target_index(prts);
    }

    switch_operator(prts, target_operator_index);
    pthread_mutex_unlock(&prts->catalog_lock);
    settings_unlock(&g_settings);

    return;
}

// 由其他线程调用，请求切换干员
bool prts_request_set_operator(prts_t* prts,int operator_index){
    pthread_mutex_lock(&prts->catalog_lock);
    bool valid = operator_index >= 0 && operator_index < prts->operator_count;
    if (valid) atomic_store(&prts->requested_index, operator_index);
    pthread_mutex_unlock(&prts->catalog_lock);
    return valid;
}

// 由其他线程调用，请求重新从磁盘加载干员
void prts_request_reload_assets(prts_t* prts){
    if(!atomic_load(&prts->reload_suppressed)) atomic_store(&prts->reload_requested, true);
}

void prts_hold_playback(prts_t* prts)
{
    if (!prts) return;
    atomic_store(&prts->reload_suppressed, 1);
    atomic_store(&prts->reload_requested, false);
    atomic_store(&prts->suspended, 1);
    mediaplayer_hold(&g_mediaplayer);
}

void prts_resume_playback(prts_t* prts)
{
    if (!prts) return;
    mediaplayer_release(&g_mediaplayer);
    atomic_store(&prts->reload_suppressed, 0);
    atomic_store(&prts->reload_requested, true);
}

void prts_init(prts_t* prts, overlay_t* overlay){
    log_info("==> PRTS Initializing...");
    prts->overlay = overlay;
    pthread_mutex_init(&prts->catalog_lock, NULL);
    pthread_mutex_init(&prts->tick_lock, NULL);
    pthread_condattr_t attr;
    pthread_condattr_init(&attr);
#ifndef _WIN32
    pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
#endif
    pthread_cond_init(&prts->tick_wake, &attr);
    pthread_condattr_destroy(&attr);
    prts->stage_deadline_us = 0;
    prts->operator_count = 0;
    prts->has_switched = false;

    atomic_store(&prts->is_auto_switch_blocked, 0);
    atomic_store(&prts->suspended, 0);
    atomic_store(&prts->reload_suppressed, 0);

    atomic_store(&prts->requested_index, -1);
    atomic_store(&prts->reload_requested, false);
    prts->tick_stopping = false;
    prts->tick_started = false;

    prts->state = PRTS_STATE_IDLE;
    prts->operator_index = -1;
#if PRTS_INDEXED
    prts->playing_path[0] = '\0';
    prts_index_watch_init(&prts->index_watch, PRTS_INDEX_DIR);
#endif
    prts_reload_assets(prts, true);
    log_info("==> PRTS Initialized!");
}

static void *prts_tick_thread(void *userdata){
    prts_t *prts = userdata;
    pthread_mutex_lock(&prts->tick_lock);
    while(!prts->tick_stopping){
        uint64_t wait_us = PRTS_TICK_PERIOD;
        prts_state_t state = prts->state;
        if (state == PRTS_STATE_INTRO || state == PRTS_STATE_PRE_OPINFO) {
            uint64_t now = get_mono_us();
            uint64_t deadline = prts->stage_deadline_us;
            if (deadline <= now) wait_us = 0;
            else if (deadline - now < wait_us) wait_us = deadline - now;
        }
        struct timespec until;
#ifdef _WIN32
        clock_gettime(CLOCK_REALTIME, &until);
#else
        clock_gettime(CLOCK_MONOTONIC, &until);
#endif
        until.tv_nsec += (wait_us % 1000000) * 1000;
        until.tv_sec += wait_us / 1000000 + until.tv_nsec / 1000000000;
        until.tv_nsec %= 1000000000;
        if(wait_us) pthread_cond_timedwait(&prts->tick_wake, &prts->tick_lock, &until);
        if(prts->tick_stopping) break;
        pthread_mutex_unlock(&prts->tick_lock);
        prts_tick(prts);
        pthread_mutex_lock(&prts->tick_lock);
    }
    pthread_mutex_unlock(&prts->tick_lock);
    return NULL;
}

int prts_ui_ready(prts_t *prts){
    int rc = pthread_create(&prts->tick_thread, NULL, prts_tick_thread, prts);
    prts->tick_started = rc == 0;
    return rc;
}

void prts_stop(prts_t *prts){
    pthread_mutex_lock(&prts->tick_lock);
    prts->tick_stopping = true;
    pthread_cond_signal(&prts->tick_wake);
    pthread_mutex_unlock(&prts->tick_lock);
    if(prts->tick_started){
        pthread_join(prts->tick_thread, NULL);
        prts->tick_started = false;
    }
}
void prts_destroy(prts_t* prts){
    prts_stop(prts);
#if PRTS_INDEXED
    prts_index_watch_close(&prts->index_watch);
#endif
    if(prts->parse_log_f != NULL){
        fclose(prts->parse_log_f);
    }
    // overlay worker 可能还持有 entry 的 opinfo_params 指针，先停再释放
    if(prts->overlay){
        overlay_abort(prts->overlay);
    }
    pthread_mutex_lock(&prts->catalog_lock);
    free_catalog_entries(prts);
    prts->operator_count = 0;
    pthread_mutex_unlock(&prts->catalog_lock);
    pthread_cond_destroy(&prts->tick_wake);
    pthread_mutex_destroy(&prts->tick_lock);
    pthread_mutex_destroy(&prts->catalog_lock);
}
