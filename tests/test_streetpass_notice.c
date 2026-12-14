#include "screen_streetpass.h"
#include "screen_manager.h"
#include "system/bmc_ble_ctrl.h"
#include "system/streetpass.h"
#include "ui/font_registry.h"
#include "ui/ui_theme.h"
#include "utils/respath.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static lv_group_t *group;
lv_group_t *screens_group(void) { return group; }
void screen_show(screen_id_t id) { (void)id; abort(); }
void screen_clock_timestamp(uint32_t ts, char text[16]) { (void)ts; text[0] = 0; }
bool bmc_ble_get_name(bmc_ble_name_info_t *out)
{
    *out = (bmc_ble_name_info_t){.alias = "测试博士"};
    return true;
}

static void press(uint32_t key)
{
    assert(screen_streetpass_key(key));
}

static void check_state(bool card, bool enabled, bool confirmed, streetpass_mode_t mode)
{
    streetpass_status_t s;
    assert(streetpass_get_status(&s));
    assert(s.configured == card && s.enabled == enabled && s.confirmed == confirmed && s.mode == mode);
}

static void save_first_card(void)
{
    press(LV_KEY_RIGHT);
    press(LV_KEY_ENTER);
    for (int i = 0; i < 4; ++i) press(LV_KEY_RIGHT);
    press(LV_KEY_ENTER);
}

static void exercise(lv_obj_t *home, int theme, bool card_first)
{
    streetpass_factory_reset();
    ui_theme_apply(theme);
    lv_obj_t *page = screen_streetpass_create();
    lv_screen_load(page);
    press(LV_KEY_RIGHT);
    check_state(false, false, false, SP_MODE_AUTO);
    if (card_first) {
        press(LV_KEY_RIGHT);
        press(LV_KEY_ENTER);
        check_state(false, false, false, SP_MODE_AWAKE);
        save_first_card();
        press(LV_KEY_LEFT);
        press(LV_KEY_LEFT);
    }
    streetpass_mode_t mode = card_first ? SP_MODE_AWAKE : SP_MODE_AUTO;
    check_state(card_first, false, false, mode);
    press(LV_KEY_ENTER);
    press(LV_KEY_ENTER);
    check_state(card_first, false, false, mode);
    press(LV_KEY_ENTER);
    press(LV_KEY_RIGHT);
    press(LV_KEY_ESC);
    check_state(card_first, false, false, mode);
    press(LV_KEY_ENTER);
    press(LV_KEY_RIGHT);
    press(LV_KEY_ENTER);
    check_state(card_first, true, true, mode);
    press(LV_KEY_ENTER);
    check_state(card_first, false, true, mode);
    press(LV_KEY_ENTER);
    check_state(card_first, true, true, mode);
    assert(streetpass_set_enabled(false, false));
    press(LV_KEY_ENTER);
    check_state(card_first, false, true, mode);
    press(LV_KEY_ENTER);
    check_state(card_first, true, true, mode);
    if (!card_first) {
        press(LV_KEY_RIGHT);
        save_first_card();
    }
    check_state(true, true, true, mode);
    streetpass_card_t saved;
    assert(streetpass_get_own_card(&saved) && !strcmp(saved.name, "测试博士"));
    lv_screen_load(home);
    lv_obj_delete(page);
}

int main(void)
{
    char path[] = "/tmp/epass-notice-XXXXXX";
    respath_init();
    assert(SP_STORE_DIR[0] == '.' && mkdtemp(path) && !chdir(path));
    lv_init();
    lv_display_t *display = lv_display_create(720, 1280);
    group = lv_group_create();
    font_registry_init();
    lv_obj_t *home = lv_screen_active();
    for (int theme = 0; theme < ui_theme_count(); ++theme) {
        exercise(home, theme, false);
        exercise(home, theme, true);
    }
    lv_display_delete(display);
    streetpass_factory_reset();
    assert(!rmdir(SP_STORE_DIR) && !chdir("/") && !rmdir(path));
    return 0;
}
