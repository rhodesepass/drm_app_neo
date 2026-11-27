#pragma once
#include <stdint.h>

typedef struct {
    int x, y, w, h;
} spine_c8_rect_t;

typedef struct {
    float x, y, u, v;
} spine_c8_vertex_t;

typedef struct {
    uint8_t *pixels;
    int width, height, pitch;
    const uint8_t *texture;
    int texture_width, texture_height;
    const uint8_t *map;
    const uint8_t *blend;
    const uint8_t *opaque;
    int use_rvv;
    spine_c8_rect_t dirty;
    uint64_t samples, triangles, spans, rvv_spans;
} spine_c8_raster_t;

void spine_c8_triangle(spine_c8_raster_t *r, const spine_c8_vertex_t vertices[3]);
int spine_c8_rvv_available(void);
