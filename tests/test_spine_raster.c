#include "spine/spine_raster.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { WIDTH = 19, HEIGHT = 17, PITCH = 27, GUARD = 64, TW = 8, TH = 8 };

static uint8_t blend[256 * 256], opaque[256], map[256];
static uint8_t texture_memory[GUARD + TW * TH + GUARD];
static uint8_t *const texture = texture_memory + GUARD;
static unsigned checks, draws;
static char case_name[80];

typedef struct {
    uint8_t actual[GUARD + PITCH * HEIGHT + GUARD];
    uint8_t expected[GUARD + PITCH * HEIGHT + GUARD];
    spine_c8_raster_t raster;
    spine_c8_rect_t expected_dirty;
    uint64_t samples;
} fixture_t;

static void fail(const char *what, int x, int y, int actual, int expected)
{
    fprintf(stderr, "FAIL %s: %s (%d,%d): got %d, expected %d\n",
            case_name, what, x, y, actual, expected);
    exit(1);
}

static void require(int condition, const char *what)
{
    checks++;
    if (!condition) fail(what, -1, -1, 0, 1);
}

static void init_fixture(fixture_t *f, const uint8_t *mapping, int initial)
{
    memset(f, 0, sizeof(*f));
    memset(f->actual, 0xa5, sizeof(f->actual));
    for (int y = 0; y < HEIGHT; y++)
        for (int x = 0; x < WIDTH; x++)
            f->actual[GUARD + y * PITCH + x] = initial < 0 ?
                (uint8_t)((x * 13 + y * 19) & 255) : (uint8_t)initial;
    memcpy(f->expected, f->actual, sizeof(f->actual));
    f->raster = (spine_c8_raster_t){
        .pixels = f->actual + GUARD,
        .width = WIDTH, .height = HEIGHT, .pitch = PITCH,
        .texture = texture, .texture_width = TW, .texture_height = TH,
        .map = mapping, .blend = blend, .opaque = opaque,
    };
}

static double edge(spine_c8_vertex_t a, spine_c8_vertex_t b, double x, double y)
{
    return ((double)b.x - a.x) * (y - a.y) - ((double)b.y - a.y) * (x - a.x);
}

static int top_left(spine_c8_vertex_t a, spine_c8_vertex_t b)
{
    return b.y < a.y || (b.y == a.y && b.x > a.x);
}

static int included(double value, spine_c8_vertex_t a, spine_c8_vertex_t b)
{
    return value > 0 || (value == 0 && top_left(a, b));
}

static void reference_triangle(fixture_t *f, const spine_c8_vertex_t input[3])
{
    spine_c8_vertex_t v[3];
    memcpy(v, input, sizeof(v));
    for (int i = 0; i < 3; i++)
        if (!isfinite(v[i].x) || !isfinite(v[i].y) ||
            !isfinite(v[i].u) || !isfinite(v[i].v)) return;
    double area = edge(v[0], v[1], v[2].x, v[2].y);
    if (fabs(area) < 1e-6) return;
    if (area < 0) {
        spine_c8_vertex_t swap = v[1]; v[1] = v[2]; v[2] = swap;
        area = -area;
    }
    for (int y = 0; y < HEIGHT; y++) {
        for (int x = 0; x < WIDTH; x++) {
            double e0 = edge(v[1], v[2], x + .5, y + .5);
            double e1 = edge(v[2], v[0], x + .5, y + .5);
            double e2 = edge(v[0], v[1], x + .5, y + .5);
            if (!included(e0, v[1], v[2]) || !included(e1, v[2], v[0]) ||
                !included(e2, v[0], v[1])) continue;
            if (!f->samples) {
                f->expected_dirty = (spine_c8_rect_t){x, y, 1, 1};
            } else {
                int right = f->expected_dirty.x + f->expected_dirty.w;
                int bottom = f->expected_dirty.y + f->expected_dirty.h;
                if (x < f->expected_dirty.x) f->expected_dirty.x = x;
                if (y < f->expected_dirty.y) f->expected_dirty.y = y;
                if (x + 1 > right) right = x + 1;
                if (y + 1 > bottom) bottom = y + 1;
                f->expected_dirty.w = right - f->expected_dirty.x;
                f->expected_dirty.h = bottom - f->expected_dirty.y;
            }
            f->samples++;
            double u = (e0 * v[0].u + e1 * v[1].u + e2 * v[2].u) / area;
            double t = (e0 * v[0].v + e1 * v[1].v + e2 * v[2].v) / area;
            int tx = u < 0 ? 0 : u >= TW ? TW - 1 : (int)floor(u);
            int ty = t < 0 ? 0 : t >= TH ? TH - 1 : (int)floor(t);
            uint8_t source = texture[ty * TW + tx];
            if (f->raster.map) source = f->raster.map[source];
            if (!source) continue;
            uint8_t *dest = f->expected + GUARD + y * PITCH + x;
            *dest = opaque[source] || !*dest ? source : blend[source * 256u + *dest];
        }
    }
}

static void compare(const fixture_t *f)
{
    for (size_t i = 0; i < sizeof(f->actual); i++) {
        if (f->actual[i] != f->expected[i]) {
            int at = (int)i - GUARD;
            fail("pixels or guard", at >= 0 ? at % PITCH : at,
                 at >= 0 ? at / PITCH : -1, f->actual[i], f->expected[i]);
        }
    }
    require(f->raster.samples == f->samples, "sample count differs from top-left coverage");
    require(f->raster.dirty.x >= 0 && f->raster.dirty.y >= 0 &&
            f->raster.dirty.w >= 0 && f->raster.dirty.h >= 0 &&
            f->raster.dirty.x + f->raster.dirty.w <= WIDTH &&
            f->raster.dirty.y + f->raster.dirty.h <= HEIGHT,
            "dirty rectangle exceeds framebuffer");
    if (f->samples) require(f->raster.dirty.w && f->raster.dirty.h, "missing dirty rectangle");
    if (f->samples)
        require(f->raster.dirty.x <= f->expected_dirty.x &&
                f->raster.dirty.y <= f->expected_dirty.y &&
                f->raster.dirty.x + f->raster.dirty.w >= f->expected_dirty.x + f->expected_dirty.w &&
                f->raster.dirty.y + f->raster.dirty.h >= f->expected_dirty.y + f->expected_dirty.h,
                "dirty rectangle misses covered pixels");
    for (int i = 0; i < GUARD; i++) {
        require(texture_memory[i] == 0xc3, "texture prefix changed");
        require(texture_memory[GUARD + TW * TH + i] == 0xc3, "texture suffix changed");
    }
}

static void draw(fixture_t *f, const spine_c8_vertex_t vertices[3])
{
    spine_c8_triangle(&f->raster, vertices);
    reference_triangle(f, vertices);
    draws++;
}

static void draw_quad(fixture_t *f, const spine_c8_vertex_t vertices[4], int diagonal, int reverse)
{
    static const int indices[2][6] = {{0, 1, 2, 0, 2, 3}, {0, 1, 3, 1, 2, 3}};
    for (int i = 0; i < 6; i += 3) {
        spine_c8_vertex_t v[3];
        for (int j = 0; j < 3; j++) v[j] = vertices[indices[diagonal][i + j]];
        if (reverse) { spine_c8_vertex_t swap = v[1]; v[1] = v[2]; v[2] = swap; }
        draw(f, v);
    }
}

static void init_tables(int count_mode)
{
    memset(texture_memory, 0xc3, sizeof(texture_memory));
    for (int i = 0; i < 256; i++) {
        map[i] = (uint8_t)i;
        opaque[i] = 0;
        for (int j = 0; j < 256; j++)
            blend[i * 256 + j] = count_mode ? (uint8_t)(j + 1) :
                (uint8_t)((i * 3 + j * 7) % 255 + 1);
    }
    memset(texture, 1, TW * TH);
}

static void test_shared_edges(void)
{
    snprintf(case_name, sizeof(case_name), "quad shared edge exactly once");
    init_tables(1);
    for (int shift_x = 0; shift_x <= 1; shift_x++) {
        for (int shift_y = 0; shift_y <= 1; shift_y++) {
            float left = 2 + shift_x * .5f, top = 3 + shift_y * .5f;
            float right = left + 12, bottom = top + 10;
            spine_c8_vertex_t v[4] = {
                {left, top, 0, 0}, {right, top, 0, 0},
                {right, bottom, 0, 0}, {left, bottom, 0, 0},
            };
            for (int diagonal = 0; diagonal < 2; diagonal++) {
                for (int reverse = 0; reverse < 2; reverse++) {
                    fixture_t f; init_fixture(&f, NULL, 41);
                    draw_quad(&f, v, diagonal, reverse);
                    compare(&f);
                    require(f.raster.samples == 120, "quad sample count");
                    for (int y = 0; y < HEIGHT; y++) {
                        for (int x = 0; x < WIDTH; x++) {
                            int inside = x + .5 >= left && x + .5 < right &&
                                         y + .5 >= top && y + .5 < bottom;
                            int actual = f.raster.pixels[y * PITCH + x];
                            if (actual != 41 + inside)
                                fail("independent rectangle count", x, y, actual, 41 + inside);
                        }
                    }
                }
            }
        }
    }
    snprintf(case_name, sizeof(case_name), "slanted clipped quad shared edge exactly once");
    const spine_c8_vertex_t slanted[4] = {
        {1.5, .5, 0, 0}, {18.5, 4.5, 0, 0}, {14.5, 17.5, 0, 0}, {-2.5, 13.5, 0, 0},
    };
    for (int diagonal = 0; diagonal < 2; diagonal++) {
        for (int reverse = 0; reverse < 2; reverse++) {
            fixture_t f; init_fixture(&f, NULL, 41);
            draw_quad(&f, slanted, diagonal, reverse); compare(&f);
            for (int y = 0; y < HEIGHT; y++) {
                for (int x = 0; x < WIDTH; x++) {
                    int inside = 1;
                    for (int i = 0; i < 4; i++) {
                        spine_c8_vertex_t a = slanted[i], b = slanted[(i + 1) % 4];
                        inside &= included(edge(a, b, x + .5, y + .5), a, b);
                    }
                    int actual = f.raster.pixels[y * PITCH + x];
                    if (actual != 41 + inside)
                        fail("independent convex quad count", x, y, actual, 41 + inside);
                }
            }
        }
    }
}

static void test_geometry(void)
{
    static const spine_c8_vertex_t cases[][3] = {
        {{2, 2, 0, 0}, {15, 2, 0, 0}, {7, 14, 0, 0}},
        {{8, 2, 0, 0}, {16, 14, 0, 0}, {2, 14, 0, 0}},
        {{1.5, 1.5, 0, 0}, {15.5, 7.5, 0, 0}, {3.5, 14.5, 0, 0}},
        {{-10, -9, 0, 0}, {37, 4, 0, 0}, {6, 40, 0, 0}},
        {{-3, 3, 0, 0}, {9, -4, 0, 0}, {11, 22, 0, 0}},
        {{18.5, 0, 0, 0}, {30, 0, 0, 0}, {18.5, 30, 0, 0}},
        {{0, 16.5, 0, 0}, {30, 16.5, 0, 0}, {0, 30, 0, 0}},
        {{0, 0, 0, 0}, {0, 17, 0, 0}, {19, 0, 0, 0}},
        {{-9, -5, 0, 0}, {-1, -5, 0, 0}, {-1, 14, 0, 0}},
        {{21, 1, 0, 0}, {22, 15, 0, 0}, {38, 2, 0, 0}},
        {{1, 20, 0, 0}, {18, 21, 0, 0}, {18, 32, 0, 0}},
        {{1, -12, 0, 0}, {18, -2, 0, 0}, {2, -3, 0, 0}},
        {{0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}},
        {{1, 1, 0, 0}, {7, 7, 0, 0}, {15, 15, 0, 0}},
        {{3, 3, 0, 0}, {3, 3, 0, 0}, {11, 15, 0, 0}},
        {{1, 7, 0, 0}, {9, 7, 0, 0}, {16, 7, 0, 0}},
        {{5, 1, 0, 0}, {5, 8, 0, 0}, {5, 15, 0, 0}},
        {{1.25, 1.25, 0, 0}, {1.375, 1.25, 0, 0}, {1.25, 15, 0, 0}},
        {{1.5, 1.5, 0, 0}, {1.625, 1.5, 0, 0}, {1.5, 15.5, 0, 0}},
    };
    init_tables(1);
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        snprintf(case_name, sizeof(case_name), "geometry %zu", i);
        for (int reverse = 0; reverse < 2; reverse++) {
            fixture_t f; init_fixture(&f, NULL, 41);
            spine_c8_vertex_t v[3]; memcpy(v, cases[i], sizeof(v));
            if (reverse) { spine_c8_vertex_t swap = v[1]; v[1] = v[2]; v[2] = swap; }
            draw(&f, v); compare(&f);
        }
    }
}

static void test_texture(void)
{
    init_tables(0);
    for (int i = 0; i < TW * TH; i++) texture[i] = (uint8_t)(i * 3 + 1);
    texture[0] = 0; texture[7] = 255; texture[63] = 255;
    opaque[3] = opaque[9] = opaque[255] = 1;
    for (int i = 1; i < 256; i++) map[i] = (uint8_t)(255 - i);
    map[1] = 255;
    for (int mapping = 0; mapping < 2; mapping++) {
        for (int negative = 0; negative < 2; negative++) {
            for (int outside = 0; outside < 2; outside++) {
                snprintf(case_name, sizeof(case_name), "texture map=%d negative=%d outside=%d",
                         mapping, negative, outside);
                float low = outside ? -4 : 0, high = outside ? 12 : 8;
                if (negative) { float swap = low; low = high; high = swap; }
                spine_c8_vertex_t v[4] = {
                    {1, 2, low, low}, {17, 2, high, low},
                    {17, 14, high, high}, {1, 14, low, high},
                };
                for (int diagonal = 0; diagonal < 2; diagonal++) {
                    fixture_t f; init_fixture(&f, mapping ? map : NULL, -1);
                    draw_quad(&f, v, diagonal, diagonal); compare(&f);
                }
            }
        }
    }
    for (int source = 0; source <= 255; source++) {
        snprintf(case_name, sizeof(case_name), "source palette index %d", source);
        memset(texture, source, TW * TH);
        const spine_c8_vertex_t v[3] = {{0, 0, -1, 8}, {19, 0, 8, -1}, {0, 17, 8, 8}};
        for (int mapping = 0; mapping < 2; mapping++) {
            fixture_t f; init_fixture(&f, mapping ? map : NULL, -1);
            draw(&f, v); compare(&f);
        }
    }
}

static uint32_t random_value(void)
{
    static uint32_t state = 0xd15c8001u;
    state = state * 1664525u + 1013904223u;
    return state;
}

static void test_random_affine_uv(void)
{
    init_tables(0);
    for (int i = 0; i < TW * TH; i++) texture[i] = (uint8_t)(random_value() >> 24);
    for (int i = 0; i < 256; i++) { opaque[i] = i % 3 == 0; map[i] = (uint8_t)(i ^ 0x55); }
    map[0] = 0;
    for (int iteration = 0; iteration < 600; iteration++) {
        snprintf(case_name, sizeof(case_name), "random affine UV %d", iteration);
        spine_c8_vertex_t v[3];
        int sign = iteration & 1 ? 1 : -1;
        for (int i = 0; i < 3; i++) {
            v[i].x = ((int)(random_value() % 192) - 48) * .25f;
            v[i].y = ((int)(random_value() % 168) - 40) * .25f;
            // Dyadic gradients keep UV samples away from texel boundaries despite fixed-point stepping.
            v[i].u = sign * (v[i].x * .25f + v[i].y * .5f) + .0625f;
            v[i].v = sign * (v[i].x * .5f - v[i].y * .25f) + .0625f;
        }
        fixture_t f; init_fixture(&f, iteration & 2 ? map : NULL, -1);
        draw(&f, v); compare(&f);
    }
}

int main(int argc, char **argv)
{
    const char *suite = argc > 1 ? argv[1] : "all";
    int all = strcmp(suite, "all") == 0;
    if (argc > 2 || (!all && strcmp(suite, "edges") && strcmp(suite, "geometry") &&
                     strcmp(suite, "texture") && strcmp(suite, "random"))) {
        fprintf(stderr, "usage: %s [all|edges|geometry|texture|random]\n", argv[0]);
        return 2;
    }
    if (all || !strcmp(suite, "edges")) test_shared_edges();
    if (all || !strcmp(suite, "geometry")) test_geometry();
    if (all || !strcmp(suite, "texture")) test_texture();
    if (all || !strcmp(suite, "random")) test_random_affine_uv();
    printf("PASS: %u triangle draws, %u checks; shared edges, winding, clipping, UV, palette, pitch and guards\n",
           draws, checks);
    return 0;
}
