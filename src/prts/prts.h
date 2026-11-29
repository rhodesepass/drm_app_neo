#pragma once
#include "config.h"
#include "stdint.h"
#include "utils/uuid.h"
#include "overlay/opinfo.h"
#include "overlay/transitions.h"
#include <overlay/overlay.h>
#include <stdio.h>
#include <utils/settings.h>
#include "utils/spsc_queue.h"
#include "ui_enums.h"

typedef enum {
    DISPLAY_360_640 = 0,
    DISPLAY_480_854 = 1,
    DISPLAY_720_1280 = 2,
} display_type_t;

typedef struct {
    char path[128];

    // only valid in intro:
    bool enabled;
    int duration;
} prts_video_t;

typedef enum {
    PRTS_SOURCE_NAND = 0,
    PRTS_SOURCE_SD = 1,
} prts_source_t;

typedef struct {
    int index;
    char operator_name[40];
    uuid_t uuid;
    char description[256];
    char icon_path[128];
    display_type_t disp_type;
    prts_source_t source;
    
    prts_video_t intro_video;
    prts_video_t loop_video;

    olopinfo_params_t opinfo_params;
    oltr_params_t transition_in;
    oltr_params_t transition_loop;

} prts_operator_entry_t;

typedef enum {
    PRTS_REQUEST_NONE = 0,
    // 请求切换到指定干员
    PRTS_REQUEST_SET_OPERATOR,
    // 请求重新从磁盘加载干员
    PRTS_REQUEST_RELOAD_ASSETS
} prts_request_type_t;


typedef struct {
    prts_request_type_t type;
    int operator_index;
    // 请求处理结束后 需不需要释放
    bool on_heap;
} prts_request_t;

typedef enum {
    PRTS_STATE_IDLE = 0, // 正在播放loop动画。
    PRTS_STATE_TRANSITION_IN, // 入场过渡
    PRTS_STATE_INTRO, //入场视频
    PRTS_STATE_TRANSITION_LOOP, // 循环过渡
    PRTS_STATE_PRE_OPINFO, // 显示干员信息前的等待
} prts_state_t;

typedef struct {
    overlay_t * overlay;

    // prts 当前状态
    prts_state_t state;

    // 动态分配的干员列表（按需 realloc 扩容，上限 PRTS_OPERATORS_MAX）
    prts_operator_entry_t* operators;
    pthread_mutex_t catalog_lock;
    int operator_capacity;
    int operator_count;
    atomic_int operator_index;

    FILE* parse_log_f;
    atomic_bool startup_no_assets_warning_pending;

    // 上次发生干员切换的时机
    uint64_t last_switch_time;
    prts_timer_handle_t timer_handle;

    spsc_bq_t req_queue;
    atomic_int is_auto_switch_blocked;

    // 片源丢失(SD 拔出致 mediaplayer 停播)后挂起:停自动/请求切换,
    // 等 mdev 触发 RELOAD_ASSETS 重开
    atomic_int suspended;

    // 格式化卸盘期间为 1。分区重扫触发的 reload 不能解开挂起，
    // 调用方准备好再重扫时清掉。
    atomic_int reload_suppressed;

    // 解码失败告警去重:DECODER_ERROR 位会一直留到下一次 play,不去重则每个
    // tick 弹一次。切干员时清零,让下一个坏素材还能弹。
    atomic_int decode_error_warned;
} prts_t;

void prts_init(prts_t* prts,overlay_t* overlay);
void prts_destroy(prts_t* prts);

// 保证 operators 数组至少能容纳 need 个 entry（倍增 realloc，上限 PRTS_OPERATORS_MAX）。
// 成功返回 0。注意 realloc 可能搬家：不要跨调用持有 entry 指针。
int prts_operators_reserve(prts_t* prts, int need);

void prts_request_set_operator(prts_t* prts,int operator_index);
void prts_request_reload_assets(prts_t* prts);
/* 停掉当前解码并挂起切换。卸盘前调用，避免再打开数据盘上的片。
 * 期间到来的 prts_request_reload_assets 会被丢掉（分区重扫的 hotplug）。
 * prts_resume_playback 之后的那次才会解开挂起并开播。 */
void prts_hold_playback(prts_t* prts);
void prts_resume_playback(prts_t* prts);

// 把 from 处干员移动到 to 处(仅改内存)。由 UI 线程在干员列表排序时直接调用。
void prts_move_operator(prts_t* prts, int from, int to);
// 把当前 operators[] 顺序按 UUID 写入 PRTS_ORDER_FILE。排序退出时调用一次落盘。
void prts_order_save(prts_t* prts);
