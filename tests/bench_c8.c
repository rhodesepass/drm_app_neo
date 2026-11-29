#define _POSIX_C_SOURCE 200809L
#include "c8_trace.h"
#include "render/ui_palette.h"
#include "ui/ui_theme.h"
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <libdrm/drm.h>
#include <libdrm/drm_mode.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <zlib.h>

#ifdef C8_REPLAY_RECT
void ui_palette_rect(uint8_t *, size_t, const uint8_t *, size_t, int, int);
#endif

struct block { struct c8_chunk area; uint8_t *encoded; };
struct trace {
    uint32_t theme, roles[UI_C_COUNT], original[256];
    unsigned count;
    struct block blocks[512];
};
struct target { int fd; uint32_t pitch, handle; size_t size; uint8_t *base; };
struct metric { uint64_t wall, cpu; unsigned pixels, blocks, mismatches, rgb_error, alpha_error; };
static _Alignas(8) uint8_t raw[C8_MAX_PIXELS * 5];
static const struct trace *active;
static int theme_id;
static const uint32_t *palette;
static bool check_nearest;
static unsigned palette_count, nearest_diff, worse_than_original, improved_pixels;

int ui_theme_current(void) { return theme_id; }
bool ui_theme_is_dark(void) { return theme_id == 0; }
lv_color_t ui_color(ui_color_role_t role) { return lv_color_hex(active->roles[role]); }

static void fail(const char *s) { perror(s); exit(1); }
static uint64_t now(clockid_t clock)
{
    struct timespec ts;
    if (clock_gettime(clock, &ts)) fail("clock_gettime");
    return (uint64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

static void load(const char *name, struct trace *t)
{
    FILE *fp = fopen(name, "rb");
    if (!fp) fail(name);
    char magic[8];
    if (fread(magic, 1, sizeof(magic), fp) != 8 || memcmp(magic, C8_TRACE_MAGIC, 8) ||
        fread(&t->theme, sizeof(t->theme), 1, fp) != 1 || t->theme > 1 ||
        fread(t->roles, sizeof(t->roles), 1, fp) != 1 ||
        fread(t->original, sizeof(t->original), 1, fp) != 1) fail("C8 回放头");
    struct c8_chunk a;
    size_t n;
    while ((n = fread(&a, 1, sizeof(a), fp))) {
        if (n != sizeof(a) || t->count >= 512 || !a.w || !a.h ||
            a.frame > C8_LAST_FRAME || a.w > C8_W || a.h > C8_H ||
            a.x > C8_W - a.w || a.y > C8_H - a.h || a.w*a.h > C8_MAX_PIXELS ||
            !a.compressed || a.compressed > compressBound(a.w*a.h*5)) fail("C8 分块");
        struct block *b = &t->blocks[t->count++];
        b->area = a;
        b->encoded = malloc(a.compressed);
        if (!b->encoded || fread(b->encoded, 1, a.compressed, fp) != a.compressed) fail("C8 数据");
    }
    if (ferror(fp) || !t->count) fail("C8 读取");
    fclose(fp);
}

static void open_target(struct target *dst, const char *device)
{
    if (!device) {
        dst->fd = -1;
        dst->pitch = C8_W;
        dst->size = C8_W * C8_H;
        dst->base = calloc(1, dst->size);
        if (!dst->base) fail("calloc");
        return;
    }
    dst->fd = open(device, O_RDWR | O_CLOEXEC);
    if (dst->fd < 0) fail(device);
    struct drm_mode_create_dumb create = {.width=C8_W, .height=C8_H, .bpp=8};
    if (ioctl(dst->fd, DRM_IOCTL_MODE_CREATE_DUMB, &create) < 0) fail("CREATE_DUMB");
    struct drm_mode_map_dumb map = {.handle=create.handle};
    if (ioctl(dst->fd, DRM_IOCTL_MODE_MAP_DUMB, &map) < 0) fail("MAP_DUMB");
    dst->handle = create.handle; dst->pitch = create.pitch; dst->size = create.size;
    dst->base = mmap(NULL, dst->size, PROT_READ|PROT_WRITE, MAP_SHARED, dst->fd, map.offset);
    if (dst->base == MAP_FAILED) fail("mmap");
}

static int distance(uint32_t a, uint32_t b)
{
    int da = (int)(a >> 24) - (int)(b >> 24);
    int dr = (int)((a >> 16) & 255) - (int)((b >> 16) & 255);
    int dg = (int)((a >> 8) & 255) - (int)((b >> 8) & 255);
    int db = (int)(a & 255) - (int)(b & 255);
    return da*da*4 + dr*dr + dg*dg*2 + db*db;
}

static void compare(struct metric *m, const uint32_t *src, const uint8_t *got,
                    const uint8_t *expected, unsigned width)
{
    uint32_t previous = 0;
    uint8_t best = 0;
    for (unsigned x = 0; x < width; ++x) {
        if (check_nearest) {
            uint32_t color = src[x];
            if (!x || color != previous) {
                best = 0;
                int d = INT32_MAX;
                if ((color >> 24) >= 5) for (unsigned i = 1; i < palette_count; ++i) {
                    int candidate = distance(color, active->original[i]);
                    if (candidate < d) { d = candidate; best = i; }
                }
                previous = color;
            }
            nearest_diff += best != got[x];
            int old = distance(color, active->original[expected[x]]);
            int diff = distance(color, palette[got[x]]) - old;
            worse_than_original += diff > 0;
            improved_pixels += diff < 0;
        }
        if (got[x] == expected[x]) continue;
        ++m->mismatches;
        uint32_t a = palette[got[x]], b = active->original[expected[x]];
        for (int shift = 0; shift < 32; shift += 8) {
            unsigned delta = abs((int)((a >> shift) & 255) - (int)((b >> shift) & 255));
            unsigned *maximum = shift == 24 ? &m->alpha_error : &m->rgb_error;
            if (delta > *maximum) *maximum = delta;
        }
    }
}

static struct metric convert_frame(unsigned frame_id, const struct target *dst, int check)
{
    struct metric m = {0};
    for (unsigned i = 0; i < active->count; ++i) {
        const struct block *b = &active->blocks[i];
        const struct c8_chunk *a = &b->area;
        if (a->frame != frame_id) continue;
        unsigned pixels = a->w*a->h;
        uLongf len = pixels * 5;
        if (uncompress(raw, &len, b->encoded, a->compressed) != Z_OK || len != pixels * 5)
            fail("C8 解压");
        uint8_t *start = dst->base + a->y*dst->pitch + a->x;
        uint64_t c0 = now(CLOCK_THREAD_CPUTIME_ID), t0 = now(CLOCK_MONOTONIC);
#ifdef C8_REPLAY_RECT
        ui_palette_rect(start, dst->pitch, raw, a->w * sizeof(uint32_t), a->w, a->h);
#else
        const uint32_t *src = (const uint32_t *)raw;
        for (unsigned y = 0; y < a->h; ++y)
            ui_palette_row(start + y * dst->pitch, src + y * a->w, a->w);
#endif
        m.wall += now(CLOCK_MONOTONIC) - t0;
        m.cpu += now(CLOCK_THREAD_CPUTIME_ID) - c0;
        ++m.blocks; m.pixels += pixels;
        if (check) for (unsigned y = 0; y < a->h; ++y)
            compare(&m, (const uint32_t *)raw + y*a->w, start + y*dst->pitch,
                    raw + pixels*4 + y*a->w, a->w);
    }
    return m;
}

enum { MAX_ROUNDS=63, SCENES=4 };
static int u64_order(const void *p, const void *q)
{
    uint64_t a = *(const uint64_t *)p, b = *(const uint64_t *)q;
    return (a > b) - (a < b);
}

static unsigned bench(const struct trace *t, const struct target *dst, unsigned rounds)
{
    static const char *const names[SCENES] = {"open_cold", "full_warm", "focus", "scroll"};
    struct metric checked[SCENES] = {0};
    uint64_t wall[SCENES][MAX_ROUNDS], cpu[SCENES][MAX_ROUNDS];
    unsigned bad = 0;
    active = t;
    for (palette_count = 1; palette_count < 256 && t->original[palette_count]; ++palette_count) {}
    nearest_diff = worse_than_original = improved_pixels = 0;
    for (unsigned round = 0; round <= rounds; ++round) {
        theme_id = 1 - t->theme; ui_palette_prepare();
        theme_id = t->theme; palette = ui_palette_prepare();
        /* 小调色板的有效区之后可能保留上个主题的颜色。 */
        for (unsigned slot = 0; slot < 256 && (!slot || t->original[slot]); ++slot)
            if (palette[slot] != t->original[slot]) fail("主题调色板不一致");
        struct metric sample[SCENES];
        sample[0] = convert_frame(0, dst, !round);
        sample[1] = convert_frame(0, dst, !round);
        for (unsigned f = 1; f <= C8_LAST_FRAME; ++f) {
            struct metric m = convert_frame(f, dst, !round);
            if (!round) bad += m.mismatches;
            if (f == 2) sample[2] = m;
            if (f == C8_LAST_FRAME) sample[3] = m;
        }
        if (!round) bad += sample[0].mismatches + sample[1].mismatches;
        for (unsigned i = 0; i < SCENES; ++i) {
            if (!round) checked[i] = sample[i];
            else {
                wall[i][round-1] = sample[i].wall;
                cpu[i][round-1] = sample[i].cpu;
            }
        }
    }
    for (unsigned i = 0; i < SCENES; ++i) {
        qsort(wall[i], rounds, sizeof(uint64_t), u64_order);
        qsort(cpu[i], rounds, sizeof(uint64_t), u64_order);
        struct metric *m = &checked[i];
        printf("theme=%u dst=%s scene=%s pixels=%u flushes=%u cpu_p50_ms=%.3f "
               "wall_p50_ms=%.3f wall_p95_ms=%.3f diff=%u max_rgb=%u max_alpha=%u\n",
               t->theme, dst->fd<0?"heap":"drm", names[i], m->pixels, m->blocks, cpu[i][rounds/2]/1e6,
               wall[i][rounds/2]/1e6, wall[i][(rounds*95+99)/100-1]/1e6,
               m->mismatches, m->rgb_error, m->alpha_error);
    }
    printf("theme=%u trace_diff=%u\n", t->theme, bad);
    if (check_nearest)
        printf("theme=%u nearest_diff=%u improved_pixels=%u worse_pixels=%u\n",
               t->theme, nearest_diff, improved_pixels, worse_than_original);
    return bad;
}

int main(int argc, char **argv)
{
    const char *device = NULL;
    int rounds = 11, check = 0;
    if (argc < 3) {
        fprintf(stderr, "%s menu0.c8 menu1.c8 [--drm /dev/dri/cardN] [--rounds 奇数] [--exact] [--nearest]\n", argv[0]);
        return 2;
    }
    for (int i = 3; i < argc; ++i) {
        if (!strcmp(argv[i], "--drm") && i + 1 < argc) device = argv[++i];
        else if (!strcmp(argv[i], "--rounds") && i + 1 < argc) rounds = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--exact")) check = 1;
        else if (!strcmp(argv[i], "--nearest")) check_nearest = true;
        else return 2;
    }
    if (rounds <= 0 || rounds > MAX_ROUNDS || !(rounds&1)) return 2;
    struct target dst = {0};
    open_target(&dst, device);
    printf("pitch=%u rounds=%d\n", dst.pitch, rounds);
    unsigned bad = 0;
    for (int i = 1; i <= 2; ++i) {
        struct trace t = {0};
        load(argv[i], &t);
        bad += bench(&t, &dst, rounds);
        for (unsigned j = 0; j < t.count; ++j) free(t.blocks[j].encoded);
    }
    if (dst.fd >= 0) {
        munmap(dst.base, dst.size);
        struct drm_mode_destroy_dumb destroy = {.handle=dst.handle};
        if (ioctl(dst.fd, DRM_IOCTL_MODE_DESTROY_DUMB, &destroy) < 0) fail("DESTROY_DUMB");
        close(dst.fd);
    } else free(dst.base);
    return check && bad ? 3 : 0;
}
