#include "overlay/spine.h"
#include "utils/log.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <math.h>

static pthread_mutex_t control_lock = PTHREAD_MUTEX_INITIALIZER;
static overlay_spine_status_t published;
static unsigned accepting_token, pending_token;

bool overlay_spine_interact(void) {
    pthread_mutex_lock(&control_lock);
    bool accepted = accepting_token && published.active && published.interactive;
    if (accepted) pending_token = accepting_token;
    pthread_mutex_unlock(&control_lock);
    return accepted;
}

void overlay_spine_status(overlay_spine_status_t *status) {
    if (!status) return;
    pthread_mutex_lock(&control_lock);
    *status = published;
    status->pending |= accepting_token && pending_token == accepting_token;
    pthread_mutex_unlock(&control_lock);
}

static void clear_control(void) {
    pthread_mutex_lock(&control_lock);
    accepting_token = pending_token = 0;
    memset(&published, 0, sizeof(published));
    pthread_mutex_unlock(&control_lock);
}

#if EPASS_ENABLE_SPINE && OVERLAY_USE_C8
#include "spine/spine_c8.h"
#include "spine/spine_playback.h"
#include "render/c8pal.h"

typedef struct {
    overlay_t *overlay;
    olopinfo_params_t params;
    spine_c8_t *renderer;
    atomic_int active;
    uint64_t start, report_start, pose_us, draw_us, copy_us, frames, skipped;
    uint64_t geometry_us, raster_us, clear_us, rvv_spans;
    uint64_t samples[3][256];
    unsigned sample_count;
    bool finished;
    enum { SPINE_DIRTY, SPINE_FIRST_FRAME, SPINE_RESTORE_FRAME, SPINE_RETRY_RESTORE } refresh;
    spine_playback_t playback;
} spine_overlay_t;

static spine_overlay_t state;
static atomic_uint generation;

static bool present(spine_overlay_t *s, bool enter){
    overlay_t *o = s->overlay;
    spine_c8_rect_t r = spine_c8_dirty(s->renderer);
    bool restore = s->refresh == SPINE_RESTORE_FRAME || s->refresh == SPINE_RETRY_RESTORE;
    if(s->refresh == SPINE_RETRY_RESTORE &&
       drm_warpper_set_layer_pose(o->drm_warpper, DRM_WARPPER_LAYER_OVERLAY,
                                  0, OVERLAY_HEIGHT, 0, true) != 0)
        return false;
    if(s->refresh != SPINE_DIRTY){
        c8pal_write_range(0, spine_c8_palette(s->renderer), 255);
        if(!c8pal_commit() && restore) return false;
        r = (spine_c8_rect_t){0, 0, OVERLAY_WIDTH, OVERLAY_HEIGHT};
    }
    const uint8_t *pixels = spine_c8_pixels(s->renderer);
    for(int y = r.y; y < r.y + r.h; y++)
        memcpy((uint8_t *)o->overlay_buf.vaddr + (size_t)y * o->overlay_buf.pitch + r.x,
               pixels + (size_t)y * OVERLAY_WIDTH + r.x, r.w);
    if(restore){
        if(!overlay_handoff_reveal_locked(o)){
            s->refresh = SPINE_RETRY_RESTORE;
            return false;
        }
    } else if(s->refresh != SPINE_DIRTY){
        drm_warpper_set_layer_coord(o->drm_warpper, DRM_WARPPER_LAYER_OVERLAY, 0, enter ? OVERLAY_HEIGHT : 0);
        drm_warpper_set_layer_alpha(o->drm_warpper, DRM_WARPPER_LAYER_OVERLAY, 255);
        if(enter) layer_animation_ease_in_out_move(o->layer_animation, DRM_WARPPER_LAYER_OVERLAY,
            0, OVERLAY_HEIGHT, 0, 0, s->params.duration > 0 ? s->params.duration : 1000000, 0);
    }
    s->refresh = SPINE_DIRTY;
    return true;
}

bool overlay_spine_restore_locked(overlay_t *overlay){
    if(!atomic_load(&state.active) || state.overlay != overlay) return true;
    state.refresh = SPINE_RESTORE_FRAME;
    if(state.finished && state.renderer) return present(&state, false);
    return true;
}

static int frame_interval_us(void) {
    const char *value = getenv("EPASS_SPINE_FPS");
    if (!value || !*value) return OVERLAY_ANIMATION_STEP_TIME;
    char *end;
    long fps = strtol(value, &end, 10);
    if (*end || fps < 1 || fps > 60) {
        log_warn("spine: invalid EPASS_SPINE_FPS=%s, using default", value);
        return OVERLAY_ANIMATION_STEP_TIME;
    }
    return (1000000 + fps / 2) / fps;
}

static const char *action_name(const spine_overlay_t *s, spine_action_t action) {
    switch (action) {
    case SPINE_START: return s->params.spine_start_animation;
    case SPINE_SPECIAL: return s->params.spine_special_animation;
    case SPINE_INTERACT: return s->params.spine_interact_animation;
    default: return s->params.spine_animation;
    }
}

static void publish_status(spine_overlay_t *s, float time, unsigned token) {
    pthread_mutex_lock(&control_lock);
    published.active = true;
    published.interactive = s->params.spine_behavior &&
        s->playback.config.duration[SPINE_INTERACT] > 0;
    published.pending = s->params.spine_behavior && s->playback.pending;
    snprintf(published.animation, sizeof(published.animation), "%s", spine_c8_animation(s->renderer));
    published.duration = spine_c8_duration(s->renderer);
    published.time = s->params.spine_behavior && s->playback.action == SPINE_IDLE ?
        fmodf(time, published.duration) : time;
    published.transitions = s->playback.transitions;
    published.interactions = s->playback.interactions;
    accepting_token = published.interactive ? token : 0;
    pthread_mutex_unlock(&control_lock);
}

static int compare_us(const void *a, const void *b) {
    uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
    return (x>y)-(x<y);
}

static void cleanup(spine_overlay_t *s) {
    clear_control();
    atomic_store(&s->active, 0);
    prts_timer_cancel(s->overlay->overlay_timer_handle);
    spine_c8_close(s->renderer);
    s->renderer = NULL;
    s->refresh = SPINE_DIRTY;
    s->overlay->overlay_timer_handle = 0;
}

static void worker(void *userdata, int skipped) {
    spine_overlay_t *s = &state;
    if (!atomic_load(&s->active) || (unsigned)(uintptr_t)userdata != atomic_load(&generation)) return;
    overlay_t *o = s->overlay;
    if (o->request_abort) { cleanup(s); return; }
    bool first = !s->renderer;
    if (first) {
        char error[512];
        uint64_t before = spine_c8_now_us();
        s->renderer = spine_c8_open(s->params.spine_path, OVERLAY_WIDTH, OVERLAY_HEIGHT, error, sizeof(error));
        if (!s->renderer) { log_error("spine: %s", error); cleanup(s); return; }
        if (s->params.spine_animation[0] &&
            spine_c8_select_animation(s->renderer, s->params.spine_animation, 0)) {
            log_error("spine: requested animation is not retained in prepared package");
            cleanup(s); return;
        }
        if (o->request_abort) { cleanup(s); return; }
        s->start = s->report_start = spine_c8_now_us();
        if (s->params.spine_behavior) {
            spine_playback_config_t config = {.speed=s->params.spine_speed,
                .special_cooldown=s->params.spine_special_cooldown,
                .special_probability=s->params.spine_special_probability};
            for (int i=0;i<SPINE_ACTION_COUNT;i++) {
                float duration = spine_c8_animation_duration(s->renderer, action_name(s, i));
                config.duration[i] = duration > 0 ? duration : 0;
                if (i != SPINE_IDLE && action_name(s, i)[0] && duration < 0)
                    log_info("spine: optional animation %s unavailable", action_name(s, i));
            }
            if (spine_playback_init(&s->playback, &config, s->start/1000000.,
                                    (uint32_t)s->start ^ atomic_load(&generation)) ||
                spine_c8_select_animation(s->renderer, action_name(s, s->playback.action), 0)) {
                log_error("spine: behavior requires a retained Idle with positive duration");
                cleanup(s); return;
            }
        }
        log_info("spine: loaded %s in %.1fms, retained=%d buffers=%zu (runtime excluded)",
                 spine_c8_animation(s->renderer), (spine_c8_now_us()-before)/1000.,
                 spine_c8_animation_count(s->renderer), spine_c8_buffer_bytes(s->renderer));
    }
    if (s->finished) {
        if (!o->ui_owned && s->refresh != SPINE_DIRTY) present(s, false);
        return;
    }
    double now_seconds = spine_c8_now_us()/1000000.;
    float time = (now_seconds-s->start/1000000.) * s->params.spine_speed;
    bool loop = s->params.spine_loop;
    if (s->params.spine_behavior) {
        pthread_mutex_lock(&control_lock);
        bool interact = pending_token == (unsigned)(uintptr_t)userdata;
        pending_token = 0;
        pthread_mutex_unlock(&control_lock);
        if (spine_playback_step(&s->playback, now_seconds, interact)) {
            const char *next = action_name(s, s->playback.action);
            log_info("spine: animation %s -> %s, interactions=%llu transitions=%llu",
                spine_c8_animation(s->renderer), next,
                (unsigned long long)s->playback.interactions,
                (unsigned long long)s->playback.transitions);
            if (spine_c8_select_animation(s->renderer, next, .2f*s->params.spine_speed)) {
                log_error("spine: animation switch failed"); cleanup(s); return;
            }
        }
        time = spine_playback_time(&s->playback, now_seconds);
        loop = s->playback.action == SPINE_IDLE;
    } else if (!loop && time >= spine_c8_duration(s->renderer)) {
        time = spine_c8_duration(s->renderer);
    }
    if(o->ui_owned){
        publish_status(s, time, (unsigned)(uintptr_t)userdata);
        return;
    }
    spine_c8_stats_t stats;
    if (spine_c8_render(s->renderer, time, loop, s->params.spine_scale,
                        s->params.spine_x*UI_SCALE, s->params.spine_y*UI_SCALE, &stats)) {
        log_error("spine: rendering failed"); cleanup(s); return;
    }
    publish_status(s, time, (unsigned)(uintptr_t)userdata);
    s->finished = !s->params.spine_behavior && !loop && time >= spine_c8_duration(s->renderer);
    uint64_t copy_start = spine_c8_now_us();
    present(s, first);
    uint64_t copy = spine_c8_now_us()-copy_start;
    s->copy_us += copy;
    if (s->sample_count < 256) {
        unsigned n = s->sample_count++;
        s->samples[0][n] = stats.pose_us; s->samples[1][n] = stats.draw_us; s->samples[2][n] = copy;
    }
    s->pose_us += stats.pose_us; s->draw_us += stats.draw_us; s->frames++;
    s->geometry_us+=stats.geometry_us; s->raster_us+=stats.raster_us; s->clear_us+=stats.clear_us;
    s->rvv_spans+=stats.rvv_spans;
    s->skipped += skipped;
    uint64_t now = spine_c8_now_us();
    if (now-s->report_start >= 5000000) {
        for (int i=0;i<3;i++) qsort(s->samples[i],s->sample_count,sizeof(uint64_t),compare_us);
        unsigned p95 = (s->sample_count-1)*95/100;
        log_info("spine: fps=%.2f pose=%.2fms draw=%.2fms copy=%.2fms p95=%.2f/%.2f/%.2fms skipped=%llu triangles=%llu samples=%llu",
                 s->frames*1000000./(now-s->report_start), s->pose_us/(1000.*s->frames),
                 s->draw_us/(1000.*s->frames), s->copy_us/(1000.*s->frames),
                 s->samples[0][p95]/1000., s->samples[1][p95]/1000., s->samples[2][p95]/1000.,
                 (unsigned long long)s->skipped, (unsigned long long)stats.triangles, (unsigned long long)stats.samples);
        log_info("spine detail: clear=%.3fms geometry=%.3fms raster=%.3fms rvv_spans=%llu/frame",
                 s->clear_us/(1000.*s->frames),s->geometry_us/(1000.*s->frames),s->raster_us/(1000.*s->frames),
                 (unsigned long long)(s->rvv_spans/s->frames));
        s->report_start = now; s->frames = s->pose_us = s->draw_us = s->copy_us = s->skipped = 0;
        s->geometry_us=s->raster_us=s->clear_us=s->rvv_spans=0;
        s->sample_count = 0;
    }
}

static void tick(void *userdata, bool last) {
    (void)last;
    spine_overlay_t *s = &state;
    if (atomic_load(&s->active) && (unsigned)(uintptr_t)userdata == atomic_load(&generation))
        overlay_worker_schedule_latest(s->overlay, worker, userdata);
}

void overlay_spine_show(overlay_t *overlay, const olopinfo_params_t *params) {
    if (atomic_load(&state.active)) { log_error("spine: previous overlay still active"); return; }
    if (state.overlay && state.overlay != overlay) { log_error("spine: only one overlay instance is supported"); return; }
    if (!state.overlay) state.overlay = overlay;
    state.params = *params;
    clear_control();
    memset(&state.playback, 0, sizeof(state.playback));
    state.finished = false;
    state.refresh = SPINE_FIRST_FRAME;
    state.frames = state.pose_us = state.draw_us = state.copy_us = state.skipped = 0;
    state.geometry_us=state.raster_us=state.clear_us=state.rvv_spans=0;
    state.sample_count = 0;
    // cancel 不等待在途回调，用代次拒绝上一个角色迟到的 timer/worker。
    unsigned token = atomic_fetch_add(&generation, 1)+1;
    overlay->request_abort = 0; overlay->overlay_used = 1;
    int interval = frame_interval_us();
    log_info("spine: target_fps=%.2f interval=%dus", 1000000. / interval, interval);
    if (prts_timer_create(&overlay->overlay_timer_handle, interval,
                         interval, -1, tick, (void *)(uintptr_t)token)) {
        atomic_store(&state.active, 0); overlay->overlay_used = 0;
        log_error("spine: cannot create timer");
    } else atomic_store(&state.active, 1);
}
#else
bool overlay_spine_restore_locked(overlay_t *overlay) { (void)overlay; return true; }
void overlay_spine_show(overlay_t *overlay, const olopinfo_params_t *params) {
    (void)overlay; (void)params;
    clear_control();
    log_error("spine: requires EPASS_ENABLE_SPINE and OVERLAY_USE_C8");
}
#endif
