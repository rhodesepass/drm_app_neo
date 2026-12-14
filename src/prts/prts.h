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
#if PRTS_INDEXED
#include "prts/catalog_index.h"
#include <sys/stat.h>
#endif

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
    atomic_int index;
    atomic_int video_error;
    char operator_name[40];
    uuid_t uuid;
    char description[256];
    char icon_path[128];
    display_type_t disp_type;
    prts_source_t source;
#if PRTS_INDEXED
    char dir_name[256];
#endif
    
    prts_video_t intro_video;
    prts_video_t loop_video;

    olopinfo_params_t opinfo_params;
    oltr_params_t transition_in;
    oltr_params_t transition_loop;

} prts_operator_entry_t;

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
    _Atomic(prts_state_t) state;
    bool has_switched;

    // 动画与视频回调可跨目录增长及排序持有条目。
    prts_operator_entry_t *operators[PRTS_OPERATORS_MAX];
    pthread_mutex_t catalog_lock;
    pthread_mutex_t tick_lock;
    pthread_cond_t tick_wake;
    uint64_t stage_deadline_us;
    atomic_int operator_count;
    atomic_int operator_index;

    FILE* parse_log_f;
#if PRTS_INDEXED
    prts_index_watch_t index_watch;
    struct stat playing_file;
    char playing_path[sizeof(((prts_video_t *)0)->path)];
#endif
    atomic_bool startup_no_assets_warning_pending;
    bool using_fallback;

    // 上次发生干员切换的时机
    uint64_t last_switch_time;
    pthread_t tick_thread;
    bool tick_started;
    bool tick_stopping;
    atomic_int requested_index;
    atomic_bool reload_requested;
    atomic_int is_auto_switch_blocked;

    // 片源丢失(SD 拔出致 mediaplayer 停播)后挂起:停自动/请求切换,
    // 等 mdev 触发 RELOAD_ASSETS 重开
    atomic_int suspended;

    // 格式化卸盘期间为 1。分区重扫触发的 reload 不能解开挂起，
    // 调用方准备好再重扫时清掉。
    atomic_int reload_suppressed;

} prts_t;

void prts_init(prts_t* prts,overlay_t* overlay);
int prts_ui_ready(prts_t *prts);
void prts_stop(prts_t *prts);
void prts_destroy(prts_t* prts);

bool prts_request_set_operator(prts_t* prts,int operator_index);
void prts_request_reload_assets(prts_t* prts);
/* 停掉当前解码并挂起切换。卸盘前调用，避免再打开数据盘上的片。
 * 期间到来的 prts_request_reload_assets 会被丢掉（分区重扫的 hotplug）。
 * prts_resume_playback 之后的那次才会解开挂起并开播。 */
void prts_hold_playback(prts_t* prts);
void prts_resume_playback(prts_t* prts);

// 把 from 处干员移动到 to 处(仅改内存)。由 UI 线程在干员列表排序时直接调用。
bool prts_move_operator(prts_t* prts, int from, int to, const uuid_t *expected, bool sd);
// 把当前 operators[] 顺序按 UUID 写入 PRTS_ORDER_FILE。排序退出时调用一次落盘。
void prts_order_save(prts_t* prts);
