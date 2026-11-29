#pragma once
#include <stdint.h>

#define C8_TRACE_MAGIC "C8TRACE1"
enum { C8_W = 720, C8_H = 1280, C8_MAX_PIXELS = C8_W * 16, C8_LAST_FRAME = 14 };

struct c8_chunk {
    uint32_t frame, x, y, w, h, compressed;
};
