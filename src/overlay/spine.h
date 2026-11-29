#pragma once
#include "overlay/opinfo.h"

void overlay_spine_show(overlay_t *overlay, const olopinfo_params_t *params);
bool overlay_spine_restore_locked(overlay_t *overlay);

typedef struct {
    bool active, interactive, pending;
    char animation[128];
    float time, duration;
    unsigned long long transitions, interactions;
} overlay_spine_status_t;

bool overlay_spine_interact(void);
void overlay_spine_status(overlay_spine_status_t *status);
