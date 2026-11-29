#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include "render/ui_palette.h"
#include "render/ui_palette_lut.h"
#include "ui/ui_theme.h"

static int preset;
int ui_theme_current(void) { return preset; }
bool ui_theme_is_dark(void) { return preset == 0; }
lv_color_t ui_color(ui_color_role_t role)
{
    // 第二组故意让主题色占用色立方里的红色，以覆盖去重后的索引布局。
    if (preset && role == UI_C_PRIMARY) return lv_color_hex(0xff0000);
    return lv_color_hex((0x175132u + role * 0x251713u) & 0xffffff);
}

static const uint32_t *palette;
static unsigned count;
static uint8_t opaque[32768];

static uint8_t nearest_exact(const uint32_t *colors, unsigned length, uint32_t pixel)
{
    int a = pixel >> 24, r = pixel >> 16 & 255, g = pixel >> 8 & 255, b = pixel & 255;
    int distance = INT_MAX;
    uint8_t best = 0;
    for (unsigned i = 1; i < length; ++i) {
        uint32_t c = colors[i];
        int da = a - (int)(c >> 24), dr = r - (int)(c >> 16 & 255);
        int dg = g - (int)(c >> 8 & 255), db = b - (int)(c & 255);
        int d = 4 * da * da + dr * dr + 2 * dg * dg + db * db;
        if (d < distance) { distance = d; best = i; }
    }
    return best;
}

static uint8_t reference(uint32_t pixel)
{
    int a = pixel >> 24;
    if (a < 5) return 0;
    unsigned key = ((pixel >> 19) & 31) * 1024 + ((pixel >> 11) & 31) * 32 + ((pixel >> 3) & 31);
    if (a == 255 && opaque[key]) return opaque[key];
    uint8_t best = nearest_exact(palette, count, pixel);
    if (a == 255) opaque[key] = best;
    return best;
}

static void check_baked_luts(void)
{
    uint32_t seed = 41;
    for (size_t p = 0; p < sizeof(ui_lut_presets) / sizeof(ui_lut_presets[0]); ++p) {
        const ui_palette_lut_t *lut = &ui_lut_presets[p];
        uint32_t changed[256];
        memcpy(changed, lut->palette, lut->count * sizeof(*changed));
        assert(ui_palette_lut_match(changed, lut->count) == lut);
        assert(!ui_palette_lut_match(changed, lut->count - 1));
        changed[lut->count - 1] ^= 1;
        assert(!ui_palette_lut_match(changed, lut->count));
        for (unsigned cell = 0; cell < 8192; ++cell) {
            uint32_t lo = ((cell >> 9) << 28) | (((cell >> 6) & 7) << 21) |
                          (((cell >> 3) & 7) << 13) | ((cell & 7) << 5);
            for (unsigned k = 0; k < 16; ++k) {
                uint32_t pixel = lo | ((k & 8) ? 0x0f000000u : 0) | ((k & 4) ? 0x001f0000u : 0) |
                                 ((k & 2) ? 0x00001f00u : 0) | ((k & 1) ? 0x0000001fu : 0);
                assert(ui_palette_lut_nearest(lut, pixel) == nearest_exact(lut->palette, lut->count, pixel));
            }
            for (unsigned k = 0; k < 8; ++k) {
                seed = seed * 1664525u + 1013904223u;
                uint32_t pixel = lo | (seed & 0x0f1f1f1fu);
                assert(ui_palette_lut_nearest(lut, pixel) == nearest_exact(lut->palette, lut->count, pixel));
            }
        }
    }
}

static void check(const uint32_t *pixels, unsigned length)
{
    uint8_t actual[259];
    assert(length <= 257);
    memset(actual, 0xa5, sizeof(actual));
    ui_palette_row(actual + 1, pixels, length);
    assert(actual[0] == 0xa5 && actual[length + 1] == 0xa5);
    for (unsigned i = 0; i < length; ++i) assert(actual[1 + i] == reference(pixels[i]));
}

int main(void)
{
    check_baked_luts();
    const uint8_t edges[] = {0, 31, 32, 63, 95, 96, 127, 159, 160, 191, 223, 224, 255};
    const uint8_t alpha[] = {0, 4, 5, 127, 254, 255};
    uint32_t pixels[257], seed = 5531;
    for (int round = 0; round < 3; ++round) {
        preset = round % 2;
        palette = ui_palette_prepare();
        for (count = 1; count < 256 && palette[count] != 0xffffffff; ++count) {}
        assert(count < 256);
        ++count;
        memset(opaque, 0, sizeof(opaque));
        check(NULL, 0);
        for (size_t a = 0; a < sizeof(alpha); ++a)
            for (size_t r = 0; r < sizeof(edges); ++r)
                for (size_t g = 0; g < sizeof(edges); ++g) {
                    for (size_t b = 0; b < sizeof(edges); ++b)
                        pixels[b] = (uint32_t)alpha[a] << 24 | edges[r] << 16 | edges[g] << 8 | edges[b];
                    check(pixels, sizeof(edges));
                }
        for (unsigned y = 0; y < 256; ++y) {
            for (unsigned x = 0; x < 257; ++x) {
                seed = seed * 1664525u + 1013904223u;
                pixels[x] = (x % 16 < 3) ? 0xff976555 : seed;
            }
            check(pixels, 257);
        }
    }
    uint32_t src[256] = {0, 0xff204060, 0x80ffffff};
    uint32_t dim[256];
    ui_palette_dim(src, dim, 0);
    assert(dim[0] == 0 && dim[1] == 0xff204060 && dim[2] == 0x80ffffff);
    ui_palette_dim(src, dim, 128);
    assert(dim[0] == 0x80000000);
    assert(dim[1] == 0xff204060);
    assert((dim[2] >> 24) == 0x80 + (255 - 0x80) * 128 / 255);
    assert(((dim[2] >> 16) & 255) == 255 * 127 / 255);
    ui_palette_dim(src, dim, 255);
    assert(dim[0] == 0xff000000 && dim[1] == 0xff204060 && dim[2] == 0xff000000);
    ui_palette_blackout(src, dim, 0);
    assert(dim[0] == 0 && dim[1] == 0xff204060 && dim[2] == 0x80ffffff);
    ui_palette_blackout(src, dim, 128);
    assert(dim[0] == 0x80000000);
    assert((dim[1] >> 24) == 255);
    assert(((dim[1] >> 16) & 255) == 0x20 * 127 / 255);
    assert(((dim[1] >> 8) & 255) == 0x40 * 127 / 255);
    assert((dim[1] & 255) == 0x60 * 127 / 255);
    ui_palette_blackout(src, dim, 255);
    assert(dim[0] == 0xff000000 && dim[1] == 0xff000000 && dim[2] == 0xff000000);
    puts("PASS: C8 lookup matches exhaustive palette search");
    return 0;
}
