#include "c8_trace.h"
#include "render/ui_palette.h"
#include "ui/ui_theme.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

static FILE *out;
static lv_display_flush_cb_t original_flush;
static unsigned frame_id;
static int recording;
static _Alignas(8) uint8_t payload[C8_MAX_PIXELS * 5];

static void emit(const void *p, size_t len)
{
    if (fwrite(p, 1, len, out) != len) { perror("写回放"); exit(1); }
}

static void capture_flush(lv_display_t *display, const lv_area_t *area, uint8_t *src)
{
    if (recording) {
        struct c8_chunk chunk = {.frame=frame_id, .x=area->x1, .y=area->y1,
                                 .w=lv_area_get_width(area), .h=lv_area_get_height(area)};
        unsigned stride = lv_display_get_buf_active(display)->header.stride;
        unsigned n = chunk.w * chunk.h;
        if (n > C8_MAX_PIXELS) { fputs("请使用 16 行部分缓冲录制\n", stderr); exit(1); }
        for (unsigned y = 0; y < chunk.h; ++y) {
            const uint8_t *row = src + y * stride;
            memcpy(payload + y * chunk.w * 4, row, chunk.w * 4);
            ui_palette_row(payload + n * 4 + y * chunk.w, (const uint32_t *)row, chunk.w);
        }
        uLongf size = compressBound(n * 5);
        uint8_t *encoded = malloc(size);
        if (!encoded || compress2(encoded, &size, payload, n * 5, 6) != Z_OK) abort();
        chunk.compressed = size;
        emit(&chunk, sizeof(chunk));
        emit(encoded, size);
        free(encoded);
    }
    original_flush(display, area, src);
}

void __real_lv_display_set_flush_cb(lv_display_t *, lv_display_flush_cb_t);
void __wrap_lv_display_set_flush_cb(lv_display_t *display, lv_display_flush_cb_t cb)
{
    /* 录制 LVGL 实际图元，保证素材中也包含热缓存本来会代绘的行。 */
    setenv("EPASS_MENU_ROW_CACHE", "0", 1);
    original_flush = cb;
    __real_lv_display_set_flush_cb(display, capture_flush);
}

void __real_lv_refr_now(lv_display_t *);
void __wrap_lv_refr_now(lv_display_t *display)
{
    if (frame_id == 0) {
        const char *dump = getenv("C8_PALETTE_DUMP");
        if (dump) {
            out = fopen(dump, "wb");
            if (!out) { perror(dump); exit(1); }
            emit(ui_palette_prepare(), 256 * sizeof(uint32_t));
            if (fclose(out) != 0) { perror(dump); exit(1); }
            exit(0);
        }
        const char *path = getenv("C8_TRACE");
        if (!path || !(out = fopen(path, "wb"))) { perror("C8_TRACE"); exit(1); }
        uint32_t theme = ui_theme_current(), roles[UI_C_COUNT];
        for (unsigned i = 0; i < UI_C_COUNT; ++i) roles[i] = lv_color_to_u32(ui_color(i));
        emit(C8_TRACE_MAGIC, 8);
        emit(&theme, sizeof(theme));
        emit(roles, sizeof(roles));
        emit(ui_palette_prepare(), 256 * sizeof(uint32_t));
    }
    recording = frame_id <= C8_LAST_FRAME;
    __real_lv_refr_now(display);
    if (frame_id == C8_LAST_FRAME && fclose(out) != 0) exit(1);
    recording = 0;
    ++frame_id;
}
