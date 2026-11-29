#include "ui_palette.h"
#include "ui_palette_c906.h"
#include "ui_palette_lut.h"
#include "ui/ui_theme.h"
#include <string.h>

#ifndef EPASS_UI_C8_CACHE_BITS
#define EPASS_UI_C8_CACHE_BITS 12
#endif
#define CACHE_SLOTS (1u << EPASS_UI_C8_CACHE_BITS)

static uint32_t colors[256];
static unsigned used;
static unsigned cube_start;
static const ui_palette_lut_t *lookup;
static uint8_t opaque[32768];
static struct { uint32_t argb; uint8_t index; } cache[CACHE_SLOTS];
static int theme = -1;

static void add_color(uint32_t rgba)
{
    for (unsigned i = 0; i < used; ++i)
        if (colors[i] == rgba) return;
    if (used < 256) colors[used++] = rgba;
}

static uint32_t rgb(ui_color_role_t role)
{
    return lv_color_to_u32(ui_color(role)) & 0xffffff;
}

static uint32_t mix(uint32_t a, uint32_t b, unsigned amount)
{
    uint32_t result = 0;
    for (int shift = 0; shift <= 24; shift += 8) {
        unsigned first = (a >> shift) & 255, last = (b >> shift) & 255;
        result |= ((first * (16 - amount) + last * amount + 8) / 16) << shift;
    }
    return result;
}

void ui_palette_dim(const uint32_t *src, uint32_t *dst, int amount)
{
    if (amount <= 0) {
        memcpy(dst, src, 256 * sizeof(uint32_t));
        return;
    }
    if (amount > 255) amount = 255;
    unsigned keep = (unsigned)(255 - amount);
    for (int i = 0; i < 256; ++i) {
        uint32_t c = src[i];
        unsigned a = c >> 24;
        if (a == 255) {
            dst[i] = c;
            continue;
        }
        unsigned r = (c >> 16) & 255;
        unsigned g = (c >> 8) & 255;
        unsigned b = c & 255;
        a = a + (255 - a) * (unsigned)amount / 255;
        r = r * keep / 255;
        g = g * keep / 255;
        b = b * keep / 255;
        dst[i] = (a << 24) | (r << 16) | (g << 8) | b;
    }
}

void ui_palette_blackout(const uint32_t *src, uint32_t *dst, int amount)
{
    if (amount <= 0) {
        memcpy(dst, src, 256 * sizeof(uint32_t));
        return;
    }
    if (amount >= 255) {
        for (int i = 0; i < 256; ++i) dst[i] = 0xff000000u;
        return;
    }
    unsigned keep = (unsigned)(255 - amount);
    for (int i = 0; i < 256; ++i) {
        uint32_t c = src[i];
        unsigned a = c >> 24;
        unsigned r = ((c >> 16) & 255) * keep / 255;
        unsigned g = ((c >> 8) & 255) * keep / 255;
        unsigned b = (c & 255) * keep / 255;
        a = a + (255 - a) * (unsigned)amount / 255;
        dst[i] = (a << 24) | (r << 16) | (g << 8) | b;
    }
}

const uint32_t *ui_palette_prepare(void)
{
    if (theme == ui_theme_current()) return colors;
    theme = ui_theme_current();
    used = 0;
    memset(cache, 0, sizeof(cache));
    memset(opaque, 0, sizeof(opaque));
    add_color(0);
    for (int role = 0; role < UI_C_COUNT; ++role)
        add_color(0xff000000 | rgb(role));
    const unsigned levels[] = {36, 61, 128, 209, 224, 225, 235, 240, 245, 255};
    for (unsigned i = 0; i < sizeof(levels)/sizeof(levels[0]); ++i) {
        add_color((levels[i] << 24) | rgb(UI_C_INFO));
        add_color((levels[i] << 24) | rgb(UI_C_BG));
        add_color((levels[i] << 24) | rgb(UI_C_SURFACE));
    }
    uint32_t panel = ((ui_theme_is_dark() ? 235u : 245u) << 24) | rgb(UI_C_SURFACE);
    for (int i = 1; i < 16; ++i) {
        add_color(mix(panel, 0xff000000 | rgb(UI_C_TEXT), i));
        add_color(mix(panel, 0xff000000 | rgb(UI_C_MUTED), i));
        add_color(mix(panel, 0xff000000 | rgb(UI_C_INFO), i));
        add_color((uint32_t)(i * 16) << 24 | 0xffffff);
        add_color((uint32_t)(i * 16) << 24 | rgb(UI_C_TEXT));
    }
    cube_start = used;
    for (unsigned r = 0; r < 5; ++r)
        for (unsigned g = 0; g < 5; ++g)
            for (unsigned b = 0; b < 5; ++b)
                add_color(0xff000000 | (r*255/4 << 16) | (g*255/4 << 8) | b*255/4);
    if (used != cube_start + 125) cube_start = used;
    lookup = ui_palette_lut_match(colors, used);
    return colors;
}

static uint8_t nearest_index(uint32_t pixel, int a, int r, int g, int b)
{
    if (lookup) return ui_palette_lut_nearest(lookup, pixel);
    uint32_t best = UINT32_MAX;
    if (cube_start < used) {
        // 色立方各轴独立取最近档。把索引放在低 8 位，让距离相同的候选按原顺序决胜。
        unsigned i = cube_start + 25 * ((r + 32) >> 6) + 5 * ((g + 32) >> 6) + ((b + 32) >> 6);
        uint32_t c = colors[i];
        int da = a - 255, dr = r - (int)((c >> 16) & 255);
        int dg = g - (int)((c >> 8) & 255), db = b - (int)(c & 255);
        best = (uint32_t)(4*da*da + dr*dr + 2*dg*dg + db*db) * 256 + i;
    }
#if EPASS_C8_USE_THEAD_VECTOR
    return (uint8_t)c906_nearest(colors, cube_start, pixel, best);
#else
    (void)pixel;
    for (unsigned i = 1; i < cube_start; ++i) {
        uint32_t c = colors[i];
        int da = a - (int)(c >> 24);
        if ((unsigned)(4*da*da) > (best >> 8)) continue;
        int dr = r - (int)((c >> 16) & 255);
        int dg = g - (int)((c >> 8) & 255), db = b - (int)(c & 255);
        int d = 4*da*da + dr*dr + 2*dg*dg + db*db;
        uint32_t score = (uint32_t)d * 256 + i;
        if (score < best) best = score;
        if (d == 0) break;
    }
    return (uint8_t)best;
#endif
}

static uint8_t index_for(uint32_t pixel)
{
    int a = pixel >> 24;
    if (a < 5) return 0;
    int r = (pixel >> 16) & 255, g = (pixel >> 8) & 255, b = pixel & 255;
    if (a == 255) {
        unsigned key = ((r >> 3) << 10) | ((g >> 3) << 5) | (b >> 3);
        if (!opaque[key]) opaque[key] = nearest_index(pixel, a, r, g, b);
        return opaque[key];
    }
    unsigned slot = (pixel * 2654435761u) >> (32 - EPASS_UI_C8_CACHE_BITS);
    for (int i = 1; i < 4 && cache[slot].argb && cache[slot].argb != pixel; ++i)
        slot = (slot + 1) & (CACHE_SLOTS - 1);
    if (cache[slot].argb == pixel) return cache[slot].index;
    uint8_t best = nearest_index(pixel, a, r, g, b);
    cache[slot].argb = pixel;
    cache[slot].index = best;
    return best;
}

void ui_palette_row(uint8_t *dst, const uint32_t *src, int count)
{
    int x = 0;
    while (x < count) {
        int start = x;
        uint32_t pixel = src[start];
#if EPASS_C8_USE_THEAD_VECTOR
        x += c906_run_end(src + x, count - x, pixel);
#else
        ++x;
        while (x < count && src[x] == pixel) ++x;
#endif
        uint8_t index = index_for(pixel);
        if (x == start + 1) dst[start] = index;
        else memset(dst + start, index, x - start);
    }
}
