#include <assert.h>
#include <stdint.h>
#include <time.h>
static uint32_t clock_ms;
static int test_clock_gettime(clockid_t clock_id, struct timespec *ts)
{
    assert(clock_id == CLOCK_MONOTONIC);
    ts->tv_sec = clock_ms / 1000;
    ts->tv_nsec = (clock_ms % 1000) * 1000000L;
    return 0;
}
#define clock_gettime test_clock_gettime
#include "../src/driver/key_enc_evdev.c"
#undef clock_gettime

static screen_id_t screen = SCREEN_SPINNER;
static unsigned interactions, power_short, power_double, power_long, proceeds, cancels;
static bool shutdown;
static unsigned feedback_count, feedback_progress, keys, extra_holds;
static bool feedback_down;
static int feedback_x;
static uint32_t last_key;
static key_enc_evdev_t context;

screen_id_t screens_current(void) { return screen; }
bool screens_supports_extra_hold(void) { return screen == SCREEN_OPLIST && !shutdown; }
void screens_extra_hold(void) { assert(screens_supports_extra_hold()); ++extra_holds; }
bool overlay_spine_interact(void) { ++interactions; return true; }
bool screen_confirm_is_shutdown(void) { return shutdown; }
void screens_touch_feedback(bool down, int position, unsigned progress)
{
    ++feedback_count;
    feedback_down = down;
    feedback_x = position;
    feedback_progress = progress;
}
void *lv_indev_get_driver_data(const lv_indev_t *indev) { (void)indev; return &context; }
void screen_confirm_set_input_sources(bool touch, bool buttons) { (void)touch; (void)buttons; }
void screens_power_short(void) { ++power_short; }
void screens_power_double(void) { ++power_double; }
void screens_power_long(void) { ++power_long; }
void screen_confirm_shutdown_proceed(void) { ++proceeds; }
void screen_confirm_shutdown_cancel(void) { ++cancels; }
static int slide_seen = -1;
void screen_confirm_shutdown_slide(int progress) { slide_seen = progress; }

static bool capture_key(uint32_t key)
{
    ++keys;
    last_key = key;
    return true;
}

static void write_frame(int fd, uint32_t time, int x, bool down, int flags)
{
    struct input_event events[] = {
        {.type = EV_ABS, .code = ABS_X, .value = x},
        {.type = EV_ABS, .code = ABS_MISC, .value = flags},
        {.type = EV_KEY, .code = BTN_TOUCH, .value = down},
        {.type = EV_SYN, .code = SYN_REPORT}
    };
    for (unsigned i = 0; i < sizeof(events)/sizeof(events[0]); ++i) {
        events[i].time.tv_sec = time / 1000;
        events[i].time.tv_usec = time % 1000 * 1000;
    }
    assert(write(fd, events, sizeof(events)) == (ssize_t)sizeof(events));
}

static void read_at(input_backend_t *b, uint32_t time)
{
    b->scan_at = clock_ms = time;
    for (int i = 0; i <= PULSE_MAX; ++i) {
        lv_indev_data_t data = {0};
        key_enc_evdev_read_cb(NULL, &data);
        assert(data.state == LV_INDEV_STATE_RELEASED);
        if (!data.continue_reading) return;
    }
    assert(0 && "输入回放未排空");
}

static void check_extra_hold(input_backend_t *b, int fd)
{
    unsigned expected_keys = keys;
    screen = SCREEN_OPLIST;
    write_frame(fd, 8000, 400, true, TOUCH_VALID);
    read_at(b, 8600);
    assert(feedback_down && feedback_progress == 100 && keys == expected_keys && !extra_holds);
    write_frame(fd, 8900, 403, true, TOUCH_VALID);
    read_at(b, 8900);
    assert(feedback_down && feedback_progress == 150);
    write_frame(fd, 9199, 403, false, 0);
    read_at(b, 9300);
    ++expected_keys;
    assert(!feedback_down && keys == expected_keys && last_key == LV_KEY_ESC && !extra_holds);

    write_frame(fd, 10000, 400, true, TOUCH_VALID);
    read_at(b, 11199);
    assert(feedback_progress == 199 && !extra_holds);
    read_at(b, 11200);
    assert(feedback_down && feedback_progress == 200 && extra_holds == 1);
    write_frame(fd, 11300, 800, true, TOUCH_VALID);
    read_at(b, 12000);
    assert(feedback_down && feedback_progress == 200 && keys == expected_keys && extra_holds == 1);
    write_frame(fd, 12100, 800, false, 0);
    read_at(b, 12100);
    assert(!feedback_down && keys == expected_keys && extra_holds == 1);

    write_frame(fd, 13000, 400, true, TOUCH_VALID);
    write_frame(fd, 14200, 400, false, 0);
    read_at(b, 14400);
    assert(!feedback_down && keys == expected_keys && extra_holds == 2);
    write_frame(fd, 15000, 400, true, TOUCH_VALID);
    write_frame(fd, 15600, 400, false, 0);
    read_at(b, 16500);
    ++expected_keys;
    assert(!feedback_down && keys == expected_keys && last_key == LV_KEY_ESC && extra_holds == 2);

    write_frame(fd, 17000, 400, true, TOUCH_VALID);
    write_frame(fd, 17700, 400 + TOUCH_MOVE_SLOP, true, TOUCH_VALID);
    write_frame(fd, 17800, 400, true, TOUCH_VALID);
    read_at(b, 18200);
    assert(feedback_down && !feedback_progress && keys == expected_keys && extra_holds == 2);
    write_frame(fd, 18300, 400, false, 0);
    write_frame(fd, 19000, 400, true, TOUCH_VALID);
    write_frame(fd, 19700, 400, true, TOUCH_CANCEL);
    write_frame(fd, 20300, 400, false, 0);
    read_at(b, 20300);
    assert(!feedback_down && keys == expected_keys && extra_holds == 2);

    write_frame(fd, 21000, 400, true, TOUCH_VALID);
    read_at(b, 21800);
    screen = SCREEN_SETTINGS;
    read_at(b, 22200);
    assert(!feedback_down && keys == expected_keys && extra_holds == 2);
    write_frame(fd, 22300, 400, false, 0);
    read_at(b, 22300);
    assert(!feedback_down && keys == expected_keys && extra_holds == 2);

    screen = SCREEN_OPLIST;
    write_frame(fd, 23000, 400, true, TOUCH_VALID);
    read_at(b, 24199);
    write_frame(fd, 24201, 400 + TOUCH_NAV_STEP, true, TOUCH_VALID);
    read_at(b, 24201);
    ++expected_keys;
    assert(feedback_down && !feedback_progress && keys == expected_keys &&
           last_key == LV_KEY_RIGHT && extra_holds == 2);
    write_frame(fd, 24300, 400 + TOUCH_NAV_STEP, false, 0);
    read_at(b, 24300);
    assert(!feedback_down && keys == expected_keys && extra_holds == 2);
}

static void check_evdev_frames(void)
{
    int fd[2];
    assert(pipe(fd) == 0);
    assert(fcntl(fd[0], F_SETFL, O_NONBLOCK) == 0);
    input_backend_t b = {0};
    for (int i = 0; i < KEY_ENC_EVDEV_MAX_FDS; ++i) b.sources[i].fd = -1;
    b.sources[0] = (input_source_t){.fd = fd[0], .touch = true, .range = 1023};
    context.backend = &b;
    context.input_cb = capture_key;
    screen = SCREEN_SETTINGS;

    write_frame(fd[1], 1000, 417, true, TOUCH_VALID);
    read_at(&b, 1000);
    assert(feedback_down && feedback_x == 417 && feedback_progress == 0 && !keys);
    read_at(&b, 1300);
    assert(feedback_progress == 50);
    read_at(&b, 1600);
    assert(feedback_progress == 100 && keys == 1 && last_key == LV_KEY_ESC);
    write_frame(fd[1], 1680, 417, false, 0);
    read_at(&b, 1780);
    assert(!feedback_down && keys == 1);

    write_frame(fd[1], 2000, 510, true, TOUCH_VALID);
    write_frame(fd[1], 2601, 510, false, 0);
    read_at(&b, 2800);
    assert(!feedback_down && keys == 2 && last_key == LV_KEY_ESC);
    read_at(&b, 2850);
    assert(keys == 2);

    write_frame(fd[1], 3000, 510, true, TOUCH_VALID);
    write_frame(fd[1], 3040, 710, true, TOUCH_VALID);
    read_at(&b, 3650);
    assert(feedback_down && feedback_x == 710 && !feedback_progress);
    assert(keys == 3 && last_key == LV_KEY_RIGHT);
    write_frame(fd[1], 3700, 710, false, 0);
    read_at(&b, 3700);
    assert(!feedback_down && keys == 3);

    write_frame(fd[1], 4000, 310, true, TOUCH_VALID);
    write_frame(fd[1], 4100, 310, true, TOUCH_MULTI);
    read_at(&b, 4650);
    assert(!feedback_down && keys == 3);
    write_frame(fd[1], 4700, 310, false, 0);
    read_at(&b, 4700);
    assert(!feedback_down && keys == 3);
    write_frame(fd[1], 4800, 0, true, TOUCH_VALID);
    write_frame(fd[1], 4840, 1023, true, TOUCH_VALID);
    read_at(&b, 4840);
    assert(keys == 9 && last_key == LV_KEY_RIGHT && !b.pulse_count);
    write_frame(fd[1], 5000, 1023, false, 0);
    read_at(&b, 5000);

    shutdown = true;
    sync_mode(&b);
    unsigned done = proceeds;
    write_frame(fd[1], 6000, 100, true, TOUCH_VALID);
    read_at(&b, 6000);
    assert(slide_seen == 0 && proceeds == done);
    write_frame(fd[1], 6100, 100 + 128, true, TOUCH_VALID);
    read_at(&b, 6100);
    assert(slide_seen == 128 * 255 / 256 && proceeds == done);
    write_frame(fd[1], 6200, 100, false, 0);
    read_at(&b, 6200);
    assert(slide_seen == 0 && proceeds == done);
    write_frame(fd[1], 7000, 100, true, TOUCH_VALID);
    write_frame(fd[1], 7100, 100 + 256, true, TOUCH_VALID);
    read_at(&b, 7100);
    assert(slide_seen == 255);
    write_frame(fd[1], 7200, 100 + 256, false, 0);
    read_at(&b, 7200);
    assert(slide_seen == 255 && proceeds == done + 1);
    shutdown = false;
    sync_mode(&b);
    check_extra_hold(&b, fd[1]);
    close(fd[0]);
    close(fd[1]);
}

int main(void)
{
    input_backend_t b = {0};
    touch_gesture_t gesture = {0};
    int steps;
    assert(touch_gesture_frame(&gesture, true, 500, TOUCH_VALID, 100, false, false, &steps) == INPUT_NONE);
    input_action_t tap = touch_gesture_frame(&gesture, false, 500, 0, 200, false, false, &steps);
    assert(tap == INPUT_TOUCH_TAP);
    action(&b, tap);
    assert(interactions == 1 && b.pulse_count == 0);
    pulse(&b, LV_KEY_LEFT);
    pulse(&b, LV_KEY_ENTER);
    action(&b, INPUT_TOUCH_HOLD);
    assert(interactions == 1 && b.pulse_count == 0);

    screen = SCREEN_OPLIST;
    sync_mode(&b);
    action(&b, tap);
    assert(interactions == 1 && b.pulse_count == 1 && b.pulses[0] == LV_KEY_ENTER);
    action(&b, INPUT_TOUCH_HOLD);
    assert(b.pulse_count == 2 && b.pulses[1] == LV_KEY_ESC);
    pulse(&b, LV_KEY_RIGHT);
    assert(b.pulses[2] == LV_KEY_RIGHT);

    screen = SCREEN_SPINNER;
    s_muted = true;
    sync_mode(&b);
    action(&b, tap);
    assert(interactions == 1 && b.pulse_count == 0 && feedback_count && !feedback_down);
    s_muted = false;
    shutdown = true;
    sync_mode(&b);
    action(&b, tap);
    assert(interactions == 1);
    action(&b, INPUT_TOUCH_DOWN_CONFIRM);
    action(&b, INPUT_POWER_CANCEL);
    assert(proceeds == 1 && cancels == 1);
    shutdown = false;
    sync_mode(&b);
    action(&b, INPUT_POWER_MENU);
    action(&b, INPUT_POWER_DISPLAYIMG);
    action(&b, INPUT_POWER_SHUTDOWN);
    assert(power_short == 1 && power_double == 1 && power_long == 1);
    check_evdev_frames();
    puts("PASS: Spine 轻触、列表导航、两段长按与进度、滑动及切页取消、关机输入");
    return 0;
}
