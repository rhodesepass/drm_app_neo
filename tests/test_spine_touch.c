#include <assert.h>
#include "../src/driver/key_enc_evdev.c"

static screen_id_t screen = SCREEN_SPINNER;
static unsigned interactions, power_short, power_double, power_long, proceeds, cancels;
static bool shutdown, longpress;

screen_id_t screens_current(void) { return screen; }
bool overlay_spine_interact(void) { ++interactions; return true; }
bool screen_confirm_is_shutdown(void) { return shutdown; }
bool screen_oplist_touch_longpress(void) { return longpress; }
void screens_power_short(void) { ++power_short; }
void screens_power_double(void) { ++power_double; }
void screens_power_long(void) { ++power_long; }
void screen_confirm_shutdown_proceed(void) { ++proceeds; }
void screen_confirm_shutdown_cancel(void) { ++cancels; }

int main(void)
{
    input_backend_t b = {0};
    touch_gesture_t gesture = {0};
    int steps;
    assert(touch_gesture_frame(&gesture, true, 500, TOUCH_VALID, 100, false, &steps) == INPUT_NONE);
    input_action_t tap = touch_gesture_frame(&gesture, false, 500, 0, 200, false, &steps);
    assert(tap == INPUT_TOUCH_TAP);
    action(&b, tap);
    assert(interactions == 1 && b.pulse_count == 0);
    pulse(&b, LV_KEY_LEFT);
    pulse(&b, LV_KEY_ENTER);
    action(&b, INPUT_TOUCH_HOLD);
    assert(interactions == 1 && b.pulse_count == 0);

    screen = SCREEN_OPLIST;
    action(&b, tap);
    assert(interactions == 1 && b.pulse_count == 1 && b.pulses[0] == LV_KEY_ENTER);
    action(&b, INPUT_TOUCH_HOLD);
    assert(b.pulse_count == 2 && b.pulses[1] == LV_KEY_ESC);
    longpress = true;
    action(&b, INPUT_TOUCH_HOLD);
    assert(b.pulse_count == 2);
    pulse(&b, LV_KEY_RIGHT);
    assert(b.pulses[2] == LV_KEY_RIGHT);

    screen = SCREEN_SPINNER;
    s_muted = true;
    sync_mode(&b);
    action(&b, tap);
    assert(interactions == 1 && b.pulse_count == 0);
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
    puts("PASS: gesture tap to Spine, menu navigation unchanged, Spinner swipe/hold suppressed, mute/shutdown barriers, power actions");
    return 0;
}
