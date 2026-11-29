#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <lvgl/src/draw/sw/lv_draw_sw.h>
#include "config.h"
#include "render/ui_palette.h"
#include "screen_applist.h"
#include "screen_oplist.h"
#include "screen_manager.h"
#include "ui/font_registry.h"
#include "ui/ui_theme.h"
#include "ui_backend.h"
#include "ui_metrics.h"
#include "utils/respath.h"

static lv_group_t *group;
static screen_id_t destination;
static int app_count, op_count, playing, launched = -1;
static char names[PRTS_OPERATORS_MAX][40], icon_path[sizeof(((ui_op_entry_t *)0)->logo_path)];
static bool running[APPS_MAX];
static uint32_t now;
static unsigned inputs, frames, entry_reads;
static uint8_t indexed[UI_WIDTH];

lv_group_t *screens_group(void) { return group; }
void screen_show(screen_id_t id) { destination = id; }
int ui_backend_applist_count(void) { return app_count; }
int ui_backend_oplist_count(void) { return op_count; }
int ui_backend_oplist_current(void) { return playing; }

bool ui_backend_applist_get(int i, ui_app_entry_t *out)
{
    if (i < 0 || i >= app_count) return false;
    ++entry_reads;
    *out = (ui_app_entry_t){.name = names[i], .desc = "应用说明和较长的第二行文字",
        .logo_path = i % 3 ? icon_path : "", .version = "1.0", .kind = "后台应用",
        .state = running[i] ? UI_APP_BG : UI_APP_STOPPED, .sd = i % 2 == 0};
    return true;
}

bool ui_backend_oplist_get(int i, ui_op_entry_t *out)
{
    if (i < 0 || i >= op_count) return false;
    memset(out, 0, sizeof(*out));
    snprintf(out->name, sizeof(out->name), "%s", names[i]);
    if (i % 3) snprintf(out->logo_path, sizeof(out->logo_path), "%s", icon_path);
    out->res = "720";
    return true;
}

void ui_backend_oplist_select(int i) { playing = i; }
bool ui_backend_applist_select(int i)
{
    assert(i >= 0 && i < app_count);
    launched = i;
    return true;
}

static uint32_t tick(void) { return now; }

static void flush(lv_display_t *d, const lv_area_t *a, uint8_t *p)
{
    unsigned stride = lv_display_get_buf_active(d)->header.stride;
    for (int y = a->y1; y <= a->y2; ++y, p += stride)
        ui_palette_row(indexed, (const uint32_t *)p, lv_area_get_width(a));
    if (lv_display_flush_is_last(d)) ++frames;
    lv_display_flush_ready(d);
}

static void advance(unsigned elapsed)
{
    now += elapsed;
    lv_refr_now(NULL);
}

static unsigned descendants(lv_obj_t *obj)
{
    unsigned count = 0, children = lv_obj_get_child_count(obj);
    for (unsigned i = 0; i < children; ++i) count += 1 + descendants(lv_obj_get_child(obj, i));
    return count;
}

static unsigned check(lv_obj_t *root, bool applications, int expected, int count, bool settled)
{
    lv_obj_t *window = lv_obj_get_child(root, 0), *track = lv_obj_get_child(window, 0);
    lv_obj_t *brief = lv_obj_get_child(root, 1), *counter = lv_obj_get_child(brief, -1);
    char text[32];
    snprintf(text, sizeof(text), "%02d / %02d", count ? expected + 1 : 0, count);
    assert(!strcmp(lv_label_get_text(counter), text));
    lv_area_t viewport;
    lv_obj_get_coords(window, &viewport);
    unsigned visible = 0, marked = 0, slots = lv_obj_get_child_count(track);
    int previous = -1;
    for (unsigned i = 0; i < slots; ++i) {
        lv_obj_t *row = lv_obj_get_child(track, i);
        if (lv_obj_has_flag(row, LV_OBJ_FLAG_HIDDEN)) continue;
        lv_obj_t *name = lv_obj_get_child_by_type(row, 0, &lv_label_class);
        assert(name);
        unsigned id;
        assert(sscanf(lv_label_get_text(name), "%u", &id) == 1 && id < (unsigned)count);
        if (previous >= 0) assert((int)id == previous + 1);
        previous = id;
        assert(lv_obj_has_state(row, LV_STATE_CHECKED) == (id == (unsigned)expected));
        marked += lv_obj_has_state(row, LV_STATE_CHECKED);
        lv_obj_t *mark = lv_obj_get_child(row, -1);
        bool has_mark = applications ? running[id] : id == (unsigned)playing;
        assert(lv_obj_has_flag(mark, LV_OBJ_FLAG_HIDDEN) != has_mark);
        if (!settled) continue;
        lv_area_t a, n, m;
        lv_obj_get_coords(row, &a);
        lv_obj_get_coords(name, &n);
        lv_obj_get_coords(mark, &m);
        assert(n.y1 >= a.y1 && n.y2 <= a.y2);
        lv_obj_t *icon = lv_obj_get_child_by_type(row, 1, &lv_image_class);
        assert(icon);
        if (!lv_obj_has_flag(icon, LV_OBJ_FLAG_HIDDEN)) {
            lv_area_t art;
            lv_obj_get_coords(icon, &art);
            assert(lv_area_get_height(&art) == S(36));
            assert(art.y1 - a.y1 == S(12) && a.y2 - art.y2 == S(12));
        }
        if (has_mark) {
            assert(m.y1 >= a.y1 && m.y2 <= a.y2);
            if (applications) assert(n.x2 < m.x1);
        }
        if (a.y2 < viewport.y1 || a.y1 > viewport.y2) continue;
        assert(a.y1 >= viewport.y1 && a.y2 <= viewport.y2);
        ++visible;
    }
    assert(marked == (count > 0));
    if (settled) {
        assert(visible == LV_MIN((unsigned)count, slots - 2));
        if (count > 10) assert(visible == (applications ? 5u : 4u));
    }
    return visible;
}

static void press(int *selected, int direction)
{
    assert(screen_applist_key(direction > 0 ? LV_KEY_RIGHT : LV_KEY_LEFT));
    *selected = LV_CLAMP(0, *selected + direction, app_count - 1);
    ++inputs;
}

static void move(lv_obj_t *page, int *selected, int direction, unsigned elapsed)
{
    press(selected, direction);
    screen_applist_tick();
    advance(elapsed);
    check(page, true, *selected, app_count, elapsed >= 200);
}

static void check_burst(lv_obj_t *page, lv_obj_t *home, int *selected)
{
    /* 将状态轮询与输入批次分开，单独计算这次导航需要的行绑定。 */
    now += 301;
    screen_applist_tick();
    unsigned reads = entry_reads, draws = frames;
    for (int i = 0; i < app_count + 3; ++i) press(selected, 1);
    for (int i = 0; i < 6; ++i) press(selected, -1);
    press(selected, 1);
    assert(*selected == app_count - 6);
    assert(entry_reads == reads && frames == draws);
    screen_applist_tick();
    lv_obj_t *track = lv_obj_get_child(lv_obj_get_child(page, 0), 0);
    assert(entry_reads > reads && entry_reads - reads <= lv_obj_get_child_count(track) + 1);
    reads = entry_reads;
    screen_applist_tick();
    assert(entry_reads == reads);
    advance(200);
    assert(frames == draws + 1);
    check(page, true, *selected, app_count, true);

    press(selected, 1);
    press(selected, 1);
    screen_applist_key(LV_KEY_ENTER);
    assert(launched == *selected && destination == SCREEN_SPINNER);
    lv_screen_load(home);
    lv_screen_load(page);
    advance(200);
    check(page, true, *selected, app_count, true);
    press(selected, -1);
    screen_applist_key(LV_KEY_ESC);
    assert(destination == SCREEN_MAINMENU);
    lv_screen_load(home);
    lv_screen_load(page);
    advance(200);
    check(page, true, *selected, app_count, true);

    for (int i = 0; i < app_count + 2; ++i) press(selected, -1);
    screen_applist_tick();
    advance(200);
    assert(!*selected);
    check(page, true, 0, app_count, true);
}

static void exercise(int theme, lv_obj_t *home)
{
    ui_theme_apply(theme);
    ui_palette_prepare();
    app_count = 0;
    lv_obj_t *page = screen_applist_create();
    lv_screen_load(page);
    advance(200);
    check(page, true, 0, 0, true);
    launched = -1;
    screen_applist_key(LV_KEY_ENTER);
    assert(launched == -1);
    int selected = 0;
    app_count = 1;
    now += 301;
    screen_applist_tick();
    move(page, &selected, 1, 200);
    app_count = APPS_MAX;
    now += 301;
    screen_applist_tick();
    advance(200);
    unsigned rows = check(page, true, selected, app_count, true);
    unsigned objects = descendants(page), before = inputs, before_frames = frames;
    check_burst(page, home, &selected);
    for (unsigned cycle = 0; cycle < 2; ++cycle) {
        for (int dir = 1; dir >= -1; dir -= 2) {
            for (int i = 0; i < app_count + 2; ++i)
                move(page, &selected, dir, i % 8 ? 8 : 200);
            advance(200);
            check(page, true, selected, app_count, true);
            assert(selected == (dir > 0 ? app_count - 1 : 0));
            assert(descendants(page) == objects);
            destination = SCREEN_APPLIST;
            screen_applist_key(LV_KEY_ENTER);
            assert(launched == selected && destination == SCREEN_SPINNER);
            lv_screen_load(home);
            lv_screen_load(page);
            advance(200);
            check(page, true, selected, app_count, true);
        }
    }
    for (int i = 0; i < app_count / 2; ++i) move(page, &selected, 1, 8);
    for (unsigned i = 0; i < 40; ++i) move(page, &selected, i % 2 ? -1 : 1, 8);
    running[selected] = !running[selected];
    now += 301;
    screen_applist_tick();
    advance(200);
    check(page, true, selected, app_count, true);
    running[selected] = !running[selected];
    app_count = 3;
    now += 301;
    screen_applist_tick();
    advance(200);
    check(page, true, 2, app_count, true);
    assert(descendants(page) == objects);
    screen_applist_key(LV_KEY_ESC);
    assert(destination == SCREEN_MAINMENU);
    printf("应用 %d×%d 主题%d：%d 项，显示 %u 行，%u 次导航，%u 次刷新，%u 个子对象\n",
           UI_WIDTH, UI_HEIGHT, theme, APPS_MAX, rows, inputs - before, frames - before_frames, objects);
    lv_screen_load(home);
    lv_obj_delete(page);
    op_count = PRTS_OPERATORS_MAX;
    playing = 0;
    lv_obj_t *ops = screen_oplist_create();
    lv_screen_load(ops);
    advance(200);
    /* 第二套主题继承上一轮干员页的选中位置。 */
    int position = theme ? 1 : 0;
    rows = check(ops, false, position, op_count, true);
    screen_oplist_key(LV_KEY_RIGHT);
    screen_oplist_tick();
    advance(200);
    check(ops, false, position + 1, op_count, true);
    printf("干员 %d×%d 主题%d：%d 项，显示 %u 行\n", UI_WIDTH, UI_HEIGHT, theme, op_count, rows);
    lv_screen_load(home);
    lv_obj_delete(ops);
}

int main(void)
{
    respath_init();
#ifdef LV_DRAW_SW_HAS_SET_THREADED
    lv_draw_sw_set_threaded(false);
#endif
    lv_init();
    lv_tick_set_cb(tick);
    lv_display_t *display = lv_display_create(UI_WIDTH, UI_HEIGHT);
    assert(display);
    static uint32_t stripe[UI_WIDTH * 128];
    lv_display_set_color_format(display, LV_COLOR_FORMAT_ARGB8888);
    lv_display_set_buffers(display, stripe, NULL, sizeof(stripe), LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(display, flush);
    group = lv_group_create();
    font_registry_init();
    for (int i = 0; i < PRTS_OPERATORS_MAX; ++i)
        snprintf(names[i], sizeof(names[i]), "%03u 中文混排 Long Name", (unsigned)i);
    int length = snprintf(icon_path, sizeof(icon_path), "%s", respath_lvfs("defaulticon.png"));
    assert(length > 0 && (size_t)length < sizeof(icon_path));
    for (int i = 0; i < APPS_MAX; ++i) running[i] = i % 3 == 0;
    lv_obj_t *home = lv_screen_active();
    exercise(0, home);
    exercise(1, home);
    lv_display_delete(display);
    puts("PASS: 长列表滚动、快速反向、首尾、选中、后台标记、刷新与复用");
    return 0;
}
