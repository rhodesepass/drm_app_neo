#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <zlib.h>
#include <fcntl.h>
#include <libdrm/drm.h>
#include <libdrm/drm_mode.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#include <lvgl/src/draw/sw/lv_draw_sw.h>

#include "config.h"
#include "render/ui_palette.h"
#include "ui_screens/row_cache.h"
#include "screen_manager.h"
#include "screens/screen_mainmenu.h"
#include "ui/font_registry.h"
#include "ui/ui_theme.h"
#include "utils/respath.h"

static uint8_t *frame;
static unsigned pitch = UI_WIDTH;
static clockid_t bench_clock = CLOCK_MONOTONIC;
static bool checksum = true;
static uint32_t sim_ms;
static unsigned pixels, flushes;
static uint64_t convert_ns;
static bool redraw_all;

lv_group_t *screens_group(void) { return NULL; }
void screen_show(screen_id_t page) { (void)page; abort(); }
static uint32_t sim_tick(void) { return sim_ms; }

static uint64_t now_ns(void)
{
    struct timespec ts;
    clock_gettime(bench_clock, &ts);
    return (uint64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

static void flush(lv_display_t *display, const lv_area_t *area, uint8_t *src)
{
    uint64_t start = now_ns();
    unsigned stride = lv_display_get_buf_active(display)->header.stride;
    int width = lv_area_get_width(area);
    uint8_t *dst = frame + area->y1 * pitch + area->x1;
    if (!menu_row_cache_flush(display, area, src, stride, dst, pitch)) {
        for (int y = area->y1; y <= area->y2; ++y, src += stride, dst += pitch)
            ui_palette_row(dst, (const uint32_t *)src, width);
    }
    convert_ns += now_ns() - start;
    pixels += lv_area_get_size(area);
    ++flushes;
    lv_display_flush_ready(display);
}

static void refresh(const char *action, int step, int tick, uint64_t start)
{
    lv_anim_refr_now();
    if (redraw_all) lv_obj_invalidate(lv_screen_active());
    lv_refr_now(NULL);
    uint64_t elapsed = now_ns() - start;
    printf("%s,%d,%d,%u,%u,%" PRIu64 ",%" PRIu64 ",", action, step,
           tick, pixels, flushes, elapsed, convert_ns);
    if (checksum) {
        uLong crc = 0;
        for (int y = 0; y < UI_HEIGHT; ++y)
            crc = crc32(crc, frame + y * pitch, UI_WIDTH);
        printf("%08lx", (unsigned long)crc);
    }
    putchar('\n');
    pixels = flushes = 0;
    convert_ns = 0;
}

/* 创建单独的离屏 BO，复用播放器的 dumb mmap 路径，保留正在扫描的前景。 */
static uint8_t *map_output(const char *path, int *fd, size_t *bytes)
{
    if (!path) return calloc(UI_HEIGHT, UI_WIDTH);
    struct drm_mode_create_dumb create = {.width = UI_WIDTH, .height = UI_HEIGHT, .bpp = 8};
    *fd = open(path, O_RDWR | O_CLOEXEC);
    if (*fd < 0 || ioctl(*fd, DRM_IOCTL_MODE_CREATE_DUMB, &create) < 0) return NULL;
    struct drm_mode_map_dumb map = {.handle = create.handle};
    if (ioctl(*fd, DRM_IOCTL_MODE_MAP_DUMB, &map) < 0) return NULL;
    *bytes = create.size;
    pitch = create.pitch;
    uint8_t *out = mmap(NULL, *bytes, PROT_READ | PROT_WRITE, MAP_SHARED, *fd, map.offset);
    return out == MAP_FAILED ? NULL : out;
}

int main(int argc, char **argv)
{
    int theme = argc > 1 ? atoi(argv[1]) : 0;
    int lines = argc > 2 ? atoi(argv[2]) : 16;
    bool threaded = false;
    const char *drm_path = NULL;
    unsigned cycles = 1;
    for (int i = 3; i < argc; ++i) {
        if (strcmp(argv[i], "full") == 0) redraw_all = true;
        else if (strcmp(argv[i], "threaded") == 0) threaded = true;
        else if (strcmp(argv[i], "cpu") == 0) bench_clock = CLOCK_THREAD_CPUTIME_ID;
        else if (strcmp(argv[i], "no-crc") == 0) checksum = false;
        else if (strcmp(argv[i], "--drm") == 0 && i + 1 < argc) drm_path = argv[++i];
        else if (strcmp(argv[i], "--cycles") == 0 && i + 1 < argc) {
            cycles = (unsigned)atoi(argv[++i]);
            if (cycles < 1 || cycles > 100) return 2;
        }
        else return 2;
    }
    if (theme < 0 || theme >= ui_theme_count() || lines < 1 || lines > UI_HEIGHT)
        return 2;
    int fd = -1;
    size_t mapped_bytes = 0;
    frame = map_output(drm_path, &fd, &mapped_bytes);
    if (!frame) { perror("分配 C8 输出"); return 1; }
    respath_init();
#ifdef LV_DRAW_SW_HAS_SET_THREADED
    lv_draw_sw_set_threaded(threaded);
#else
    threaded = true;
#endif
    fprintf(stderr, "软件绘制线程：%s\n", threaded ? "独立线程" : "UI 线程");
    lv_init();
    lv_tick_set_cb(sim_tick);
    lv_display_t *display = lv_display_create(UI_WIDTH, UI_HEIGHT);
    size_t size = (size_t)UI_WIDTH * sizeof(uint32_t) * lines;
    void *buffer = malloc(size);
    if (!buffer || !display) return 1;
    lv_display_set_color_format(display, LV_COLOR_FORMAT_ARGB8888);
    lv_display_set_buffers(display, buffer, NULL, size, LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(display, flush);
    menu_row_cache_use_display(display);
    font_registry_init();
    ui_theme_apply(theme);
    ui_palette_prepare();

    puts("action,step,tick,pixels,flushes,total_ns,convert_ns,c8_crc32");
    uint64_t start = now_ns();
    lv_screen_load(screen_mainmenu_create());
    refresh("open", 0, 0, start);
    for (unsigned step = 0; step < 12 * cycles; ++step) {
        start = now_ns();
        screen_mainmenu_key(step % 12 < 6 ? LV_KEY_RIGHT : LV_KEY_LEFT);
        for (int tick = 0; tick < 6; ++tick) {
            sim_ms += LV_DEF_REFR_PERIOD;
            refresh("nav", step, tick, start);
            start = now_ns();
        }
    }
    fprintf(stderr, "主菜单行缓存：%zu 字节\n", menu_row_cache_bytes());
    lv_display_delete(display);
    free(buffer);
    if (fd >= 0) {
        munmap(frame, mapped_bytes);
        close(fd);
    } else free(frame);
    return 0;
}
