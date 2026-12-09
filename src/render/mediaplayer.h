#pragma once

#include "config.h"

#include <stdbool.h>
#include <stdint.h>
#include <pthread.h>
#include <stdatomic.h>

#include "driver/drm_warpper.h"

/* native output frame size; 720 档另接受 VIDEO_LEGACY_* 旧素材(DEFE 放大) */
#define MEDIAPLAYER_FRAME_WIDTH   VIDEO_WIDTH
#define MEDIAPLAYER_FRAME_HEIGHT  VIDEO_HEIGHT

/* internal state flags */
#define MEDIAPLAYER_DECODER_ERROR  (1 << 1)
#define MEDIAPLAYER_DECODER_EXIT   (1 << 4)
/* 片源读取失败(EIO/短读，通常是 SD 拔出)导致的停止；是 DECODER_ERROR 的一个子类，
 * 供上层(prts)区分"素材消失"与普通解码错误,据此挂起并等待 reload */
#define MEDIAPLAYER_SOURCE_LOST    (1 << 5)

typedef struct MultiThreadCtx {
    pthread_rwlock_t rwlock;
    int state;
    int requested_stop;
    int error_result;
} MultiThreadCtx;

typedef struct {
    /* 解码后端私有会话状态：设备 = srgnvdec stream，PC = ffmpeg。
     * init 时由后端分配，destroy 时释放；公共字段留在本结构，ipc_handler 等
     * 直接读 video_path/running。 */
    void                *priv;
    bool                 session_open;

    pthread_t            decode_thread;
    MultiThreadCtx       thread;

    char                 input_path[256];
    bool                 prts_owned;
    char                 video_path[256];
    atomic_int           running;
    atomic_uint          capture_nv12_budget;
    uint32_t             frame_duration_us;

    /* 未从 free_queue 回流的帧 item 数；stop 时据此等待离屏 */
    int                  items_in_flight;
    /* 会话代号，进 item userdata 高位；跨会话回流的 item 不碰新 DPB */
    uint32_t             session_gen;

    /* 编码帧尺寸决定解码 buffer；可见尺寸扣除 SPS/codec crop，决定显示裁窗。 */
    int                  frame_width;
    int                  frame_height;
    int                  display_width;
    int                  display_height;

    drm_warpper_t       *drm_warpper;
} mediaplayer_t;

typedef enum {
    MP_STATUS_PLAYING,
    MP_STATUS_STOPPED,
    MP_STATUS_ERROR,
} mp_status_t;

enum mp_play_result {
    MP_PLAY_ERROR = -1,
    MP_PLAY_UNSUPPORTED = -2,
    MP_PLAY_LIMIT = -3,
    MP_PLAY_SOURCE_LOST = -4,
    MP_PLAY_BUSY = -5,
    MP_PLAY_UNAVAILABLE = -6,
};

/* initialize mediaplayer context */
int mediaplayer_init(mediaplayer_t *mediaplayer, drm_warpper_t *drm_warpper);

/* destroy mediaplayer context and release all resources */
int mediaplayer_destroy(mediaplayer_t *mediaplayer);

/* start looping playback of an mp4 file (non-blocking) */
int mediaplayer_play_video(mediaplayer_t *mediaplayer, const char *file, bool prts_owned);

/* stop current decoding if running */
int mediaplayer_stop(mediaplayer_t *mediaplayer);

/* 停掉当前解码，并拒绝之后的 play，直到 mediaplayer_release。
 * hold 返回时文件描述符已经关掉。 */
int mediaplayer_hold(mediaplayer_t *mediaplayer);
void mediaplayer_release(mediaplayer_t *mediaplayer);
bool mediaplayer_playback_held(const mediaplayer_t *mediaplayer);

/* set video file path (takes effect on next play) */
int mediaplayer_set_video(mediaplayer_t *mediaplayer, const char *path);

/* start playback (non-blocking) */
int mediaplayer_start(mediaplayer_t *mediaplayer);

/* get current status: "stopped", "playing", */
mp_status_t mediaplayer_get_status(mediaplayer_t *mediaplayer);

/* 上一次(仍未被新的 play 覆盖)播放是否因片源读取失败而停止(通常 SD 拔出)。
   供 prts 区分"素材消失"以挂起等待 reload。新 play 会清除该状态。 */
bool mediaplayer_source_lost(mediaplayer_t *mediaplayer);

/* 回收异步解码失败的会话；若归 PRTS 所有，同时返回该会话的素材路径。 */
int mediaplayer_reap_decode_error(mediaplayer_t *mediaplayer, char *prts_path, size_t path_size);

/* 按当前视频尺寸刷新 video 层几何记录(幂等，plane 实际状态由下一个 FLIP 决定)。
   供过渡 middle_cb 在画面被遮盖的时机调用 */
int mediaplayer_remount_video_layer(mediaplayer_t *mediaplayer);
