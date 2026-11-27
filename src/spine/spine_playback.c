#include "spine_playback.h"
#include <math.h>
#include <float.h>
#include <string.h>

static void select_action(spine_playback_t *s, spine_action_t action, double now) {
    s->action = action;
    s->started = now;
    s->idle_cycle = 0;
    s->transitions++;
    if (action == SPINE_IDLE) s->special_after = now + s->config.special_cooldown;
    if (action == SPINE_INTERACT) { s->interactions++; s->pending = false; }
}

int spine_playback_init(spine_playback_t *s, const spine_playback_config_t *config,
                        double now, uint32_t seed) {
    if (!s || !config || !isfinite(now) || !isfinite(config->speed) || config->speed <= 0 ||
        !isfinite(config->special_cooldown) || config->special_cooldown < 0 ||
        !isfinite(config->special_probability) || config->special_probability < 0 ||
        config->special_probability > 1) return -1;
    for (int i = 0; i < SPINE_ACTION_COUNT; i++)
        if (!isfinite(config->duration[i]) || config->duration[i] < 0) return -1;
    if (config->duration[SPINE_IDLE] <= 0) return -1;
    memset(s, 0, sizeof(*s));
    s->config = *config;
    s->random = seed ? seed : 0x6d2b79f5u;
    s->started = now;
    s->special_after = now + config->special_cooldown;
    s->action = config->duration[SPINE_START] > 0 ? SPINE_START : SPINE_IDLE;
    return 0;
}

static bool draw_special(spine_playback_t *s) {
    uint32_t x = s->random;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    s->random = x;
    return x / 4294967296.0 < s->config.special_probability;
}

bool spine_playback_step(spine_playback_t *s, double now, bool interact) {
    if (!s || !isfinite(now) || now < s->started) return false;
    if (interact && s->config.duration[SPINE_INTERACT] > 0) {
        if (s->action == SPINE_START) s->pending = true;
        else if (s->action != SPINE_INTERACT) {
            select_action(s, SPINE_INTERACT, now);
            return true;
        }
    }
    double elapsed = (now - s->started) * s->config.speed;
    float duration = s->config.duration[s->action];
    if (s->action != SPINE_IDLE) {
        if (elapsed < duration) return false;
        select_action(s, s->pending ? SPINE_INTERACT : SPINE_IDLE, now);
        return true;
    }
    double cycles = floor(elapsed / duration);
    uint64_t cycle = cycles >= (double)UINT64_MAX ? UINT64_MAX : (uint64_t)cycles;
    if (cycle <= s->idle_cycle) return false;
    // 跳帧跨过多个周期时只抽签一次，避免恢复绘制后连续补播旧事件。
    s->idle_cycle = cycle;
    if (s->config.duration[SPINE_SPECIAL] <= 0 || now < s->special_after ||
        s->config.special_probability <= 0 || !draw_special(s)) return false;
    select_action(s, SPINE_SPECIAL, now);
    return true;
}

float spine_playback_time(const spine_playback_t *s, double now) {
    if (!s || !isfinite(now) || now <= s->started) return 0;
    double elapsed = (now - s->started) * s->config.speed;
    float duration = s->config.duration[s->action];
    // runtime 同时用该时间结束混合；提前取模会在跨周期停顿后复活旧混合。
    if (s->action == SPINE_IDLE) return (float)fmin(elapsed, FLT_MAX);
    return (float)fmin(elapsed, duration);
}
