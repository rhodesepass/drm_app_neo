#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef enum {
    SPINE_IDLE, SPINE_START, SPINE_SPECIAL, SPINE_INTERACT, SPINE_ACTION_COUNT
} spine_action_t;

typedef struct {
    float duration[SPINE_ACTION_COUNT];
    float speed, special_cooldown, special_probability;
} spine_playback_config_t;

typedef struct {
    spine_playback_config_t config;
    spine_action_t action;
    double started, special_after;
    uint64_t idle_cycle, transitions, interactions;
    uint32_t random;
    bool pending;
} spine_playback_t;

int spine_playback_init(spine_playback_t *s, const spine_playback_config_t *config,
                        double now, uint32_t seed);
bool spine_playback_step(spine_playback_t *s, double now, bool interact);
float spine_playback_time(const spine_playback_t *s, double now);
