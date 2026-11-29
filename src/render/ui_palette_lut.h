#pragma once

#include <stdint.h>
#include <string.h>

typedef struct {
    const uint32_t *palette;
    const uint32_t *cells;
    const uint8_t *pool;
    unsigned count;
} ui_palette_lut_t;

#include "ui_palette_lut_data.inc"

static inline const ui_palette_lut_t *ui_palette_lut_match(const uint32_t *colors, unsigned count)
{
    for (size_t i = 0; i < sizeof(ui_lut_presets) / sizeof(ui_lut_presets[0]); ++i) {
        const ui_palette_lut_t *lut = &ui_lut_presets[i];
        if (lut->count == count && memcmp(lut->palette, colors, count * sizeof(*colors)) == 0)
            return lut;
    }
    return NULL;
}

static inline uint32_t ui_lut_score(const uint32_t *palette, uint32_t pixel, unsigned index)
{
    uint32_t color = palette[index];
    int da = (int)(pixel >> 24) - (int)(color >> 24);
    int dr = (int)((pixel >> 16) & 255) - (int)((color >> 16) & 255);
    int dg = (int)((pixel >> 8) & 255) - (int)((color >> 8) & 255);
    int db = (int)(pixel & 255) - (int)(color & 255);
    return (4 * da * da + dr * dr + 2 * dg * dg + db * db) * 256u + index;
}

static inline uint8_t ui_palette_lut_nearest(const ui_palette_lut_t *lut, uint32_t pixel)
{
    unsigned cell = ((pixel >> 28) << 9) | (((pixel >> 21) & 7) << 6) |
                    (((pixel >> 13) & 7) << 3) | ((pixel >> 5) & 7);
    uint32_t entry = lut->cells[cell];
    unsigned count = entry & 255;
    entry >>= 8;
    // 最常见的小候选集直接放入格子，免去第二次查表。
    if (count == 1) return (uint8_t)entry;
    if (count <= 3) {
        uint32_t first = ui_lut_score(lut->palette, pixel, entry & 255);
        uint32_t second = ui_lut_score(lut->palette, pixel, (entry >> 8) & 255);
        uint32_t best = first < second ? first : second;
        if (count == 3) {
            uint32_t third = ui_lut_score(lut->palette, pixel, entry >> 16);
            if (third < best) best = third;
        }
        return (uint8_t)best;
    }
    const uint8_t *candidates = lut->pool + entry;
    uint32_t best = UINT32_MAX;
    for (unsigned i = 0; i < count; ++i) {
        uint32_t score = ui_lut_score(lut->palette, pixel, candidates[i]);
        if (score < best) best = score;
    }
    return (uint8_t)best;
}
