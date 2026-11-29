#pragma once
#include "driver/drm_warpper.h"
#include <errno.h>
#include <stdlib.h>

typedef struct {
    pthread_mutex_t mutex;
    pthread_cond_t cond;
    bool done;
    int result;
} drm_warpper_fence_t;

static void drm_warpper_fence_signal(drm_warpper_fence_t *fence, int result)
{
    if (!fence) return;
    pthread_mutex_lock(&fence->mutex);
    fence->result = result;
    fence->done = true;
    pthread_cond_signal(&fence->cond);
    pthread_mutex_unlock(&fence->mutex);
}

static int drm_warpper_submit_control(drm_warpper_t *w, int layer_id, drm_warpper_item_type_t type,
                                      int x, int y, int alpha, bool wait,
                                      bool running, pthread_t display_thread)
{
    if (!running) return -EPIPE;
    if (layer_id < 0 || layer_id >= 4 || !w->layer[layer_id].used ||
        x < INT16_MIN || x > INT16_MAX || y < INT16_MIN || y > INT16_MAX ||
        alpha < 0 || alpha > 255)
        return -EINVAL;

    bool consumer = pthread_equal(pthread_self(), display_thread);
    if (consumer && wait) return -EDEADLK;
    spsc_bq_t *queue = &w->layer[layer_id].display_queue;
    drm_warpper_queue_item_t item = {.type = type, .x = x, .y = y, .alpha = alpha};
    if (!wait) {
        drm_warpper_queue_item_t *queued = malloc(sizeof(*queued));
        if (!queued) return -ENOMEM;
        *queued = item;
        queued->on_heap = true;
        int ret = consumer ? spsc_bq_try_push(queue, queued) : spsc_bq_push(queue, queued);
        if (ret) free(queued);
        return -ret;
    }

    /* 同步项由调用栈持有，提交该项的同一轮呈现完成后才唤醒。 */
    drm_warpper_fence_t fence = {0};
    int ret = pthread_mutex_init(&fence.mutex, NULL);
    if (ret) return -ret;
    ret = pthread_cond_init(&fence.cond, NULL);
    if (ret) {
        pthread_mutex_destroy(&fence.mutex);
        return -ret;
    }
    item.userdata = &fence;
    ret = -spsc_bq_push(queue, &item);
    if (!ret) {
        pthread_mutex_lock(&fence.mutex);
        while (!fence.done) pthread_cond_wait(&fence.cond, &fence.mutex);
        ret = fence.result;
        pthread_mutex_unlock(&fence.mutex);
    }
    pthread_cond_destroy(&fence.cond);
    pthread_mutex_destroy(&fence.mutex);
    return ret;
}

static void drm_warpper_close_display_queues(drm_warpper_t *w)
{
    for (int i = 0; i < 4; ++i)
        if (w->layer[i].used) spsc_bq_close(&w->layer[i].display_queue);
}

/* 显示线程退出时，未进入最后一次呈现的同步项仍需唤醒其调用者。 */
static void drm_warpper_cancel_controls(spsc_bq_t *queue)
{
    drm_warpper_queue_item_t *item;
    while (spsc_bq_try_pop(queue, (void **)&item) == 0) {
        if (item->type == DRM_WARPPER_ITEM_FLIP_FB) continue;
        drm_warpper_fence_t *fence = NULL;
        if (item->type == DRM_WARPPER_ITEM_SET_POSE || item->type == DRM_WARPPER_ITEM_FENCE)
            fence = item->userdata;
        if (item->on_heap) free(item);
        drm_warpper_fence_signal(fence, -ECANCELED);
    }
}
