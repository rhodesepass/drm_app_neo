#pragma once
#include <stddef.h>
#include <stdint.h>
#include <spine/spine.h>
#include "spine_raster.h"

typedef struct {
    uint64_t pose_us, draw_us, samples, triangles;
    uint64_t clear_us, geometry_us, raster_us, draw_calls, spans, rvv_spans;
} spine_c8_stats_t;

typedef struct spine_c8 spine_c8_t;

spine_c8_t *spine_c8_open(const char *path, int width, int height, char *error, size_t error_size);
void spine_c8_close(spine_c8_t *s);
int spine_c8_render(spine_c8_t *s, float seconds, int loop, float scale,
                    float offset_x, float offset_y, spine_c8_stats_t *stats);
const uint8_t *spine_c8_pixels(const spine_c8_t *s);
const uint32_t *spine_c8_palette(const spine_c8_t *s);
spine_c8_rect_t spine_c8_dirty(const spine_c8_t *s);
const char *spine_c8_animation(const spine_c8_t *s);
float spine_c8_duration(const spine_c8_t *s);
int spine_c8_animation_count(const spine_c8_t *s);
const char *spine_c8_animation_name(const spine_c8_t *s, int index);
float spine_c8_animation_duration(const spine_c8_t *s, const char *name);
int spine_c8_select_animation(spine_c8_t *s, const char *name, float mix_seconds);
size_t spine_c8_buffer_bytes(const spine_c8_t *s);
uint64_t spine_c8_now_us(void);

typedef void (*spine_c8_triangles_fn)(void *ctx, const float *xy, const float *uv,
    int vertices, const unsigned short *indices, int count, const spColor *color, int slot);
int spine_c8_visit(spSkeleton *skeleton, spSkeletonClipping *clip, float **scratch,
    int *capacity, spine_c8_triangles_fn draw, void *ctx);
