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
#include "utils/log.h"
#include <unistd.h>
#include <stdlib.h>
#include "config.h"
#include "utils/settings.h"
#include "render/mediaplayer.h"
#include "utils/misc.h"
#include "utils/respath.h"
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

static int play_video(const char *path)
{
    if (mediaplayer_playback_held(&g_mediaplayer)) return 0;
    if (mediaplayer_play_video(&g_mediaplayer, path) == 0) return 0;
    if (mediaplayer_playback_held(&g_mediaplayer)) return 0;
    log_error("play_video failed: %s", path);
    ui_warning(UI_WARNING_VIDEO_DECODE_ERROR);
    return -1;
}

static void set_video_cb(void* userdata,bool is_last){
    log_trace("set_video_cb");
    prts_video_t* data = (prts_video_t*)userdata;
    mediaplayer_stop(&g_mediaplayer);
    play_video(data->path);
}

extern void mount_video_layer_callback(void *userdata,bool is_last);
static void set_video_mount_layer_cb(void* userdata,bool is_last){
    log_trace("set_video_mount_layer_cb");
    prts_video_t* data = (prts_video_t*)userdata;
    mediaplayer_stop(&g_mediaplayer);
    // 失败也要照常挂层：mount 是过渡编排的一环，跳过会让 overlay 卡在中段
    play_video(data->path);

    mount_video_layer_callback(userdata, is_last);
}

// 前向定义
static void schedule_video_and_transitions(prts_t* prts, prts_video_t* video, oltr_params_t* transition, bool is_first_transition, int target_operator_index);

typedef struct {
    prts_t* prts;
    prts_video_t* video;
    oltr_params_t* transition;
    bool is_first_transition;
    int target_operator_index;  // 在调度时捕获目标干员索引
    // 需不需要释放这个结构体
    bool on_heap;
} schedule_video_and_transitions_timer_data_t;

// 用于传递给 schedule_video_and_transitions_end_cb 的数据结构
typedef struct {
    prts_t* prts;
    int target_operator_index;  // 在调度时捕获目标干员索引
} schedule_video_and_transitions_end_cb_data_t;

// 用于传递给 schedule_opinfo_timer_cb 的数据结构
typedef struct {
    prts_t* prts;
    int target_operator_index;  // 在调度时捕获目标干员索引
    bool on_heap;
} schedule_opinfo_timer_data_t;

// intro视频播放完（达到intro的duration之后）触发的定时器回调。调度transition_loop -> loop video
static void schedule_video_and_transitions_timer_cb(void* userdata,bool is_last){
    schedule_video_and_transitions_timer_data_t* data = (schedule_video_and_transitions_timer_data_t*)userdata;
    data->prts->state = PRTS_STATE_TRANSITION_LOOP;
    schedule_video_and_transitions(data->prts, data->video, data->transition, data->is_first_transition, data->target_operator_index);
    if(data->on_heap){
        free(data);
    }
}

static void schedule_opinfo_timer_cb(void* userdata,bool is_last){
    schedule_opinfo_timer_data_t* data = (schedule_opinfo_timer_data_t*)userdata;
    prts_t* prts = data->prts;
    prts_operator_entry_t* target_operator = &prts->operators[data->target_operator_index];

    log_info("schedule_opinfo_timer_cb: showing opinfo for operator %d (%s)",
             data->target_operator_index, target_operator->operator_name);

    overlay_opinfo_show(prts->overlay, &target_operator->opinfo_params);
    prts->state = PRTS_STATE_IDLE;

    if(data->on_heap){
        free(data);
    }
}

static void schedule_opinfo(prts_t* prts,prts_operator_entry_t* target_operator){
    if(target_operator->opinfo_params.type != OPINFO_TYPE_NONE){
        schedule_opinfo_timer_data_t* data = malloc(sizeof(schedule_opinfo_timer_data_t));
        if(data == NULL){
            log_error("schedule_opinfo: malloc failed");
            return;
        }
        data->prts = prts;
        data->target_operator_index = target_operator->index;
        data->on_heap = true;

        log_info("schedule_opinfo: scheduling for operator %d (%s)",
                 target_operator->index, target_operator->operator_name);

        prts_timer_handle_t timer_handle;
        prts_timer_create(&timer_handle,
            target_operator->opinfo_params.appear_time,
            0,
            1,
            schedule_opinfo_timer_cb,
            (void*)data);
    }
}

// 让我们捋一下干员切换的时间线。
// ===上一态loop video== | =transition_in== | =intro video== | =transition_loop== | =====OPINFO +loop video ==
//               干员切换|   d*1|  d*2|  d*3|                |   d*1|   d*2|   d*3| appear_time|
//             middle_cb切视频-|            |       middle_cb切视频-|             |
//                            |     end_cb-|                       |      end_cb-|
//                            | <======Intro Video实际播放时长 ===> |
// 
// 所以，我们在end_cb 调用的时候 ,排期transition_loop的时间应该是 
// intro_video.duration - transition_in.duration * 2 - transtion_loop.duration

static void schedule_video_and_transitions_end_cb(void* userdata,bool is_last){
    log_trace("schedule_video_and_transitions_end_cb");
    schedule_video_and_transitions_end_cb_data_t* cb_data = (schedule_video_and_transitions_end_cb_data_t*)userdata;
    prts_t* prts = cb_data->prts;
    int target_operator_index = cb_data->target_operator_index;
    prts_operator_entry_t* target_operator = &prts->operators[target_operator_index];

    log_info("schedule_video_and_transitions_end_cb: processing for operator %d (%s)",
             target_operator_index, target_operator->operator_name);

    prts_state_t curr_state = prts->state;
    prts_state_t next_state = PRTS_STATE_IDLE;


    if(curr_state == PRTS_STATE_TRANSITION_IN){
        // 入场过渡结束，进入intro视频。等intro视频结束后，排期transition_loop -> loop video
        schedule_video_and_transitions_timer_data_t *data = malloc(sizeof(schedule_video_and_transitions_timer_data_t));
        data->prts = prts;
        data->video = &target_operator->loop_video;
        data->transition = &target_operator->transition_loop;
        data->is_first_transition = false;
        data->target_operator_index = target_operator_index;  // 传递目标干员索引
        data->on_heap = true;
        int delay = target_operator->intro_video.duration - target_operator->transition_in.duration * 2 - target_operator->transition_loop.duration;
        if(delay < 0){
            log_error("schedule_video_and_transitions_end_cb: delay < 0, delay: %d", delay);
            delay = 100 * 1000;
        }
        prts_timer_handle_t timer_handle;
        prts_timer_create(&timer_handle, delay, 0, 1, schedule_video_and_transitions_timer_cb, (void*)data);
        next_state = PRTS_STATE_INTRO;
    }
    else if(prts->state == PRTS_STATE_TRANSITION_LOOP){
        if(atomic_exchange(&prts->startup_no_assets_warning_pending, false))
            ui_warning(UI_WARNING_NO_ASSETS);
        // 排期opinfo
        if(target_operator->opinfo_params.type != OPINFO_TYPE_NONE && g_settings.ctrl_word.no_overlay_block == 0){
            schedule_opinfo(prts, target_operator);
            next_state = PRTS_STATE_PRE_OPINFO;
        }
        else{
            next_state = PRTS_STATE_IDLE;
        }
    }
    else{
        log_error("schedule_video_and_transitions_end_cb: invalid state: %d", curr_state);
    }

    prts->state = next_state;
    // 注意：不在这里释放 cb_data
    // oltr_callback_cleanup 或 swipe_cleanup 会统一处理释放
    // 如果在这里释放会导致 double-free 崩溃
}

static oltr_params_t first_transition_params = {
    .type = TRANSITION_TYPE_MOVE,
    .duration = 500 * 1000,
    .image_path = "",
    .image_w = 0,
    .image_h = 0,
    .image_addr = NULL,
    .background_color = 0xFF000000u,
};

// 排期视频和过渡。
// 在第一次过渡时，需要挂载视频图层，并使用move过渡。
// 在非第一次过渡时，需要使用过渡类型对应的过渡效果。
// 如果transition的type为NONE，则直接调用回调函数来切换视频并推进状态机。
// 由于回调函数那边会检定现在的状态，因此：先推进状态机，再来调用这个函数。
static void schedule_video_and_transitions(prts_t* prts, prts_video_t* video, oltr_params_t* transition, bool is_first_transition, int target_operator_index){
    oltr_callback_t* callback = malloc(sizeof(oltr_callback_t));

    log_trace("schedule_video_and_transitions: video: %s, transition: %d, is_first_transition: %d, target_operator: %d",
              video->path, transition->type, is_first_transition, target_operator_index);

    // 创建 end_cb 的数据结构，包含目标干员索引
    schedule_video_and_transitions_end_cb_data_t* end_cb_data = malloc(sizeof(schedule_video_and_transitions_end_cb_data_t));
    if(end_cb_data == NULL){
        log_error("schedule_video_and_transitions: malloc failed for end_cb_data");
        free(callback);
        return;
    }
    end_cb_data->prts = prts;
    end_cb_data->target_operator_index = target_operator_index;

    callback->middle_cb_userdata = video;
    callback->end_cb = schedule_video_and_transitions_end_cb;
    callback->end_cb_userdata = end_cb_data;
    callback->on_heap = true;
    callback->end_cb_userdata_on_heap = true;  // 标记 end_cb_userdata 需要释放

    // 第一次发生过渡时 有两个问题:
    // 1. 需要挂载视频图层（用mount_video_layer_callback）
    // 2. 不能使用fade过渡，否则有bug（强制用move）
    // 3. swipe会需要手动填充像素，不太适合刚开机的情况。
    if(is_first_transition){
        callback->middle_cb = set_video_mount_layer_cb;
        overlay_transition_move(prts->overlay, callback, &first_transition_params);
    }
    else{
        callback->middle_cb = set_video_cb;
        switch(transition->type){
            case TRANSITION_TYPE_FADE:
                overlay_transition_fade(prts->overlay, callback, transition);
                break;
            case TRANSITION_TYPE_MOVE:
                overlay_transition_move(prts->overlay, callback, transition);
                break;
            case TRANSITION_TYPE_SWIPE:
                overlay_transition_swipe(prts->overlay, callback, transition);
                break;
            case TRANSITION_TYPE_NONE:
                // 没有过渡效果时，直接调用回调来切换视频并推进状态机
                if(callback->middle_cb){
                    callback->middle_cb(callback->middle_cb_userdata, true);
                }
                if(callback->end_cb){
                    callback->end_cb(callback->end_cb_userdata, true);
                }
                // 由于没有调用 overlay_transition_*，不会有 cleanup 定时器
                // 需要手动释放 end_cb_userdata
                if(callback->end_cb_userdata_on_heap && callback->end_cb_userdata){
                    free(callback->end_cb_userdata);
                }
                // 释放callback结构体
                if(callback->on_heap){
                    free(callback);
                }
                break;
            default:
                log_error("invalid transition type: %d", transition->type);
                // 即使类型无效，也要调用回调以避免状态机卡住
                if(callback->middle_cb){
                    callback->middle_cb(callback->middle_cb_userdata, true);
                }
                if(callback->end_cb){
                    callback->end_cb(callback->end_cb_userdata, true);
                }
                // 由于没有调用 overlay_transition_*，不会有 cleanup 定时器
                // 需要手动释放 end_cb_userdata
                if(callback->end_cb_userdata_on_heap && callback->end_cb_userdata){
                    free(callback->end_cb_userdata);
                }
                if(callback->on_heap){
                    free(callback);
                }
                break;
        }
    }
}


typedef struct {
    prts_t* prts;
    int target_index;
    bool *is_first_switch;
    bool on_heap;
} switch_operator_secound_stage_data_t;

static void switch_operator_secound_stage(void* userdata,bool is_last){
    switch_operator_secound_stage_data_t* data = (switch_operator_secound_stage_data_t*)userdata;
    prts_t* prts = data->prts;
    int target_index = data->target_index;
    bool is_first_switch = *data->is_first_switch;

    // operators 是动态数组（reload 时可能 realloc 搬家/重建），entry 一律按 index 现取
    if(target_index < 0 || target_index >= prts->operator_count){
        log_error("switch_operator_secound_stage: target_index %d 越界 (count: %d)", target_index, prts->operator_count);
        if(data->on_heap){
            free(data);
        }
        return;
    }
    prts_operator_entry_t* target_operator = &prts->operators[target_index];
    atomic_store(&g_mediaplayer.capture_nv12_budget,
                 target_operator->opinfo_params.type==OPINFO_TYPE_SPINE ?
                 VDEC_CAPTURE_NV12_BUDGET_SPINE_D1S : 0);

    // 第一步。 存在intro video，且闭锁入场动画软压板没投
    // 则做全量 transition_in -> intro video -> transition_loop -> loop video
    if(target_operator->intro_video.enabled && g_settings.ctrl_word.no_intro_block == 0){
        prts->state = PRTS_STATE_TRANSITION_IN;
        schedule_video_and_transitions(prts,
            &target_operator->intro_video,
            &target_operator->transition_in,
            is_first_switch,
            target_index
        );
    }
    // 不存在 intro video，则做 transition_in -> loop video
    // 我格式没设计好，所以明明使用的是transition_in 却进入了LOOP状态
    // 这个LOOP状态用于在回调中推进状态机。
    else{
        prts->state = PRTS_STATE_TRANSITION_LOOP;
        schedule_video_and_transitions(prts,
            &target_operator->loop_video,
            &target_operator->transition_in,
            is_first_switch,
            target_index
        );
    }

    prts->last_switch_time = get_now_us();
    prts->operator_index = target_index;
    *data->is_first_switch = false;

    if(data->on_heap){
        free(data);
    }

}

static void switch_operator(prts_t* prts,int target_index){
    static bool is_first_switch = true;

    prts_operator_entry_t* target_operator = &prts->operators[target_index];
    prts_operator_entry_t* curr_operator = &prts->operators[prts->operator_index];


    if(prts->state != PRTS_STATE_IDLE){
        log_error("switch_operator: prts is not idle?? curr_state: %d", prts->state);
        return;
    }

    log_info("switching operator from %s to %s", curr_operator->operator_name, target_operator->operator_name);

    atomic_store(&prts->decode_error_warned, 0);

    // 卸载当前干员。此时overlay播放消失动画，但是mediaplayer还在运行。
    if(!is_first_switch){
        overlay_abort(prts->overlay);
        overlay_opinfo_free_image(&curr_operator->opinfo_params);
        overlay_transition_free_image(&curr_operator->transition_in);
        overlay_transition_free_image(&curr_operator->transition_loop);
    }

    switch_operator_secound_stage_data_t *data = malloc(sizeof(switch_operator_secound_stage_data_t));
    data->prts = prts;
    data->target_index = target_index;
    data->is_first_switch = &is_first_switch;
    data->on_heap = true;

    // 先排期 overlay_abort结束后的操作（第二阶段）
    // 一旦调用第二阶段的schedule代码 就会立刻把buffer覆盖。
    // 我们要等overlay先结束之后 再进入第二阶段。
    prts_timer_handle_t timer_handle;
    prts_timer_create(
        &timer_handle, 
        UI_LAYER_ANIMATION_DURATION, 
        0, 
        1, 
        switch_operator_secound_stage, 
        (void*)data
    );
    
    // 加载新干员
    overlay_transition_load_image(&target_operator->transition_in);
    overlay_transition_load_image(&target_operator->transition_loop);
    overlay_opinfo_load_image(&target_operator->opinfo_params);

}


void prts_order_save(prts_t* prts){
    FILE *f = fopen(PRTS_ORDER_FILE, "w");
    if(!f){
        log_error("failed to open order file for write: %s", PRTS_ORDER_FILE);
        return;
    }
    char buf[37];
    for(int i = 0; i < prts->operator_count; i++){
        uuid_format(&prts->operators[i].uuid, buf);
        fprintf(f, "%s\n", buf);
    }
    fclose(f);
    log_info("operator order saved (%d entries)", prts->operator_count);
}

// 按 PRTS_ORDER_FILE 的 UUID 清单重排 operators[]。清单里没有的干员(新增)排到末尾，
// 清单里有但已不存在的 UUID 自然被丢弃。用 placed[] 保证重复 UUID 也各只消费一个条目。
// 调用点在 operator_count 定稿之后、uuid 找回选中之前。
static void prts_order_apply(prts_t* prts){
    FILE *f = fopen(PRTS_ORDER_FILE, "r");
    if(!f){
        return; // 无清单，保持 dirent 顺序
    }

    int n = prts->operator_count;
    int perm[PRTS_OPERATORS_MAX];   // perm[新槽] = 旧下标
    bool placed[PRTS_OPERATORS_MAX];
    for(int i = 0; i < n; i++) placed[i] = false;
    int m = 0;

    char line[64];
    while(m < n && fgets(line, sizeof(line), f)){
        size_t len = strlen(line);
        while(len > 0 && (line[len-1] == '\n' || line[len-1] == '\r')) line[--len] = '\0';
        if(len == 0) continue;
        uuid_t u;
        if(uuid_parse(line, &u) != 0) continue;
        for(int i = 0; i < n; i++){
            if(!placed[i] && uuid_compare(&u, &prts->operators[i].uuid)){
                perm[m++] = i;
                placed[i] = true;
                break;
            }
        }
    }
    fclose(f);

    for(int i = 0; i < n && m < n; i++){
        if(!placed[i]) perm[m++] = i;
    }

    bool changed = false;
    for(int i = 0; i < n; i++){
        if(perm[i] != i){ changed = true; break; }
    }
    if(changed){
        bool done[PRTS_OPERATORS_MAX];
        for(int i = 0; i < n; i++) done[i] = false;
        prts_operator_entry_t *tmp = malloc(sizeof(prts_operator_entry_t));
        if(!tmp){
            log_error("order apply: out of memory");
            return;
        }
        // 循环内应用置换 result[j]=old[perm[j]]，只用一个临时条目，不做整表拷贝
        for(int i = 0; i < n; i++){
            if(done[i]) continue;
            *tmp = prts->operators[i];
            int j = i;
            for(;;){
                done[j] = true;
                int k = perm[j];
                if(k == i){ prts->operators[j] = *tmp; break; }
                prts->operators[j] = prts->operators[k];
                j = k;
            }
        }
        free(tmp);
        for(int i = 0; i < n; i++) prts->operators[i].index = i;
    }

    // 回写：把清单里已死的 UUID 落盘剔除，重复也收敛到当前实际条目
    prts_order_save(prts);
}

// 把 from 处的干员移动到 to 处(列表拖动)。仅改内存，不落盘(逐格移动，落盘留到排序退出)。
void prts_move_operator(prts_t* prts, int from, int to){
    pthread_mutex_lock(&prts->catalog_lock);
    if (from < 0 || from >= prts->operator_count || to < 0 ||
        to >= prts->operator_count || from == to) {
        pthread_mutex_unlock(&prts->catalog_lock);
        return;
    }

    atomic_store(&prts->is_auto_switch_blocked, 1);

    prts_operator_entry_t moved = prts->operators[from];
    if(from < to){
        memmove(&prts->operators[from], &prts->operators[from+1],
                (size_t)(to - from) * sizeof(prts_operator_entry_t));
    } else {
        memmove(&prts->operators[to+1], &prts->operators[to],
                (size_t)(from - to) * sizeof(prts_operator_entry_t));
    }
    prts->operators[to] = moved;

    int lo = from < to ? from : to;
    int hi = from < to ? to : from;
    for(int i = lo; i <= hi; i++) prts->operators[i].index = i;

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
}

static void prts_reload_assets(prts_t* prts,bool is_first_load) {

    uuid_t operator_uuid_before;

    atomic_store(&prts->is_auto_switch_blocked,1);
    pthread_mutex_lock(&prts->catalog_lock);

    atomic_store(&prts->startup_no_assets_warning_pending, false);
    if(!is_first_load){
        memcpy(&operator_uuid_before, &prts->operators[prts->operator_index].uuid, sizeof(uuid_t));
        // entry 即将释放/重建，先停掉可能还持着旧 opinfo_params 指针的 overlay worker，
        // 否则下面的 free 就是 UAF
        overlay_abort(prts->overlay);
    }

    prts->parse_log_f = fopen(PRTS_OPERATOR_PARSE_LOG, "w");
    if(prts->parse_log_f == NULL){
        log_error("failed to open parse log file: %s", PRTS_OPERATOR_PARSE_LOG);
    }

    // 释放旧 entry 的堆资源（opinfo 元素列表与其中已加载的图片）
    for(int i = 0; i < prts->operator_count; i++){
        prts_operator_entry_free(&prts->operators[i]);
    }
    prts->operator_count = 0;

    int errcnt = prts_operator_scan_assets(prts, PRTS_ASSET_DIR,PRTS_SOURCE_NAND);

    // SD 热插拔:不依赖启动快照 use_sd,无条件也扫 SD 素材目录。
    // 目录打不开(SD 未插/已拔)时 prts_operator_scan_assets 返回 0,是安全的空操作。
    log_info("==> PRTS will scan SD assets directory: %s", PRTS_ASSET_DIR_SD);
    errcnt += prts_operator_scan_assets(prts, PRTS_ASSET_DIR_SD,PRTS_SOURCE_SD);

    if(errcnt != 0){
        ui_warning(UI_WARNING_ASSET_ERROR);
        log_warn("failed to load assets, error count: %d", errcnt);
    }

    if(prts->operator_count == 0){
        log_warn("no assets loaded, using fallback");
        if(prts_operators_reserve(prts, 1) != 0){
            ui_warning(UI_WARNING_NO_ASSETS);
            log_error("prts_reload_assets: reserve for fallback failed");
            atomic_store(&prts->is_auto_switch_blocked,0);
            pthread_mutex_unlock(&prts->catalog_lock);
            return;
        }
        prts_operator_entry_t *fallback = &prts->operators[0];
        int load_result = prts_operator_try_load(prts, fallback, (char *)respath(PRTS_FALLBACK_ASSET_SUBDIR), PRTS_SOURCE_NAND, 0);
        prts->operator_count = 1;
        // 空素材提示会占用前景，首次播放入场片时等循环转场结束再弹。
        if(is_first_load && load_result == 0 && fallback->intro_video.enabled && !g_settings.ctrl_word.no_intro_block)
            atomic_store(&prts->startup_no_assets_warning_pending, true);
        else
            ui_warning(UI_WARNING_NO_ASSETS);
    }

    // 按持久化清单重排(含剔除已删/收敛重复 UUID)。放在 uuid 找回选中之前，
    // 让下面的 operator_index 恢复作用在重排后的数组上。
    prts_order_apply(prts);

#ifndef APP_RELEASE
    for(int i = 0; i < prts->operator_count; i++){
        log_debug("========================");
        log_debug("operator[%d]:", i);
        prts_operator_log_entry(&prts->operators[i]);
    }
#endif // APP_RELEASE

    if(!is_first_load){
        int i;
        for(i = 0; i < prts->operator_count; i++){
            if(uuid_compare(&operator_uuid_before, &prts->operators[i].uuid)){
                prts->operator_index = i;
                break;
            }
        }

        if(i == prts->operator_count){
            log_warn("old operator not found, try to switch to first operator");
            prts->operator_index = 0;
            switch_operator(prts, 0);
        }

        // 通知UI刷新干员列表
        log_info("==> PRTS will notify UI to refresh oplist");
        ui_ipc_helper_req_t* req = malloc(sizeof(ui_ipc_helper_req_t));
        req->type = UI_IPC_HELPER_REQ_TYPE_REFRESH_OPLIST;
        req->on_heap = true;

        ui_ipc_helper_request(req);
    }

    atomic_store(&prts->is_auto_switch_blocked,0);
    pthread_mutex_unlock(&prts->catalog_lock);
}

static void prts_tick_cb(void* userdata,bool is_last){
    prts_t* prts = (prts_t*)userdata;
    prts_request_t* req;


    // 如果 这一次tick中 需要处理多个干员切换，我们只处理最后一次
    // 以防止切换堆叠到一起的情况。
    int target_operator_index = -1;

    // 处理所有的对普瑞塞斯的请求。
    while(spsc_bq_try_pop(&prts->req_queue, (void**)&req) == 0){
        switch(req->type){
            case PRTS_REQUEST_SET_OPERATOR:
                target_operator_index = req->operator_index;
                break;
            case PRTS_REQUEST_RELOAD_ASSETS:
                // 格式化写分区表时 sd-hotplug 会提前发这次请求，盘还没 mkfs。
                if(atomic_load(&prts->reload_suppressed))
                    break;
                // 都要切换素材了 先别处理当前请求了，
                if(prts->state != PRTS_STATE_IDLE){
                    spsc_bq_push(&prts->req_queue, (void *)req);
                    return;
                }
                // 先放开播放，reload 里找不到旧干员时会自己 switch。
                {
                    bool was_suspended = atomic_exchange(&prts->suspended, 0);
                    mediaplayer_release(&g_mediaplayer);
                    prts_reload_assets(prts, false);
                    if(was_suspended && prts->state == PRTS_STATE_IDLE)
                        switch_operator(prts, prts->operator_index);
                }
                break;
            default:
                log_error("invalid request type: %d", req->type);
                break;
        }

        if(req->on_heap){
            free(req);
        }
    }

    // 片源丢失(通常 SD 拔出致 mediaplayer 停播)：仅在稳态播放(IDLE)时挂起——
    // 切换途中让其自然收敛到 IDLE，下一 tick 再挂起(那些切换阶段 timer 无法逐个
    // 取消)。挂起=停播 + 关掉自动/请求切换，直到 mdev 触发 RELOAD_ASSETS 重开。
    if(!atomic_load(&prts->suspended) && prts->state == PRTS_STATE_IDLE
       && mediaplayer_source_lost(&g_mediaplayer)){
        log_warn("prts: media source lost, suspend until asset reload");
        ui_warning(UI_WARNING_SD_MOUNT_ERROR);
        mediaplayer_stop(&g_mediaplayer);
        atomic_store(&prts->suspended, 1);
    }
    if(atomic_load(&prts->suspended))
        return;

    // 解码线程中途死掉:线程已自行退出,running 仍为 1,画面停在残帧。只提示,
    // 不动播放状态机——下一次自动/请求切换的 stop+play 照常收拾。判定已排除
    // SOURCE_LOST,故与上面那段互斥。
    if(!atomic_load(&prts->decode_error_warned) && prts->state == PRTS_STATE_IDLE
       && mediaplayer_decode_error(&g_mediaplayer)){
        log_warn("prts: decode error, video stopped");
        ui_warning(UI_WARNING_VIDEO_DECODE_ERROR);
        atomic_store(&prts->decode_error_warned, 1);
    }

    settings_lock(&g_settings);
    bool interval_sw = should_switch_by_interval(prts);
    // 应当发生干员切换
    if(target_operator_index != -1 || interval_sw){
        // 如果PRTS正在处理干员切换，则告警
        if(prts->state != PRTS_STATE_IDLE){
            ui_warning(UI_WARNING_PRTS_CONFLICT);
            log_warn("prts is busy, skip switch");
            settings_unlock(&g_settings);
            return;
        }
    }
    else{
        settings_unlock(&g_settings);
        return;
    }

    // 由 时间触发
    if(target_operator_index == -1){
        if(!ui_is_hidden()){
            log_warn("switch_operator: ui is not hidden, skip switch");
            settings_unlock(&g_settings);
            return;
        }
        target_operator_index = get_switch_target_index(prts);
    }

    switch_operator(prts, target_operator_index);

    settings_unlock(&g_settings);

    return;
}

// 由其他线程调用，请求切换干员
void prts_request_set_operator(prts_t* prts,int operator_index){
    prts_request_t* req = malloc(sizeof(prts_request_t));
    req->type = PRTS_REQUEST_SET_OPERATOR;
    req->operator_index = operator_index;
    req->on_heap = true;
    spsc_bq_push(&prts->req_queue, (void *)req);
}

// 由其他线程调用，请求重新从磁盘加载干员
void prts_request_reload_assets(prts_t* prts){
    prts_request_t* req = malloc(sizeof(prts_request_t));
    req->type = PRTS_REQUEST_RELOAD_ASSETS;
    req->on_heap = true;
    spsc_bq_push(&prts->req_queue, (void *)req);
}

void prts_hold_playback(prts_t* prts)
{
    if (!prts) return;
    atomic_store(&prts->reload_suppressed, 1);
    atomic_store(&prts->suspended, 1);
    mediaplayer_hold(&g_mediaplayer);
}

void prts_resume_playback(prts_t* prts)
{
    if (!prts) return;
    mediaplayer_release(&g_mediaplayer);
    atomic_store(&prts->reload_suppressed, 0);
}

int prts_operators_reserve(prts_t* prts, int need){
    if(need <= prts->operator_capacity){
        return 0;
    }
    if(need > PRTS_OPERATORS_MAX){
        return -1;
    }

    int new_cap = prts->operator_capacity > 0 ? prts->operator_capacity : 16;
    while(new_cap < need){
        new_cap *= 2;
    }
    if(new_cap > PRTS_OPERATORS_MAX){
        new_cap = PRTS_OPERATORS_MAX;
    }

    prts_operator_entry_t* p = realloc(prts->operators, (size_t)new_cap * sizeof(prts_operator_entry_t));
    if(p == NULL){
        log_error("prts_operators_reserve: realloc to %d failed", new_cap);
        return -1;
    }
    prts->operators = p;
    prts->operator_capacity = new_cap;
    return 0;
}

void prts_init(prts_t* prts, overlay_t* overlay){
    log_info("==> PRTS Initializing...");
    prts->overlay = overlay;
    pthread_mutex_init(&prts->catalog_lock, NULL);
    prts->operators = NULL;
    prts->operator_capacity = 0;
    prts->operator_count = 0;

    atomic_store(&prts->is_auto_switch_blocked, 0);
    atomic_store(&prts->suspended, 0);
    atomic_store(&prts->reload_suppressed, 0);
    atomic_store(&prts->decode_error_warned, 0);

    spsc_bq_init(&prts->req_queue, 10);

    prts_reload_assets(prts, true);

    log_info("==> PRTS will perform first switch...");
    // 进行第一次干员切换
    prts->state = PRTS_STATE_IDLE;
    prts->operator_index = 0;
    switch_operator(prts, 0);
    
    prts_timer_create(
        &prts->timer_handle, 
        0,
        PRTS_TICK_PERIOD, 
        -1, 
        prts_tick_cb, 
        prts
    );

    log_info("==> PRTS Initalized!");

}
void prts_destroy(prts_t* prts){
    if(prts->parse_log_f != NULL){
        fclose(prts->parse_log_f);
    }
    if(prts->timer_handle){
        prts_timer_cancel(prts->timer_handle);
    }
    // overlay worker 可能还持有 entry 的 opinfo_params 指针，先停再释放
    if(prts->overlay){
        overlay_abort(prts->overlay);
    }
    pthread_mutex_lock(&prts->catalog_lock);
    for(int i = 0; i < prts->operator_count; i++){
        prts_operator_entry_free(&prts->operators[i]);
    }
    free(prts->operators);
    prts->operators = NULL;
    prts->operator_capacity = 0;
    prts->operator_count = 0;
    pthread_mutex_unlock(&prts->catalog_lock);
    pthread_mutex_destroy(&prts->catalog_lock);
}
