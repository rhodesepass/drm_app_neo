#pragma once

#include "config.h"

static inline int battery_bars(int capacity, int previous)
{
    static const int threshold[] = {
        UI_BATTERY_1_4_PERCENT, UI_BATTERY_1_2_PERCENT, UI_BATTERY_3_4_PERCENT,
    };
    if (capacity <= UI_BATTERY_EMPTY_PERCENT) return 0;
    int bars = 1;
    for (int i = 0; i < 3; ++i) {
        int limit = threshold[i];
        if (!EPASS_PLATFORM_F1C && previous > 0)
            limit += previous > i + 1 ? -1 : 1;
        if (capacity > limit) ++bars;
    }
    return bars;
}
