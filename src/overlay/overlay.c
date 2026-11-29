#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <unistd.h>

#include "overlay/overlay.h"
#include "overlay/opinfo.h"
#include "config.h"
#include "ui_metrics.h"
#include "driver/drm_warpper.h"
#include "utils/log.h"
#include "utils/misc.h"
#include "utils/compat.h"
#include "utils/timer.h"
#include "render/layer_animation.h"
#include "utils/stb_image.h"


int load_img_assets(char *image_path, uint32_t** addr,int* w,int* h){
    int c;

    if(strlen(image_path) == 0){
        *w = 0;
        *h = 0;
        *addr = NULL;
        return 0;
    }

    uint8_t* pixdata = stbi_load(image_path, w, h, &c, 4);
    if(!pixdata){
        log_error("failed to load image: %s", image_path);
        *w = 0;
        *h = 0;
        *addr = NULL;
        return -1;
    }
    *addr = malloc((*w) * (*h) * 4);
    if(!*addr){
        log_error("failed to malloc memory: %s", image_path);
        stbi_image_free(pixdata);
        pixdata = NULL;
        *w = 0;
        *h = 0;
        *addr = NULL;
        return -1;
    }
    for(int y = 0; y < (*h); y++){
        for(int x = 0; x < (*w); x++){
            uint32_t bgra_pixel = *((uint32_t *)(pixdata) + x + y * (*w));
            uint32_t rgb_pixel = (bgra_pixel & 0x000000FF) << 16 | (bgra_pixel & 0x0000FF00) | (bgra_pixel & 0x00FF0000) >> 16 | (bgra_pixel & 0xFF000000);
            *((uint32_t *)(*addr) + x + y * (*w)) = rgb_pixel;
        }
    }
    stbi_image_free(pixdata);
    pixdata = NULL;
    return 0;
}

uint64_t get_us(void){
    return get_mono_us();
}


// 我们向普瑞塞斯(timer)承诺了一切操作都会尽快完成，也就是说，定时器回调正在运行的时候，不应该再次触发定时器回调。
// 因此，在overlay层进行的一切耗时操作，都需要通过worker来完成
void* overlay_worker_thread(void* arg){
    overlay_t* overlay = (overlay_t*)arg;
    overlay_worker_t* worker = &overlay->worker;
    log_info("==> Overlay Worker Thread Started!");
    while(atomic_load(&worker->running)){
        pthread_mutex_lock(&worker->mutex);

        while(!worker->pending && atomic_load(&worker->running)){
            pthread_cond_wait(&worker->cond, &worker->mutex);
        }
        if(!atomic_load(&worker->running)){
            pthread_mutex_unlock(&worker->mutex);
            break;
        }

        worker->pending = 0;
        worker->in_progress = 1;
        // 在锁内领取旧计数，绘制期间新增的跳帧留给下一次，避免与 timer 写入竞争。
        int processed_skipped_frame = worker->skipped_frames;
        worker->skipped_frames = 0;
        void (*func)(void *, int) = worker->func;
        void *userdata = worker->userdata;

        pthread_mutex_unlock(&worker->mutex);

        // 不要持锁干耗时操作，否则堵塞prts_timer
        pthread_mutex_lock(&overlay->foreground_lock);
        func(userdata, processed_skipped_frame);
        pthread_cond_broadcast(&overlay->worker_done);
        pthread_mutex_unlock(&overlay->foreground_lock);

        pthread_mutex_lock(&worker->mutex);
        worker->in_progress = 0;
        pthread_mutex_unlock(&worker->mutex);
    }

    log_info("==> Overlay Worker Thread Ended!");
    return NULL;
}

void overlay_worker_schedule(overlay_t* overlay,void (*func)(void *userdata,int skipped_frames),void* userdata){
    overlay_worker_t* worker = &overlay->worker;
    pthread_mutex_lock(&worker->mutex);
    if(!worker->in_progress){
        worker->pending = 1;
        worker->func = func;
        worker->userdata = userdata;
        pthread_cond_signal(&worker->cond);
    }
    else{
        log_debug("overlay worker can't keep up... dropping task");
        worker->skipped_frames++;
    }
    pthread_mutex_unlock(&worker->mutex);
}

void overlay_worker_schedule_latest(overlay_t* overlay,void (*func)(void *userdata,int skipped_frames),void* userdata){
    overlay_worker_t* worker=&overlay->worker;
    pthread_mutex_lock(&worker->mutex);
    if(!worker->in_progress){
        worker->pending=1;
        worker->func=func;
        worker->userdata=userdata;
        pthread_cond_signal(&worker->cond);
    } else if(worker->func==func && worker->userdata==userdata){
        // 只保留同一动画的一次最新更新，不改动正在执行的函数和参数。
        if(worker->pending) worker->skipped_frames++;
        worker->pending=1;
    } else {
        worker->skipped_frames++;
    }
    pthread_mutex_unlock(&worker->mutex);
}

int overlay_init(overlay_t* overlay,drm_warpper_t* drm_warpper,layer_animation_t* layer_animation){

    if(drm_warpper_allocate_buffer(drm_warpper, DRM_WARPPER_LAYER_OVERLAY, &overlay->overlay_buf))
        return -1;

    // fbdraw 全家假设 stride == width。C8 下 pitch=360B,若内核把 dumb buffer
    // pitch 对齐到别的值会整屏错位,显式核对(8888 的 1440B 天然对齐,老路径不受影响)
    if(overlay->overlay_buf.pitch != OVERLAY_WIDTH * OVERLAY_BPP){
        log_error("overlay pitch mismatch: got %u, expect %d",
                  overlay->overlay_buf.pitch, OVERLAY_WIDTH * OVERLAY_BPP);
    }

    memset(overlay->overlay_buf.vaddr, 0, OVERLAY_BUF_BYTES);

    if(drm_warpper_mount_layer(drm_warpper, DRM_WARPPER_LAYER_OVERLAY, OVERLAY_WIDTH, 0, &overlay->overlay_buf)){
        drm_warpper_free_buffer(drm_warpper, DRM_WARPPER_LAYER_OVERLAY, &overlay->overlay_buf);
        return -1;
    }

    overlay->drm_warpper = drm_warpper;
    overlay->layer_animation = layer_animation;
    pthread_mutex_init(&overlay->foreground_lock, NULL);
    pthread_cond_init(&overlay->worker_done, NULL);
    pthread_mutex_init(&overlay->worker.mutex, NULL);
    pthread_cond_init(&overlay->worker.cond, NULL);

    atomic_store(&overlay->worker.running, 1);
    if (pthread_create(&overlay->worker.thread, NULL, overlay_worker_thread, overlay) != 0) {
        log_error("Failed to create overlay worker thread");
        atomic_store(&overlay->worker.running, 0);
        drm_warpper_free_buffer(drm_warpper, DRM_WARPPER_LAYER_OVERLAY, &overlay->overlay_buf);
        return -1;
    }

    log_info("==> Overlay Initalized!");
    return 0;
}

int overlay_destroy(overlay_t* overlay){
    pthread_mutex_lock(&overlay->worker.mutex);
    atomic_store(&overlay->worker.running, 0);
    pthread_cond_signal(&overlay->worker.cond);
    pthread_mutex_unlock(&overlay->worker.mutex);
    pthread_join(overlay->worker.thread, NULL);
    layer_animation_invalidate(overlay->layer_animation, DRM_WARPPER_LAYER_OVERLAY);
    drm_warpper_flush_layer(overlay->drm_warpper, DRM_WARPPER_LAYER_OVERLAY);
    drm_warpper_free_buffer(overlay->drm_warpper, DRM_WARPPER_LAYER_OVERLAY, &overlay->overlay_buf);
    return 0;
}


// 素材归调用者所有，只有 worker 确认不会再次引用它，调用者才能卸载干员。
void overlay_abort(overlay_t* overlay){
    pthread_mutex_lock(&overlay->foreground_lock);
    overlay_opinfo_forget_locked(overlay);
    if(!overlay->overlay_used && !overlay->overlay_timer_handle){
        pthread_mutex_unlock(&overlay->foreground_lock);
        return;
    }
    overlay->overlay_used = 0;
    if(!overlay->ui_owned) layer_animation_ease_in_out_move(
        overlay->layer_animation, 
        DRM_WARPPER_LAYER_OVERLAY,
        0, 0, 
        0, OVERLAY_HEIGHT, 
        UI_LAYER_ANIMATION_DURATION, 0
    );

    overlay->request_abort = 1;
    while(overlay->overlay_timer_handle){
        pthread_cond_wait(&overlay->worker_done, &overlay->foreground_lock);
    }
    pthread_mutex_unlock(&overlay->foreground_lock);
}

static bool hide_overlay_locked(overlay_t *overlay){
    static const unsigned remaining[] = {192, 128, 64, 24, 0};
    drm_warpper_t *drm = overlay->drm_warpper;
    const int plane = DRM_WARPPER_LAYER_OVERLAY;
    int x, y, alpha;
    // 排在最后一次旧动画写入之后读取姿态，半途打断入场时不会跳回正中央。
    layer_animation_invalidate(overlay->layer_animation, plane);
    if(drm_warpper_flush_layer(drm, plane) != 0 ||
       drm_warpper_get_layer_pose(drm, plane, &x, &y, &alpha) != 0)
        return false;
    if(alpha == 0 || x <= -OVERLAY_WIDTH || x >= SCREEN_WIDTH ||
       y <= -OVERLAY_HEIGHT || y >= SCREEN_HEIGHT)
        return drm_warpper_set_layer_pose(drm, plane, x, y, 0, true) == 0;
    for(size_t i = 0; i < sizeof(remaining) / sizeof(remaining[0]); ++i){
        int weight = remaining[i];
        int next_x = x - S(16) * (255 - weight) / 255;
        if(drm_warpper_set_layer_pose(drm, plane, next_x, y, alpha * weight / 255, true) != 0){
            if(i && drm_warpper_set_layer_pose(drm, plane, x, y, alpha, true) != 0)
                log_warn("could not restore the overlay pose after interrupted hide");
            return false;
        }
    }
    return true;
}

bool overlay_handoff_reveal_locked(overlay_t *overlay){
    static const unsigned opacity[] = {48, 112, 176, 224, 255};
    for(size_t i = 0; i < sizeof(opacity) / sizeof(opacity[0]); ++i){
        int alpha = opacity[i];
        int x = -S(16) * (255 - alpha) / 255;
        if(drm_warpper_set_layer_pose(overlay->drm_warpper, DRM_WARPPER_LAYER_OVERLAY,
                                     x, 0, alpha, true) != 0){
            // 完整帧已就绪；瞬时失败时直接收敛到目标姿态。
            return drm_warpper_set_layer_pose(overlay->drm_warpper, DRM_WARPPER_LAYER_OVERLAY,
                                              0, 0, 255, true) == 0;
        }
    }
    return true;
}

bool overlay_ui_acquire(overlay_t *overlay){
    pthread_mutex_lock(&overlay->foreground_lock);
    if(!overlay->ui_owned){
        if(!hide_overlay_locked(overlay)){
            pthread_mutex_unlock(&overlay->foreground_lock);
            return false;
        }
        overlay->ui_owned = true;
        overlay->foreground_generation++;
    }
    pthread_mutex_unlock(&overlay->foreground_lock);
    return true;
}

bool overlay_ui_release(overlay_t *overlay){
    pthread_mutex_lock(&overlay->foreground_lock);
    if(overlay->ui_owned){
        layer_animation_invalidate(overlay->layer_animation, DRM_WARPPER_LAYER_OVERLAY);
        if(drm_warpper_flush_layer(overlay->drm_warpper, DRM_WARPPER_LAYER_OVERLAY) != 0){
            pthread_mutex_unlock(&overlay->foreground_lock);
            return false;
        }
        overlay->ui_owned = false;
        if(!overlay_opinfo_restore_locked(overlay)){
            overlay->ui_owned = true;
            if(drm_warpper_set_layer_pose(overlay->drm_warpper, DRM_WARPPER_LAYER_OVERLAY,
                                          0, OVERLAY_HEIGHT, 0, true) != 0)
                log_warn("could not re-hide the overlay after failed handoff");
            pthread_mutex_unlock(&overlay->foreground_lock);
            return false;
        }
    }
    pthread_mutex_unlock(&overlay->foreground_lock);
    return true;
}
