#include <drm_fourcc.h>
#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <xf86drm.h>
#include <xf86drmMode.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include "driver/drm_warpper.h"
#include "driver/drm_warpper_control.h"
#include "utils/log.h"
#include "config.h"
#include "utils/spsc_queue.h"

static void drm_warpper_wait_for_vsync(drm_warpper_t *drm_warpper){
    drm_warpper->blank.request.type = DRM_VBLANK_RELATIVE;
    drm_warpper->blank.request.sequence = 1;
    if (drmWaitVBlank(drm_warpper->fd, (drmVBlankPtr) &drm_warpper->blank)) {
      log_error("drmWaitVBlank failed %s(%d)", strerror(errno), errno);
      usleep(20 * 1000); // 失败也维持节奏，防止立即返回时空转烧 CPU
    }
}

// alpha 属性 0..0xFFFF；255*0x101 = 0xFFFF 正好回到不透明(像素 alpha)
static inline uint64_t alpha_to_prop(uint8_t alpha){
    return (uint64_t)alpha * 0x101;
}

static uint32_t drm_warpper_find_prop(int fd, uint32_t obj_id, uint32_t obj_type, const char *name){
    drmModeObjectProperties *props;
    uint32_t id = 0;
    int i;

    props = drmModeObjectGetProperties(fd, obj_id, obj_type);
    if (!props)
        return 0;
    for (i = 0; i < (int)props->count_props && !id; i++) {
        drmModePropertyRes *prop = drmModeGetProperty(fd, props->props[i]);
        if (!prop)
            continue;
        if (!strcmp(prop->name, name))
            id = prop->prop_id;
        drmModeFreeProperty(prop);
    }
    drmModeFreeObjectProperties(props);
    return id;
}

// 内核关掉 DRM_FBDEV_EMULATION 后没有 fbcon 替我们做开机 modeset，
// CRTC 是灭的：plane commit 全被拒、drmWaitVBlank 每次卡 3s 超时。
// 检测到 CRTC 未点亮就自己做一次(mode 取 connector 首选模式)。
static int drm_warpper_ensure_crtc_active(drm_warpper_t *drm_warpper){
    drmModeCrtc *crtc;
    drmModeAtomicReq *req;
    uint32_t conn_crtc_prop, crtc_mode_prop, crtc_active_prop, blob_id;
    bool active;
    int ret;

    crtc = drmModeGetCrtc(drm_warpper->fd, drm_warpper->crtc_id);
    active = crtc && crtc->mode_valid;
    drmModeFreeCrtc(crtc);
    if (active)
        return 0;

    log_info("CRTC is off (no fbcon modeset), performing initial modeset");

    conn_crtc_prop = drm_warpper_find_prop(drm_warpper->fd, drm_warpper->conn_id,
                                           DRM_MODE_OBJECT_CONNECTOR, "CRTC_ID");
    crtc_mode_prop = drm_warpper_find_prop(drm_warpper->fd, drm_warpper->crtc_id,
                                           DRM_MODE_OBJECT_CRTC, "MODE_ID");
    crtc_active_prop = drm_warpper_find_prop(drm_warpper->fd, drm_warpper->crtc_id,
                                             DRM_MODE_OBJECT_CRTC, "ACTIVE");
    if (!conn_crtc_prop || !crtc_mode_prop || !crtc_active_prop) {
        log_error("modeset properties missing");
        return -1;
    }

    ret = drmModeCreatePropertyBlob(drm_warpper->fd, &drm_warpper->conn->modes[0],
                                    sizeof(drm_warpper->conn->modes[0]), &blob_id);
    if (ret < 0) {
        log_error("create mode blob failed %s(%d)", strerror(errno), errno);
        return -1;
    }

    req = drmModeAtomicAlloc();
    if (!req)
        return -1;
    drmModeAtomicAddProperty(req, drm_warpper->conn_id, conn_crtc_prop, drm_warpper->crtc_id);
    drmModeAtomicAddProperty(req, drm_warpper->crtc_id, crtc_mode_prop, blob_id);
    drmModeAtomicAddProperty(req, drm_warpper->crtc_id, crtc_active_prop, 1);

    ret = drmModeAtomicCommit(drm_warpper->fd, req, DRM_MODE_ATOMIC_ALLOW_MODESET, NULL);
    drmModeAtomicFree(req);
    if (ret < 0)
        log_error("initial modeset commit err %s(%d)", strerror(errno), errno);
    return ret;
}

static int drm_warpper_discover_plane_props(drm_warpper_t *drm_warpper, int layer_id){
    plane_prop_ids_t *p = &drm_warpper->plane_props[layer_id];
    drmModeObjectProperties *props;
    int i;

    memset(p, 0, sizeof(*p));

    props = drmModeObjectGetProperties(drm_warpper->fd,
                                       drm_warpper->plane_ids[layer_id],
                                       DRM_MODE_OBJECT_PLANE);
    if (!props) {
        log_error("get plane %d properties failed", layer_id);
        return -1;
    }

    for (i = 0; i < (int)props->count_props; i++) {
        drmModePropertyRes *prop = drmModeGetProperty(drm_warpper->fd, props->props[i]);
        if (!prop)
            continue;
        if      (!strcmp(prop->name, "FB_ID"))   p->fb_id   = prop->prop_id;
        else if (!strcmp(prop->name, "CRTC_ID")) p->crtc_id = prop->prop_id;
        else if (!strcmp(prop->name, "SRC_X"))   p->src_x   = prop->prop_id;
        else if (!strcmp(prop->name, "SRC_Y"))   p->src_y   = prop->prop_id;
        else if (!strcmp(prop->name, "SRC_W"))   p->src_w   = prop->prop_id;
        else if (!strcmp(prop->name, "SRC_H"))   p->src_h   = prop->prop_id;
        else if (!strcmp(prop->name, "CRTC_X"))  p->crtc_x  = prop->prop_id;
        else if (!strcmp(prop->name, "CRTC_Y"))  p->crtc_y  = prop->prop_id;
        else if (!strcmp(prop->name, "CRTC_W"))  p->crtc_w  = prop->prop_id;
        else if (!strcmp(prop->name, "CRTC_H"))  p->crtc_h  = prop->prop_id;
        // 只读属性一律不记 id：drm_atomic_set_property 在跑 atomic_check 之前
        // 就对 IMMUTABLE 直接返回 -EINVAL，且写入值等于现值也照拒，一条属性
        // 把整个 req(含 FB_ID/CRTC_*)全带塌。zpos 正是这样——F1C 内核那份改成
        // 了可写 range，D1s 用的是原版 sun4i_layer.c(zpos immutable,值即 plane
        // index),恰好就是想要的 video<overlay<UI,不设反而正确。
        else if (!strcmp(prop->name, "alpha") || !strcmp(prop->name, "zpos")) {
            if (prop->flags & DRM_MODE_PROP_IMMUTABLE) {
                log_info("plane %d: %s is immutable, leaving it to the driver",
                         layer_id, prop->name);
            }
            else if (prop->name[0] == 'a') p->alpha = prop->prop_id;
            else                           p->zpos  = prop->prop_id;
        }
        drmModeFreeProperty(prop);
    }
    drmModeFreeObjectProperties(props);

    if (!p->fb_id || !p->crtc_id || !p->crtc_x || !p->crtc_y) {
        log_error("plane %d missing required properties", layer_id);
        return -1;
    }
    return 0;
}

// 每层每轮 drain 到的帧类 item。free_queue 回收必须推迟到 commit 返回之后：
// 提前回收的话，解码侧会在旧帧还在扫描时就把该 capture buffer 重新 QBUF
// 给 cedrus 覆写——屏上直接花。
#define DRM_WARPPER_DRAIN_MAX 16
typedef struct {
    drm_warpper_queue_item_t *items[DRM_WARPPER_DRAIN_MAX];
    int n;
} drained_frames_t;

static inline int64_t dw_now_us(void){
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

static int add_layer_pose(drmModeAtomicReq **req, uint32_t plane, const plane_prop_ids_t *p,
                          const drm_warpper_queue_item_t *pose, bool move, bool fade)
{
    if ((fade && !p->alpha) || (move && (!p->crtc_x || !p->crtc_y))) return -ENOENT;
    if (!*req && !(*req = drmModeAtomicAlloc())) return -ENOMEM;
    int cursor = drmModeAtomicGetCursor(*req);
    int ret = 0;
    if (move) {
        ret = drmModeAtomicAddProperty(*req, plane, p->crtc_x, (uint64_t)(int64_t)pose->x);
        if (ret >= 0)
            ret = drmModeAtomicAddProperty(*req, plane, p->crtc_y, (uint64_t)(int64_t)pose->y);
    }
    if (ret >= 0 && fade)
        ret = drmModeAtomicAddProperty(*req, plane, p->alpha, alpha_to_prop(pose->alpha));
    if (ret < 0) drmModeAtomicSetCursor(*req, cursor);
    return ret < 0 ? ret : 0;
}

static void* drm_warpper_display_thread(void *arg){
    drm_warpper_t *drm_warpper = (drm_warpper_t *)arg;
    int ret;
    // video 层节拍诊断：commit 间隔与跳帧/空转分布，量化"抖动"
    struct {
        uint32_t commits, frames, empties;
        int64_t last_us, sum_us, max_us;
    } vstat = { 0 };

    log_info("==> DRM_Warpper Display Thread Started!");

    // 节奏：有活时直接阻塞 commit（commit 本身按 vblank 节拍返回，
    // 背靠背即每 vblank 一次）；空转时用 drmWaitVBlank 兜底等待。
    while(atomic_load(&drm_warpper->thread_running)){
        drmModeAtomicReq *req = NULL;
        drained_frames_t drained[4] = { 0 };
        drm_warpper_fence_t *fences[4] = { 0 };
        int pose_error[4] = {0};
        int commit_ret = 0;
        bool video_frame = false, visible_ui = false;

        for(int i = 0; i < 4; i++){
            layer_t* layer = &drm_warpper->layer[i];
            plane_prop_ids_t *p = &drm_warpper->plane_props[i];
            if(!layer->used)
                continue;
            drm_warpper_queue_item_t pose = {0};
            bool move = false, fade = false;
            drm_warpper_queue_item_t* item;
            while(!fences[i] && spsc_bq_try_pop(&layer->display_queue, (void**)&item) == 0){
                switch(item->type){
                case DRM_WARPPER_ITEM_FLIP_FB:
                    if(drained[i].n < DRM_WARPPER_DRAIN_MAX){
                        drained[i].items[drained[i].n++] = item;
                    }
                    else{
                        // 不可能路径(display_queue 容量即 16)，直接判为已跳过
                        spsc_bq_push(&layer->free_queue, item);
                    }
                    break;
                case DRM_WARPPER_ITEM_SET_COORD:
                    pose.x = item->x;
                    pose.y = item->y;
                    move = true;
                    if(item->on_heap) free(item);
                    break;
                case DRM_WARPPER_ITEM_SET_ALPHA:
                    pose.alpha = item->alpha;
                    fade = true;
                    if(item->on_heap) free(item);
                    break;
                case DRM_WARPPER_ITEM_SET_POSE:
                    pose = *item;
                    move = fade = true;
                    fences[i] = item->userdata;
                    if (item->on_heap) free(item);
                    break;
                case DRM_WARPPER_ITEM_FENCE:
                    fences[i] = item->userdata;
                    if(item->on_heap) free(item);
                    break;
                }
            }

            // 多个待翻帧只上最后一帧(60fps 素材 vs 40Hz 屏，跳帧在此发生)
            if(drained[i].n > 0){
                if(!req) req = drmModeAtomicAlloc();
                uint32_t fb = drained[i].items[drained[i].n - 1]->fb_id;
                int added = drmModeAtomicAddProperty(req, drm_warpper->plane_ids[i], p->fb_id, fb);
                if (i == DRM_WARPPER_LAYER_VIDEO && fb && added >= 0)
                    video_frame = true;
                // 惰性挂载：plane 处于 disabled 时随首帧一并启用
                if(layer->needs_full_mount){
                    uint32_t pl = drm_warpper->plane_ids[i];
                    drmModeAtomicAddProperty(req, pl, p->crtc_id, drm_warpper->crtc_id);
                    drmModeAtomicAddProperty(req, pl, p->src_x, 0);
                    drmModeAtomicAddProperty(req, pl, p->src_y, 0);
                    drmModeAtomicAddProperty(req, pl, p->src_w, (uint64_t)layer->geo_src_w << 16);
                    drmModeAtomicAddProperty(req, pl, p->src_h, (uint64_t)layer->geo_src_h << 16);
                    drmModeAtomicAddProperty(req, pl, p->crtc_x, (uint64_t)(int64_t)layer->geo_x);
                    drmModeAtomicAddProperty(req, pl, p->crtc_y, (uint64_t)(int64_t)layer->geo_y);
                    drmModeAtomicAddProperty(req, pl, p->crtc_w, layer->geo_dst_w);
                    drmModeAtomicAddProperty(req, pl, p->crtc_h, layer->geo_dst_h);
                    // z-order = layer_id (UI 2 > overlay 1 > video 0)。不设的话
                    // 全靠驱动 reset 默认值，overlay(唯一带 alpha 层)一旦归一化后
                    // zpos 抬到 UI 之上，就会独占高 pipe 盖住 UI。见 mount_layer_rect。
                    if(p->zpos)
                        drmModeAtomicAddProperty(req, pl, p->zpos, (uint64_t)i);
                }
            }
            if (move || fade) {
                pose_error[i] = add_layer_pose(&req, drm_warpper->plane_ids[i], p, &pose, move, fade);
                if (i == DRM_WARPPER_LAYER_OVERLAY && !pose_error[i] && move && fade &&
                    pose.alpha && pose.x < layer->width && pose.x > -layer->width &&
                    pose.y < layer->height && pose.y > -layer->height)
                    visible_ui = atomic_load(&drm_warpper->ui_drawn);
                if (pose_error[i])
                    log_error("Could not queue plane %u pose: %d", drm_warpper->plane_ids[i], pose_error[i]);
            }
        }

        if(req){
            bool has_video = drained[DRM_WARPPER_LAYER_VIDEO].n > 0;
            int64_t c0, cdt;

            // 阻塞 commit：返回 = 新帧已在 vblank latch、旧帧离屏，被换下的
            // curr 立即回收——video 层在屏只押 1 格 capture buffer(32MB 机
            // 型的省钱点)。代价是本线程每帧最多干等一个 vblank，同队列的
            // UI/overlay item 顺延；它们反正也要等下一个 vblank 才生效。
            c0 = dw_now_us();
            pthread_mutex_lock(&drm_warpper->commit_mutex);
            ret = drmModeAtomicCommit(drm_warpper->fd, req, 0, NULL);
            commit_ret = ret;
            /* The idle spinner plays video with LVGL off-screen. A rendered
             * overlay becoming visible is the other valid first frame. */
            if (!ret && (video_frame || visible_ui))
                atomic_store(&drm_warpper->frame_presented, true);
            pthread_mutex_unlock(&drm_warpper->commit_mutex);
            cdt = dw_now_us() - c0;
            if(cdt > 60000)
                log_warn("slow commit %lldus (video frames=%d)",
                         (long long)cdt, drained[DRM_WARPPER_LAYER_VIDEO].n);
            if(ret < 0){
                log_error("drmModeAtomicCommit failed %s(%d)", strerror(errno), errno);
            }
            drmModeAtomicFree(req);

            if(ret == 0 && has_video){
                static int dw_trace = -1;
                if(dw_trace < 0)
                    dw_trace = getenv("MP_TRACE") != NULL;
                if(dw_trace){
                    drained_frames_t *dv = &drained[DRM_WARPPER_LAYER_VIDEO];
                    log_info("T C%d skip%d",
                             (int)(((uintptr_t)dv->items[dv->n - 1]->userdata) & 0xff) - 1,
                             dv->n - 1);
                }
                int64_t now = dw_now_us();
                if(vstat.last_us){
                    int64_t dt = now - vstat.last_us;
                    vstat.sum_us += dt;
                    if(dt > vstat.max_us) vstat.max_us = dt;
                } else {
                    static const char marker[] = "<7>epass_app_timing: first NV12 commit\n";
                    int fd = open("/dev/kmsg", O_WRONLY | O_CLOEXEC | O_NONBLOCK);
                    if (fd >= 0) {
                        write(fd, marker, sizeof(marker) - 1);
                        close(fd);
                    }
                }
                vstat.last_us = now;
                vstat.commits++;
                vstat.frames += drained[DRM_WARPPER_LAYER_VIDEO].n;
                if(vstat.commits == 400){
                    log_info("vstat: 400 commits %u frames(skip %u) empty=%u avg=%lldus max=%lldus",
                             vstat.frames, vstat.frames - vstat.commits,
                             vstat.empties, (long long)vstat.sum_us / 399,
                             (long long)vstat.max_us);
                    memset(&vstat, 0, sizeof(vstat));
                    vstat.last_us = now;
                }
            }

            for(int i = 0; i < 4; i++){
                layer_t* layer = &drm_warpper->layer[i];
                int n = drained[i].n;
                if(n == 0)
                    continue;
                if(ret == 0){
                    layer->needs_full_mount = false;
                    // 被跳过的 n-1 帧从未递交给硬件，立即回收
                    for(int k = 0; k < n - 1; k++)
                        spsc_bq_push(&layer->free_queue, drained[i].items[k]);
                    // 阻塞 commit 已返回 = 旧 curr 离屏，直换并立即回收
                    if(layer->curr_item)
                        spsc_bq_push(&layer->free_queue, layer->curr_item);
                    layer->curr_item = drained[i].items[n - 1];
                }
                else{
                    // commit 被拒：屏上还是旧 curr，本轮所有帧原样回收
                    for(int k = 0; k < n; k++)
                        spsc_bq_push(&layer->free_queue, drained[i].items[k]);
                }
            }
        }
        else{
            if(vstat.last_us) vstat.empties++;
            drm_warpper_wait_for_vsync(drm_warpper);
        }
        for(int i = 0; i < 4; i++){
            drm_warpper_fence_signal(fences[i], pose_error[i] ? pose_error[i] : commit_ret);
        }
    }

    log_info("==> DRM_Warpper Display Thread Ended!");
    return NULL;
}

int drm_warpper_enqueue_display_item(drm_warpper_t *drm_warpper,int layer_id,drm_warpper_queue_item_t* item){
    layer_t* layer = &drm_warpper->layer[layer_id];
    return spsc_bq_push(&layer->display_queue, item);
}

int drm_warpper_dequeue_free_item(drm_warpper_t *drm_warpper,int layer_id,drm_warpper_queue_item_t** out_item){
    layer_t* layer = &drm_warpper->layer[layer_id];
    return spsc_bq_pop(&layer->free_queue, (void**)out_item);
}

int drm_warpper_try_dequeue_free_item(drm_warpper_t *drm_warpper,int layer_id,drm_warpper_queue_item_t** out_item){
    layer_t* layer = &drm_warpper->layer[layer_id];
    return spsc_bq_try_pop(&layer->free_queue, (void**)out_item);
}

int drm_warpper_set_layer_coord(drm_warpper_t *drm_warpper,int layer_id,int x,int y){
    drm_warpper_queue_item_t *item = malloc(sizeof(drm_warpper_queue_item_t));
    if(item == NULL){
        log_error("failed to allocate memory");
        return -1;
    }
    memset(item, 0, sizeof(*item));
    item->type = DRM_WARPPER_ITEM_SET_COORD;
    item->x = (int16_t)x;
    item->y = (int16_t)y;
    item->on_heap = true;
#ifndef APP_RELEASE
    log_trace("drm coord y:%d,x:%d",y,x);
#endif // APP_RELEASE
    return drm_warpper_enqueue_display_item(drm_warpper, layer_id, item);
}

int drm_warpper_set_layer_alpha(drm_warpper_t *drm_warpper,int layer_id,int alpha){
    drm_warpper_queue_item_t *item;

    // sun4i atomic_check：最底已启用 plane 的属性 alpha 必须 opaque，且全局
    // 只允许 1 个 alpha 平面(含 ARGB 像素 alpha 的 overlay)。只有 overlay 能动。
    if(layer_id != DRM_WARPPER_LAYER_OVERLAY && alpha != 255){
        log_warn("alpha on layer %d rejected (only overlay may fade)", layer_id);
        return -1;
    }

    item = malloc(sizeof(drm_warpper_queue_item_t));
    if(item == NULL){
        log_error("failed to allocate memory");
        return -1;
    }
    memset(item, 0, sizeof(*item));
    item->type = DRM_WARPPER_ITEM_SET_ALPHA;
    item->alpha = (uint8_t)alpha;
    item->on_heap = true;
    return drm_warpper_enqueue_display_item(drm_warpper, layer_id, item);
}

int drm_warpper_set_layer_pose(drm_warpper_t *w, int layer_id, int x, int y, int alpha, bool wait){
    if (layer_id != DRM_WARPPER_LAYER_OVERLAY && alpha != 255) return -EINVAL;
    return drm_warpper_submit_control(w, layer_id, DRM_WARPPER_ITEM_SET_POSE,
                                     x, y, alpha, wait, atomic_load(&w->thread_running), w->display_thread);
}

int drm_warpper_get_layer_pose(drm_warpper_t *w, int layer_id, int *x, int *y, int *alpha){
    if (!w || !x || !y || !alpha || layer_id < 0 || layer_id >= 4 || !w->layer[layer_id].used)
        return -EINVAL;
    const plane_prop_ids_t *p = &w->plane_props[layer_id];
    pthread_mutex_lock(&w->commit_mutex);
    drmModeObjectProperties *props = drmModeObjectGetProperties(w->fd, w->plane_ids[layer_id],
                                                               DRM_MODE_OBJECT_PLANE);
    int ret = props ? 0 : -errno;
    pthread_mutex_unlock(&w->commit_mutex);
    if (!props) return ret ? ret : -EIO;

    int32_t px = 0, py = 0;
    int opacity = -1, has_fb = -1, has_crtc = -1;
    bool has_x = false, has_y = false;
    for (uint32_t i = 0; i < props->count_props; ++i) {
        uint32_t id = props->props[i];
        uint64_t v = props->prop_values[i];
        if (id == p->crtc_x) { px = (int32_t)v; has_x = true; }
        else if (id == p->crtc_y) { py = (int32_t)v; has_y = true; }
        else if (id == p->alpha) opacity = v >> 8;
        else if (id == p->fb_id) has_fb = v != 0;
        else if (id == p->crtc_id) has_crtc = v != 0;
    }
    drmModeFreeObjectProperties(props);
    if (!has_x || !has_y || opacity < 0 || has_fb < 0 || has_crtc < 0) return -ENOENT;
    *x = px;
    *y = py;
    *alpha = has_fb && has_crtc ? opacity : 0;
    return 0;
}

int drm_warpper_flush_layer(drm_warpper_t *w,int layer_id){
    return drm_warpper_submit_control(w, layer_id, DRM_WARPPER_ITEM_FENCE,
                                     0, 0, 255, true, atomic_load(&w->thread_running), w->display_thread);
}

static int drm_warpper_open_device(void){
    glob_t cards = {0};
    int selected = -1;

    if (glob("/dev/dri/card[0-9]*", 0, NULL, &cards) != 0) {
        globfree(&cards);
        return -1;
    }
    for (size_t i = 0; i < cards.gl_pathc; i++) {
        int fd = open(cards.gl_pathv[i], O_RDWR | O_CLOEXEC);
        if (fd < 0)
            continue;
        drmVersionPtr version = drmGetVersion(fd);
        bool native = version && version->name &&
                      strcmp(version->name, "simpledrm") != 0;
        bool sun4i = native && strcmp(version->name, "sun4i-drm") == 0;
        drmModeRes *res = native ? drmModeGetResources(fd) : NULL;
        bool usable = res && res->count_crtcs > 0 && res->count_connectors > 0;
        if (usable && (sun4i || selected < 0)) {
            if (selected >= 0)
                close(selected);
            selected = fd;
            log_info("DRM device: %s (%s)", cards.gl_pathv[i], version->name);
        } else {
            close(fd);
        }
        drmModeFreeResources(res);
        drmFreeVersion(version);
        if (usable && sun4i)
            break;
    }
    globfree(&cards);
    return selected;
}

int drm_warpper_init(drm_warpper_t *drm_warpper){
    int ret;

    memset(drm_warpper, 0, sizeof(drm_warpper_t));

    drm_warpper->fd = drm_warpper_open_device();
    if (drm_warpper->fd < 0) {
        log_error("no native DRM modesetting device available");
        return -1;
    }

    // 上一实例还没死透时 open 拿不到 master，之后所有 atomic 全 EACCES。
    // 短暂重试等旧实例放手；拿不到也继续跑(仅报警)，别整只 app 起不来
    for (int tries = 0; drmSetMaster(drm_warpper->fd) != 0; tries++) {
        if (tries >= 20) {
            log_error("cannot become DRM master: %s (stale instance alive?)",
                      strerror(errno));
            break;
        }
        usleep(100 * 1000);
    }

    ret = drmSetClientCap(drm_warpper->fd, DRM_CLIENT_CAP_ATOMIC, 1);
    if(ret) {
        log_error("No atomic modesetting support: %s", strerror(errno));
        close(drm_warpper->fd);
        return -1;
    }

    drm_warpper->res = drmModeGetResources(drm_warpper->fd);
    if (!drm_warpper->res || drm_warpper->res->count_crtcs == 0 || drm_warpper->res->count_connectors == 0) {
        log_error("drmModeGetResources failed or no CRTCs/connectors");
        close(drm_warpper->fd);
        return -1;
    }
    drm_warpper->crtc_id = drm_warpper->res->crtcs[0];
    drm_warpper->conn_id = drm_warpper->res->connectors[0];

    ret = drmSetClientCap(drm_warpper->fd, DRM_CLIENT_CAP_UNIVERSAL_PLANES, 1);
    if (ret) {
      log_error("failed to set client cap\n");
      drmModeFreeResources(drm_warpper->res);
      close(drm_warpper->fd);
      return -1;
    }
    drm_warpper->plane_res = drmModeGetPlaneResources(drm_warpper->fd);
    if (!drm_warpper->plane_res) {
        log_error("drmModeGetPlaneResources failed");
        drmModeFreeResources(drm_warpper->res);
        close(drm_warpper->fd);
        return -1;
    }
    log_info("Available Plane Count: %d", drm_warpper->plane_res->count_planes);

    for(uint32_t i = 0; i < 4 && i < drm_warpper->plane_res->count_planes; i++){
        drm_warpper->plane_ids[i] = drm_warpper->plane_res->planes[i];
        if(drm_warpper_discover_plane_props(drm_warpper, i) < 0){
            drmModeFreePlaneResources(drm_warpper->plane_res);
            drmModeFreeResources(drm_warpper->res);
            close(drm_warpper->fd);
            return -1;
        }
    }

    drm_warpper->conn = drmModeGetConnector(drm_warpper->fd, drm_warpper->conn_id);
    if (!drm_warpper->conn || drm_warpper->conn->count_modes == 0) {
        log_error("DRM connector has no usable modes");
        drmModeFreeConnector(drm_warpper->conn);
        drmModeFreePlaneResources(drm_warpper->plane_res);
        drmModeFreeResources(drm_warpper->res);
        close(drm_warpper->fd);
        return -1;
    }

    log_info("Connector Name: %s, %dx%d, Refresh Rate: %d",
        drm_warpper->conn->modes[0].name, drm_warpper->conn->modes[0].vdisplay, drm_warpper->conn->modes[0].hdisplay,
        drm_warpper->conn->modes[0].vrefresh);

    if (drm_warpper_ensure_crtc_active(drm_warpper) < 0) {
        log_error("CRTC bring-up failed, display will not work");
        drmModeFreeConnector(drm_warpper->conn);
        drmModeFreePlaneResources(drm_warpper->plane_res);
        drmModeFreeResources(drm_warpper->res);
        close(drm_warpper->fd);
        return -1;
    }

    drm_warpper->blank.request.type = DRM_VBLANK_RELATIVE;
    drm_warpper->blank.request.sequence = 1;

    pthread_mutex_init(&drm_warpper->commit_mutex, NULL);

    atomic_store(&drm_warpper->thread_running, 1);
    if (pthread_create(&drm_warpper->display_thread, NULL, drm_warpper_display_thread, drm_warpper) != 0) {
        log_error("Failed to create display thread");
        drmModeFreeConnector(drm_warpper->conn);
        drmModeFreePlaneResources(drm_warpper->plane_res);
        drmModeFreeResources(drm_warpper->res);
        close(drm_warpper->fd);
        return -1;
    }
    return 0;
}

int drm_warpper_destroy(drm_warpper_t *drm_warpper){
    // 先停线程再释放资源（原实现先 close fd，线程还在用）
    drm_warpper_close_display_queues(drm_warpper);
    atomic_store(&drm_warpper->thread_running, 0);
    log_info("wait for display thread to finish");
    pthread_join(drm_warpper->display_thread, NULL);
    log_info("display thread finished");

    for(int i = 0; i < 4; i++){
        drm_warpper_destroy_layer(drm_warpper, i);
    }

    drmModeFreeConnector(drm_warpper->conn);
    drmModeFreePlaneResources(drm_warpper->plane_res);
    drmModeFreeResources(drm_warpper->res);
    pthread_mutex_destroy(&drm_warpper->commit_mutex);
    close(drm_warpper->fd);

    return 0;
}

static int drm_warpper_create_buffer_object(int fd,buffer_object_t* bo,int width,int height,drm_warpper_layer_mode_t mode){
    struct drm_mode_create_dumb creq;
    struct drm_mode_map_dumb mreq;
    uint32_t handles[4], pitches[4], offsets[4];
    uint64_t modifiers[4];
    int ret;

    memset(&creq, 0, sizeof(struct drm_mode_create_dumb));
    if(mode == DRM_WARPPER_LAYER_MODE_NV12){
        creq.width = width;
        creq.height = height * 3 / 2;
        creq.bpp = 8;
    }
    else if(mode == DRM_WARPPER_LAYER_MODE_RGB565){
        creq.width = width;
        creq.height = height;
        creq.bpp = 16;
    }
    else if(mode == DRM_WARPPER_LAYER_MODE_ARGB8888){
        creq.width = width;
        creq.height = height;
        creq.bpp = 32;
    }
    else if(mode == DRM_WARPPER_LAYER_MODE_C8){
        creq.width = width;
        creq.height = height;
        creq.bpp = 8;
    }
    else{
        log_error("invalid layer mode");
        return -1;
    }


    ret = drmIoctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, &creq);
    if (ret < 0) {
      log_error("cannot create dumb buffer (%d): %m", errno);
      return -errno;
    }

    memset(&offsets, 0, sizeof(offsets));
    memset(&handles, 0, sizeof(handles));
    memset(&pitches, 0, sizeof(pitches));
    memset(&modifiers, 0, sizeof(modifiers));

    if(mode == DRM_WARPPER_LAYER_MODE_NV12){
        offsets[0] = 0;
        handles[0] = creq.handle;
        pitches[0] = creq.pitch;

        offsets[1] = creq.pitch * height;
        handles[1] = creq.handle;
        pitches[1] = creq.pitch;
    }
    else{
        offsets[0] = 0;
        handles[0] = creq.handle;
        pitches[0] = creq.pitch;
        modifiers[0] = 0;
    }

    if(mode == DRM_WARPPER_LAYER_MODE_NV12){
#if EPASS_PLATFORM_F1C
        modifiers[0] = modifiers[1] = DRM_FORMAT_MOD_ALLWINNER_TILED;
        ret = drmModeAddFB2WithModifiers(fd, width, height, DRM_FORMAT_NV12, handles,
                                     pitches, offsets, modifiers, &bo->fb_id,
                                     DRM_MODE_FB_MODIFIERS);
#else
        ret = drmModeAddFB2(fd, width, height, DRM_FORMAT_NV12, handles,
                            pitches, offsets, &bo->fb_id, 0);
#endif
    }
    else if(mode == DRM_WARPPER_LAYER_MODE_RGB565){
        ret = drmModeAddFB2(fd, width, height, DRM_FORMAT_RGB565, handles, pitches, offsets,&bo->fb_id, 0);
    }
    else if(mode == DRM_WARPPER_LAYER_MODE_ARGB8888){
        ret = drmModeAddFB2(fd, width, height, DRM_FORMAT_ARGB8888, handles, pitches, offsets,&bo->fb_id, 0);
    }
    else if(mode == DRM_WARPPER_LAYER_MODE_C8){
        ret = drmModeAddFB2(fd, width, height, DRM_FORMAT_C8, handles, pitches, offsets,&bo->fb_id, 0);
    }

    if (ret) {
      log_error("drmModeAddFB2 return err %d", ret);
      return -1;
    }

    /* prepare buffer for memory mapping */
    memset(&mreq, 0, sizeof(mreq));
    mreq.handle = creq.handle;
    ret = drmIoctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &mreq);
    if (ret) {
      log_error("1st cannot map dumb buffer (%d): %m\n", errno);
      return -1;
    }
    /* perform actual memory mapping */
    bo->vaddr = mmap(0, creq.size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, mreq.offset);

    if (bo->vaddr == MAP_FAILED) {
        log_error("2nd cannot mmap dumb buffer (%d): %m\n", errno);
      return -1;
    }

    bo->handle = creq.handle;
    bo->pitch = creq.pitch;
    bo->size = creq.size;

    return 0;
}


int drm_warpper_init_layer(drm_warpper_t *drm_warpper,int layer_id,int width,int height,drm_warpper_layer_mode_t mode){

    layer_t* layer = &drm_warpper->layer[layer_id];
    int ret;

    ret = spsc_bq_init(&layer->display_queue, 16);
    if(ret < 0){
        log_error("failed to initialize display queue");
        return -1;
    }
    // 必须 ≥ 全部在飞帧 item 数：push 是阻塞语义，容量不足会让显示线程卡在
    // drain 中途(而解码侧正等它回收槽位 = 死锁)。video 层上限 = capture 预算
    // 最宽的一档 + 平滑储备 + 跨会话残留的 curr，跟着 config.h 的宏走，
    // 免得预算调大后这里对不上账
    ret = spsc_bq_init(&layer->free_queue,
                       VDEC_CAPTURE_BUF_MAX_SMALL + MP_SMOOTH_BUFS_MAX + 4);
    if(ret < 0){
        log_error("failed to initialize free queue");
        return -1;
    }

    layer->mode = mode;
    layer->used = true;
    layer->width = width;
    layer->height = height;

    layer->curr_item = NULL;
    layer->needs_full_mount = false;

    return 0;
}

int drm_warpper_destroy_layer(drm_warpper_t *drm_warpper,int layer_id){
    layer_t* layer = &drm_warpper->layer[layer_id];
    if(!layer->used){
        return 0;
    }
    drm_warpper_cancel_controls(&layer->display_queue);
    spsc_bq_destroy(&layer->display_queue);
    spsc_bq_destroy(&layer->free_queue);
    layer->used = false;
    return 0;
}

int drm_warpper_allocate_buffer_sized(drm_warpper_t *drm_warpper,int layer_id,int width,int height,buffer_object_t *buf){
    int ret;
    layer_t* layer = &drm_warpper->layer[layer_id];
    buf->width = width;
    buf->height = height;
    ret = drm_warpper_create_buffer_object(drm_warpper->fd, buf, width, height, layer->mode);
    if(ret < 0){
        log_error("failed to allocate buffer");
        return -1;
    }
    return 0;
}

int drm_warpper_allocate_buffer(drm_warpper_t *drm_warpper,int layer_id,buffer_object_t *buf){
    layer_t* layer = &drm_warpper->layer[layer_id];
    return drm_warpper_allocate_buffer_sized(drm_warpper, layer_id, layer->width, layer->height, buf);
}

int drm_warpper_free_buffer(drm_warpper_t *drm_warpper,int layer_id,buffer_object_t *buf){
    struct drm_mode_destroy_dumb destroy;

    memset(&destroy, 0, sizeof(struct drm_mode_destroy_dumb));

    drmModeRmFB(drm_warpper->fd, buf->fb_id);
    munmap(buf->vaddr, buf->size);

    destroy.handle = buf->handle;
    drmIoctl(drm_warpper->fd, DRM_IOCTL_MODE_DESTROY_DUMB, &destroy);

    return 0;
}

int drm_warpper_import_dmabuf_fb(drm_warpper_t *drm_warpper,int dmabuf_fd,int width,int height,int pitch,int uv_offset,uint32_t *fb_id,uint32_t *gem_handle){
    uint32_t handle = 0;
    uint32_t handles[4] = {0}, pitches[4] = {0}, offsets[4] = {0};
    uint64_t modifiers[4] = {0};
    int ret;

    ret = drmPrimeFDToHandle(drm_warpper->fd, dmabuf_fd, &handle);
    if(ret < 0){
        log_error("drmPrimeFDToHandle failed %s(%d)", strerror(errno), errno);
        return -1;
    }

    handles[0] = handles[1] = handle;
    pitches[0] = pitches[1] = pitch;
    offsets[0] = 0;
    offsets[1] = uv_offset;

    // tile 与否必须跟 cedrus CAPTURE 的实际排布一致，见 vdec_v4l2.h 的
    // VDEC_CAP_PIXFMT（两边同由 EPASS_PLATFORM_F1C 推导）
#if EPASS_PLATFORM_F1C
    modifiers[0] = modifiers[1] = DRM_FORMAT_MOD_ALLWINNER_TILED;
    ret = drmModeAddFB2WithModifiers(drm_warpper->fd, width, height,
                                     DRM_FORMAT_NV12, handles, pitches,
                                     offsets, modifiers, fb_id,
                                     DRM_MODE_FB_MODIFIERS);
#else
    // linear 走不带 modifier 的 AddFB2：驱动即便没实现 format_mod_supported
    // (IN_FORMATS 里 NV12 只有 LINEAR 就是这种)也认，带上 DRM_MODE_FB_MODIFIERS
    // 反而会被 core 的 modifier 校验拒掉
    (void)modifiers;
    ret = drmModeAddFB2(drm_warpper->fd, width, height, DRM_FORMAT_NV12,
                        handles, pitches, offsets, fb_id, 0);
#endif
    if(ret < 0){
        log_error("import dmabuf AddFB2 failed %s(%d)", strerror(errno), errno);
        struct drm_gem_close gc = { .handle = handle };
        drmIoctl(drm_warpper->fd, DRM_IOCTL_GEM_CLOSE, &gc);
        return -1;
    }
    if(gem_handle)
        *gem_handle = handle;
    return 0;
}

int drm_warpper_rm_fb(drm_warpper_t *drm_warpper,uint32_t fb_id,uint32_t gem_handle){
    int ret = drmModeRmFB(drm_warpper->fd, fb_id);
    // prime 导入的 GEM handle 是独立引用，不 close 会一直 pin 住 dmabuf
    // 背后的 CMA——REQBUFS(0) 也还不回去，反复 play/stop 几次就把 CMA 吃光
    if(gem_handle){
        struct drm_gem_close gc = { .handle = gem_handle };
        drmIoctl(drm_warpper->fd, DRM_IOCTL_GEM_CLOSE, &gc);
    }
    return ret;
}

int drm_warpper_set_layer_geometry(drm_warpper_t *drm_warpper,int layer_id,int x,int y,int src_w,int src_h,int dst_w,int dst_h){
    layer_t* layer = &drm_warpper->layer[layer_id];

    layer->geo_x = (int16_t)x;
    layer->geo_y = (int16_t)y;
    layer->geo_src_w = src_w;
    layer->geo_src_h = src_h;
    layer->geo_dst_w = dst_w;
    layer->geo_dst_h = dst_h;
    layer->needs_full_mount = true;
    return 0;
}

int drm_warpper_disable_layer_sync(drm_warpper_t *drm_warpper,int layer_id){
    plane_prop_ids_t *p = &drm_warpper->plane_props[layer_id];
    uint32_t plane_id = drm_warpper->plane_ids[layer_id];
    drmModeAtomicReq *req;
    int ret;

    req = drmModeAtomicAlloc();
    if(!req)
        return -1;
    drmModeAtomicAddProperty(req, plane_id, p->crtc_id, 0);
    drmModeAtomicAddProperty(req, plane_id, p->fb_id, 0);

    pthread_mutex_lock(&drm_warpper->commit_mutex);
    ret = drmModeAtomicCommit(drm_warpper->fd, req, 0, NULL);
    pthread_mutex_unlock(&drm_warpper->commit_mutex);
    drmModeAtomicFree(req);

    if(ret < 0)
        log_error("disable plane commit err %s(%d)", strerror(errno), errno);
    else
        drm_warpper->layer[layer_id].needs_full_mount = true;
    return ret;
}


// 通用挂载:src 矩形(0,0,src_w,src_h)从 buf 左上角裁,dst 矩形(x,y,dst_w,dst_h)是屏幕显示区。
//   src==dst        -> 1:1
//   src<dst / src>dst -> DEFE frontend 硬件缩放(仅 NV12 video 层;DEBE 无 scaler)
//   src_w<buf->width -> 裁掉右侧对齐 padding
// 三者可组合:如 src=(360,720) dst=(720,H) 即"先裁左 360 再放大到 720"。
// 同步 atomic commit(首挂即启用 plane;CRTC 开机已 active,无需 ALLOW_MODESET)
int drm_warpper_mount_layer_rect(drm_warpper_t *drm_warpper,int layer_id,int x,int y,buffer_object_t *buf,
                                 int src_w,int src_h,int dst_w,int dst_h){
    plane_prop_ids_t *p = &drm_warpper->plane_props[layer_id];
    uint32_t plane_id = drm_warpper->plane_ids[layer_id];
    drmModeAtomicReq *req;
    int ret;

    req = drmModeAtomicAlloc();
    if(!req){
        log_error("drmModeAtomicAlloc failed");
        return -1;
    }

    drmModeAtomicAddProperty(req, plane_id, p->crtc_id, drm_warpper->crtc_id);
    drmModeAtomicAddProperty(req, plane_id, p->fb_id, buf->fb_id);
    drmModeAtomicAddProperty(req, plane_id, p->src_x, 0);
    drmModeAtomicAddProperty(req, plane_id, p->src_y, 0);
    drmModeAtomicAddProperty(req, plane_id, p->src_w, (uint64_t)src_w << 16);
    drmModeAtomicAddProperty(req, plane_id, p->src_h, (uint64_t)src_h << 16);
    drmModeAtomicAddProperty(req, plane_id, p->crtc_x, (uint64_t)(int64_t)x);
    drmModeAtomicAddProperty(req, plane_id, p->crtc_y, (uint64_t)(int64_t)y);
    drmModeAtomicAddProperty(req, plane_id, p->crtc_w, dst_w);
    drmModeAtomicAddProperty(req, plane_id, p->crtc_h, dst_h);

    // 显式钉死 z-order = layer_id：UI(2) 在最上，overlay(1) 居中，video(0) 最底。
    // sun4i DEBE 两级合成——先按 alpha 把各层分到 2 个 pipe(遇带 alpha 的层就抬
    // 到高 pipe)，再做 pipe 间混合。三层里只有 overlay 是 ARGB 带 alpha。zpos 正确
    // (video<overlay<UI)时 pipe0={video},pipe1={overlay,UI},UI 盖 overlay；若 UI 的
    // 归一化 zpos 掉到 overlay 之下，overlay 会独占高 pipe 反盖 UI。不设 zpos 就全
    // 靠驱动 reset 默认值，是这次 overlay 盖 UI 的根因。
    if(p->zpos)
        drmModeAtomicAddProperty(req, plane_id, p->zpos, (uint64_t)layer_id);

    pthread_mutex_lock(&drm_warpper->commit_mutex);
    ret = drmModeAtomicCommit(drm_warpper->fd, req, 0, NULL);
    pthread_mutex_unlock(&drm_warpper->commit_mutex);
    drmModeAtomicFree(req);

    if (ret < 0)
        log_error("mount atomic commit err %s(%d)", strerror(errno), errno);
    return ret;
}

int drm_warpper_mount_layer(drm_warpper_t *drm_warpper,int layer_id,int x,int y,buffer_object_t *buf){
    return drm_warpper_mount_layer_rect(drm_warpper, layer_id, x, y, buf, buf->width, buf->height, buf->width, buf->height);
}

int drm_warpper_set_palette(drm_warpper_t *drm_warpper,const uint32_t pal[256]){
    (void)drm_warpper; // sysfs 接口与 DRM master 无关
    int fd = open(PALETTE_SYSFS_PATH, O_WRONLY);
    if(fd < 0){
        log_error("open %s failed: %m", PALETTE_SYSFS_PATH);
        return -1;
    }
    ssize_t n = write(fd, pal, 256 * sizeof(uint32_t));
    close(fd);
    if(n != 256 * sizeof(uint32_t)){
        log_error("palette write %zd/1024: %m", n);
        return -1;
    }
    return 0;
}
