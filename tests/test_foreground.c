#include <assert.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "lvgl.h"
#include "overlay/spine.h"
#include "overlay/transitions.h"
#include "render/c8pal.h"
#include "spine/spine_c8.h"
#include "utils/cacheassets.h"
#include "utils/misc.h"

static overlay_t overlay;
static uint8_t scanout[OVERLAY_BUF_BYTES];
static uint32_t hardware_palette[256];
static atomic_bool menu;
static atomic_int plane_x, plane_y, plane_alpha;
static bool fail_read, fail_hide;
static bool fail_palette;
static struct { int x, y, alpha; } poses[16];
static unsigned pose_count;
static atomic_bool record_poses;
static void (*check_pixels)(void);
static spine_c8_t *spine_reference;
static bool reference_loop;

static bool on_screen(int x, int y, int alpha)
{
    return alpha > 0 && x > -OVERLAY_WIDTH && x < OVERLAY_WIDTH &&
           y > -OVERLAY_HEIGHT && y < OVERLAY_HEIGHT;
}

static void record_pose(int x, int y, int alpha)
{
    if (!record_poses) return;
    assert(pose_count < sizeof(poses) / sizeof(poses[0]));
    poses[pose_count].x = x;
    poses[pose_count].y = y;
    poses[pose_count++].alpha = alpha;
    if (on_screen(x, y, alpha) && check_pixels) check_pixels();
}

static void observe(void (*pixels)(void))
{
    pose_count = 0;
    check_pixels = pixels;
    record_poses = true;
}

static void check_reveal(void)
{
    int alpha = 0, x = -OVERLAY_WIDTH;
    unsigned visible = 0;
    for (unsigned i = 0; i < pose_count; ++i) {
        if (!on_screen(poses[i].x, poses[i].y, poses[i].alpha)) continue;
        assert(poses[i].alpha > alpha && poses[i].x >= x && !poses[i].y);
        alpha = poses[i].alpha;
        x = poses[i].x;
        ++visible;
        if (visible == 1) assert(alpha < 255 && x < 0);
    }
    assert(visible >= 2 && alpha == 255 && x == 0);
    record_poses = false;
}

int drm_warpper_allocate_buffer(drm_warpper_t *drm, int id, buffer_object_t *fb)
{
    assert(id == DRM_WARPPER_LAYER_OVERLAY);
    *fb = (buffer_object_t){.vaddr = scanout, .pitch = OVERLAY_WIDTH, .size = sizeof(scanout)};
    return 0;
}

int drm_warpper_mount_layer(drm_warpper_t *drm, int id, int x, int y, buffer_object_t *fb)
{
    assert(fb->vaddr == scanout);
    plane_x = x;
    plane_y = y;
    plane_alpha = 255;
    return 0;
}

int drm_warpper_free_buffer(drm_warpper_t *drm, int id, buffer_object_t *fb) { return 0; }
int drm_warpper_flush_layer(drm_warpper_t *drm, int id) { return 0; }

int drm_warpper_get_layer_pose(drm_warpper_t *drm, int id, int *x, int *y, int *alpha)
{
    assert(drm == overlay.drm_warpper && id == DRM_WARPPER_LAYER_OVERLAY);
    if (fail_read) return -1;
    *x = plane_x;
    *y = plane_y;
    *alpha = plane_alpha;
    return 0;
}

int drm_warpper_set_layer_pose(drm_warpper_t *drm, int id, int x, int y, int alpha, bool wait)
{
    assert(drm == overlay.drm_warpper && id == DRM_WARPPER_LAYER_OVERLAY);
    assert(!atomic_load(&menu));
    if (record_poses) assert(wait);
    if (fail_hide && !alpha) return -1;
    record_pose(x, y, alpha);
    plane_x = x;
    plane_y = y;
    plane_alpha = alpha;
    return 0;
}

int drm_warpper_set_layer_coord(drm_warpper_t *drm, int id, int x, int y)
{
    assert(!atomic_load(&menu));
    if (record_poses && check_pixels) assert(!on_screen(x, y, plane_alpha));
    plane_x = x;
    plane_y = y;
    return 0;
}

int drm_warpper_set_layer_alpha(drm_warpper_t *drm, int id, int alpha)
{
    assert(!atomic_load(&menu));
    if (record_poses && check_pixels) assert(!on_screen(plane_x, plane_y, alpha));
    plane_alpha = alpha;
    return 0;
}

int drm_warpper_set_palette(drm_warpper_t *drm, const uint32_t colors[256])
{
    assert(!atomic_load(&menu));
    if (record_poses && check_pixels) assert(!on_screen(plane_x, plane_y, plane_alpha));
    if (fail_palette) return -1;
    memcpy(hardware_palette, colors, sizeof(hardware_palette));
    return 0;
}

static void enter_menu(void)
{
    assert(overlay_ui_acquire(&overlay));
    assert(plane_alpha == 0);
    atomic_store(&menu, true);
    memset(scanout, 0xa7, sizeof(scanout));
    memset(hardware_palette, 0, sizeof(hardware_palette));
}

static bool leave_menu(void)
{
    for(size_t i = 0; i < sizeof(scanout); i++) assert(scanout[i] == 0xa7);
    /* 保留菜单毒值，漏画的行会在第一个可见步骤被像素检查捕获。 */
    plane_alpha = 0;
    plane_x = 16;
    plane_y = OVERLAY_HEIGHT;
    atomic_store(&menu, false);
    return overlay_ui_release(&overlay);
}

static void unexpected_visible(void) { assert(0 && "空前景不应显示"); }

static void check_ark_pixels(void)
{
    assert(scanout[OVERLAY_ARKNIGHTS_RECT_OFFSET_X] == C8PAL_DYN_BASE);
    assert(scanout[0] == C8PAL_DYN_BASE);
    assert(!memchr(scanout, 0xa7, sizeof(scanout)));
    assert(!hardware_palette[0] && hardware_palette[C8PAL_DYN_BASE] == 0xff336699);
}

static void check_arknights(void)
{
    static cacheassets_t assets;
    static uint8_t pixel = C8PAL_DYN_BASE;
    cacheassets_init(&assets, &pixel, sizeof(pixel));
    for (int i = 0; i < CACHE_ASSETS_MAX_ASSET_MAX; ++i) {
        assets.asset_w[i] = assets.asset_h[i] = 1;
        assets.asset_addr[i] = &pixel;
    }
    olopinfo_params_t params = {.type = OPINFO_TYPE_ARKNIGHTS, .c8_pool_n = 1,
                                .c8_pool = {0xff336699}, .color = 0xff336699};
    enter_menu();
    overlay_opinfo_show(&overlay, &params);
    observe(unexpected_visible);
    fail_palette = true;
    assert(!leave_menu());
    assert(overlay.ui_owned && !on_screen(plane_x, plane_y, plane_alpha));
    fail_palette = false;
    observe(check_ark_pixels);
    assert(overlay_ui_release(&overlay));
    check_reveal();

    enter_menu();
    observe(check_ark_pixels);
    assert(leave_menu());
    check_reveal();
    assert(overlay_opinfo_start_exit(&overlay));
    assert(!overlay.opinfo);
    overlay_opinfo_finish_exit(&overlay);
    assert(!overlay.overlay_timer_handle && !overlay.overlay_used);
    assert(!on_screen(plane_x, plane_y, plane_alpha));

    overlay_opinfo_show(&overlay, &params);
    assert(overlay_opinfo_start_exit(&overlay));
    enter_menu();
    overlay_opinfo_finish_exit(&overlay);
    assert(!overlay.overlay_timer_handle);
    assert(leave_menu());
    assert(!on_screen(plane_x, plane_y, plane_alpha));

    overlay_opinfo_show(&overlay, &params);
    enter_menu();
    assert(!overlay_opinfo_start_exit(&overlay));
    overlay_abort(&overlay);
    assert(leave_menu());
}

static uint8_t idle_snapshot[OVERLAY_BUF_BYTES];

static void check_idle_snapshot(void)
{
    assert(!memcmp(idle_snapshot, scanout, sizeof(scanout)));
}

static void check_display_timer(prts_timer_t *timers)
{
    olopinfo_element_t image = {.type = OPINFO_EL_IMAGE, .image_w=1, .image_h=1};
    image.image_addr = calloc(1,sizeof(uint32_t));
    assert(image.image_addr);
    olopinfo_params_t p = {.type=OPINFO_TYPE_BLUEARCHIVE,.element_count=1,.elements=&image};
    overlay_opinfo_show(&overlay, &p);
    assert(!image.image_addr);
    prts_timer_handle_t entry = overlay.overlay_timer_handle;
    assert(entry);
    usleep(OPINFO_PASS_DURATION_US + 480000);
    assert(overlay_ui_acquire(&overlay));
    assert(overlay.overlay_timer_handle == entry);
    pthread_mutex_lock(&timers->mtx);
    int active = 0;
    for(int i = 1; i <= PRTS_TIMER_MAX; ++i){
        const prts_timer_slot_t *slot = &timers->slots[i];
        if(!slot->active || slot->userdata != &overlay) continue;
        assert(slot->interval_us == 1000000 / 30);
        ++active;
    }
    pthread_mutex_unlock(&timers->mtx);
    assert(active == 1);
    memcpy(idle_snapshot, scanout, sizeof(scanout));
    assert(memchr(idle_snapshot, C8PAL_IDX_WHITE, sizeof(idle_snapshot)));
    enter_menu();
    usleep(150000);
    observe(check_idle_snapshot);
    assert(leave_menu());
    check_reveal();
    assert(overlay_opinfo_start_exit(&overlay));
    pthread_mutex_lock(&overlay.foreground_lock);
    assert(overlay.overlay_timer_handle == entry);
    pthread_mutex_unlock(&overlay.foreground_lock);
    overlay_opinfo_finish_exit(&overlay);
    assert(!overlay.overlay_timer_handle && !overlay.overlay_used);
}

static void middle_callback(void *stage, bool last)
{
    assert(atomic_fetch_add((atomic_int *)stage, 1) == 0);
}

static void check_acquire_retry(void)
{
    unsigned generation = overlay.foreground_generation;
    const int x = 37, y = 21, alpha = 177;
    plane_x = x; plane_y = y; plane_alpha = alpha;
    memset(scanout, 1, sizeof(scanout));
    observe(NULL);
    fail_read = true;
    assert(!overlay_ui_acquire(&overlay) && !pose_count);
    assert(!overlay.ui_owned && overlay.foreground_generation == generation);
    fail_read = false;
    fail_hide = true;
    assert(!overlay_ui_acquire(&overlay));
    assert(!overlay.ui_owned && overlay.foreground_generation == generation);
    assert(plane_alpha == alpha && plane_x == x && plane_y == y);
    fail_hide = false;
    observe(NULL);
    enter_menu();
    assert(overlay.ui_owned && pose_count >= 2);
    int last_x = x, last_alpha = alpha;
    for (unsigned i = 0; i < pose_count; ++i) {
        assert(poses[i].x <= last_x && poses[i].y == y && poses[i].alpha < last_alpha);
        last_x = poses[i].x;
        last_alpha = poses[i].alpha;
    }
    assert(last_x < x && last_alpha == 0);
    assert(overlay.foreground_generation == generation + 1);
    unsigned steps = pose_count;
    assert(overlay_ui_acquire(&overlay) && pose_count == steps);
    observe(unexpected_visible);
    assert(leave_menu());
    assert(!on_screen(plane_x, plane_y, plane_alpha));

    plane_x = OVERLAY_WIDTH; plane_y = y; plane_alpha = alpha;
    observe(NULL);
    enter_menu();
    assert(pose_count == 1 && !poses[0].alpha);
    olopinfo_params_t empty = {.type = OPINFO_TYPE_NONE};
    overlay_opinfo_show(&overlay, &empty);
    observe(unexpected_visible);
    assert(leave_menu());
    record_poses = false;
}

static void end_callback(void *stage, bool last)
{
    assert(atomic_fetch_add((atomic_int *)stage, 1) == 1);
}

typedef void (*transition_fn)(overlay_t *, oltr_callback_t *, oltr_params_t *);

static void check_transition(transition_fn start, bool already_in_menu)
{
    atomic_int stage = 0;
    oltr_params_t params = {.duration = 100000, .background_color = 0xffffffff};
    oltr_callback_t *cb = calloc(1, sizeof(*cb));
    assert(cb);
    *cb = (oltr_callback_t){.middle_cb = middle_callback, .end_cb = end_callback,
                           .middle_cb_userdata = &stage, .end_cb_userdata = &stage, .on_heap = true};
    if(already_in_menu) enter_menu();
    start(&overlay, cb, &params);
    if(!already_in_menu) enter_menu();
    uint64_t deadline = get_mono_us() + 3000000;
    while(atomic_load(&stage) != 2){
        assert(get_mono_us() < deadline);
        usleep(2000);
    }
    assert(leave_menu());
}

static float wait_for_pose(float after)
{
    uint64_t deadline = get_mono_us() + 3000000;
    overlay_spine_status_t status;
    for(;;){
        overlay_spine_status(&status);
        if(status.active && status.time > after) return status.time;
        assert(get_mono_us() < deadline);
        usleep(2000);
    }
}

static void check_spine_pixels(void)
{
    overlay_spine_status_t status;
    overlay_spine_status(&status);
    spine_c8_stats_t stats;
    assert(spine_c8_render(spine_reference, status.time, reference_loop, 0.8f, 0, 0, &stats) == 0);
    assert(memchr(scanout, 1, sizeof(scanout)));
    assert(memcmp(scanout, spine_c8_pixels(spine_reference), sizeof(scanout)) == 0);
    assert(!hardware_palette[0] && hardware_palette[1] == spine_c8_palette(spine_reference)[1]);
}

static void check_spine(const char *path, bool loop)
{
    const float scale = 0.8f;
    char error[512];
    spine_c8_t *reference = spine_c8_open(path, OVERLAY_WIDTH, OVERLAY_HEIGHT, error, sizeof(error));
    if(!reference) fprintf(stderr, "%s\n", error);
    assert(reference);
    spine_reference = reference;
    reference_loop = loop;
    olopinfo_params_t params = {.type = OPINFO_TYPE_SPINE, .spine_loop = loop,
                                .spine_speed = loop ? 1 : 1000, .spine_scale = scale, .duration = 100000};
    assert(strlen(path) < sizeof(params.spine_path));
    strcpy(params.spine_path, path);
    overlay_opinfo_show(&overlay, &params);
    float visible = wait_for_pose(loop ? -1 : spine_c8_duration(reference) - 0.001f);
    enter_menu();
    if (loop) {
        float hidden = wait_for_pose(visible);
        observe(check_spine_pixels);
        assert(leave_menu());
        wait_for_pose(hidden);
    } else {
        observe(unexpected_visible);
        fail_palette = true;
        assert(!leave_menu() && overlay.ui_owned);
        fail_palette = false;
        observe(check_spine_pixels);
        assert(overlay_ui_release(&overlay));
    }
    uint64_t deadline = get_mono_us() + 3000000;
    while(atomic_load(&plane_alpha) != 255){
        assert(get_mono_us() < deadline);
        usleep(2000);
    }

    pthread_mutex_lock(&overlay.foreground_lock);
    check_reveal();
    check_spine_pixels();
    assert(plane_alpha == 255 && plane_x == 0 && plane_y == 0);
    pthread_mutex_unlock(&overlay.foreground_lock);
    overlay_abort(&overlay);
    spine_c8_close(reference);
}

static void check_exact_image_palette(void)
{
    char source[] = "/tmp/epass-exact-palette-XXXXXX";
    int fd = mkstemp(source);
    assert(fd >= 0);
    close(fd);
    char indexes[80], colors[80];
    snprintf(indexes, sizeof(indexes), "%s.q32.c8i", source);
    snprintf(colors, sizeof(colors), "%s.q32.c8pal", source);
    uint32_t pixels[36] = {0x07123456}, palette[32];
    uint32_t original[32];
    for(unsigned i = 0; i < 32; ++i){
        uint32_t alpha = i == 31 ? 255 : 8 + 4 * i;
        original[i] = (alpha << 24) | (i * 255);
    }
    memcpy(pixels + 1, original, sizeof(original));
    pixels[33] = pixels[1];
    pixels[34] = pixels[32];
    assert(c8pal_load_or_quantize(source, pixels, 36, 1, 32, palette) == 32);
    assert(pixels[0] == 0 && pixels[35] == 0);
    assert(!memcmp(pixels + 1, original, sizeof(original)));
    assert(!memcmp(palette, original, sizeof(original)));
    assert(access(indexes, F_OK) == -1 && access(colors, F_OK) == -1);
    pixels[35] = 0xff001234;
    assert(c8pal_load_or_quantize(source, pixels, 36, 1, 32, palette) > 0);
    assert(unlink(indexes) == 0 && unlink(colors) == 0);
    assert(unlink(source) == 0);
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    check_exact_image_palette();
    drm_warpper_t drm = {0};
    layer_animation_t animation;
    prts_timer_t timers = {0};
    lv_init();
    assert(prts_timer_init(&timers) == 0);
    assert(layer_animation_init(&animation, &drm) == 0);
    assert(overlay_init(&overlay, &drm, &animation) == 0);
    c8pal_init(&drm);
    check_acquire_retry();
    transition_fn transitions[] = {overlay_transition_fade, overlay_transition_move, overlay_transition_swipe};
    for(size_t i = 0; i < sizeof(transitions) / sizeof(transitions[0]); i++){
        check_transition(transitions[i], false);
        check_transition(transitions[i], true);
    }
    check_arknights();
    check_display_timer(&timers);
    check_spine(argv[1], true);
    check_spine(argv[1], false);
    prts_timer_destroy(&timers);
    overlay_destroy(&overlay);
    puts("PASS: 前景接管淡出、离屏与空白保持、失败重试、转场回调、ARK 与 Spine 完整帧和调色板淡入");
    return 0;
}
