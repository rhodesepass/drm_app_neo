#include "system/bmc_ble_ctrl.h"
#include "system/badge_library.h"
#include "system/streetpass.h"
#include "ui_screens/screens/badge_editor.h"
#include "ui_screens/screens/card_input.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

bool bmc_ble_get_name(bmc_ble_name_info_t *out)
{
    *out = (bmc_ble_name_info_t){.alias = "博士"};
    return true;
}

static void select_label(card_input_t *in, const char *label)
{
    for (int i = 0; i < card_input_count(in); ++i) {
        char buf[32];
        if (strstr(card_input_label(in, i, buf), label)) {
            card_input_move(in, i - card_input_index(in));
            card_input_choose(in);
            return;
        }
    }
    assert(0 && "missing input option");
}

static void test_input(void)
{
    card_input_t in;
    card_input_begin(&in, "e", 4);
    select_label(&in, "拼音");
    select_label(&in, "b");
    select_label(&in, "bo");
    select_label(&in, "博");
    select_label(&in, "博");
    assert(!strcmp(in.text, "e博"));
    assert(!card_input_back(&in));
    select_label(&in, "空格");
    assert(in.full && !strcmp(in.text, "e博"));
    select_label(&in, "退格");
    assert(!strcmp(in.text, "e"));
    select_label(&in, "大写");
    select_label(&in, "P");
    select_label(&in, "P");
    assert(!strcmp(in.text, "eP"));
    assert(!card_input_back(&in));
    select_label(&in, "清空");
    assert(!*in.text && card_input_back(&in));
}

static void test_pixels(void)
{
    streetpass_card_t draft;
    assert(streetpass_get_own_card(&draft));
    streetpass_card_t original = draft;
    badge_editor_t e;
    badge_editor_begin(&e, &draft);
    assert(badge_editor_back(&e) == BADGE_EDITING);
    badge_editor_move(&e, BADGE_CLEAR);
    assert(badge_editor_press(&e, &draft) == BADGE_EDITING);
    badge_editor_move(&e, -BADGE_CLEAR);
    badge_editor_press(&e, &draft);
    assert(e.phase == BADGE_ROW);
    badge_editor_move(&e, -e.y);
    uint8_t expected[256] = {0};
    for (int y = 0; y < 32; ++y) {
        badge_editor_press(&e, &draft);
        assert(e.phase == BADGE_PIXEL);
        badge_editor_move(&e, -e.x);
        for (int x = 0; x < 32; ++x) {
            assert(e.x == x && e.y == y);
            assert(badge_pixel(&e, x, y) == 0);
            badge_editor_press(&e, &draft);
            expected[y * 8 + x / 4] |= 0x80 >> (2 * (x % 4));
            assert(!memcmp(e.card.pixels, expected, sizeof(expected)));
            badge_editor_move(&e, 1);
        }
        badge_editor_back(&e);
        badge_editor_move(&e, 1);
    }
    assert(e.x == 0 && e.y == 0);
    badge_editor_press(&e, &draft);
    badge_editor_press(&e, &draft);
    assert(badge_pixel(&e, 0, 0) == 0);
    badge_editor_back(&e);
    badge_editor_back(&e);
    badge_editor_move(&e, BADGE_UNDO);
    assert(e.history == BADGE_HISTORY);
    badge_editor_press(&e, &draft);
    assert(badge_pixel(&e, 0, 0) == 2);
    badge_editor_move(&e, BADGE_PRESET - BADGE_UNDO);
    assert(badge_editor_press(&e, &draft) == BADGE_PICK);
    badge_editor_replace(&e, &original);
    badge_editor_move(&e, BADGE_UNDO - BADGE_PRESET);
    badge_editor_press(&e, &draft);
    assert(!memcmp(e.card.pixels, expected, sizeof(expected)));
    assert(!memcmp(e.card.palette, original.palette, sizeof(original.palette)));
    assert(badge_editor_back(&e) == BADGE_EDITING && e.phase == BADGE_DISCARD);
    badge_editor_move(&e, 1);
    assert(badge_editor_press(&e, &draft) == BADGE_CANCEL);
    assert(!memcmp(&draft, &original, sizeof(draft)));

    badge_editor_begin(&e, &draft);
    badge_editor_back(&e);
    badge_editor_move(&e, BADGE_CLEAR);
    badge_editor_press(&e, &draft);
    badge_editor_move(&e, BADGE_COLOR - BADGE_CLEAR);
    badge_editor_press(&e, &draft);
    assert(e.color == 3);
    badge_editor_move(&e, -1);
    badge_editor_press(&e, &draft);
    badge_editor_press(&e, &draft);
    badge_editor_press(&e, &draft);
    assert(badge_pixel(&e, 15, 15) == 3);
    badge_editor_back(&e);
    badge_editor_back(&e);
    badge_editor_move(&e, -1);
    assert(badge_editor_press(&e, &draft) == BADGE_APPLY);
    assert(!strcmp(original.peer_id, draft.peer_id));
    assert(!strcmp(original.name, draft.name) && !strcmp(original.bio, draft.bio));
    assert(streetpass_badge_index(&draft) == -1);
    assert(streetpass_save_card(&draft, false));
    streetpass_card_t saved;
    assert(streetpass_get_own_card(&saved));
    assert(!memcmp(saved.pixels, draft.pixels, sizeof(draft.pixels)));
}

static void test_palette(void)
{
    streetpass_card_t original;
    assert(streetpass_get_own_card(&original));
    for (int color = 0; color < 4; ++color) {
        streetpass_card_t draft = original;
        badge_editor_t e;
        badge_editor_begin(&e, &draft);
        badge_editor_back(&e);
        badge_editor_move(&e, BADGE_COLOR);
        for (int i = 0; i < (color - 2 + 4) % 4; ++i) badge_editor_press(&e, &draft);
        assert(e.color == color);
        badge_editor_move(&e, BADGE_MIX - BADGE_COLOR);
        badge_editor_press(&e, &draft);
        assert(e.phase == BADGE_CHANNEL);
        badge_editor_press(&e, &draft);
        badge_editor_move(&e, -64);
        badge_editor_back(&e);
        assert(e.phase == BADGE_CHANNEL && e.card.palette[color] == original.palette[color]);
        badge_editor_press(&e, &draft);
        badge_editor_move(&e, 64);
        badge_editor_press(&e, &draft);
        badge_editor_back(&e);
        assert(e.phase == BADGE_TOOLBAR && !e.history);
        assert(!memcmp(e.card.palette, original.palette, sizeof(original.palette)));

        badge_editor_press(&e, &draft);
        for (int i = 0; i < 3; ++i) {
            assert(e.channel == i);
            badge_editor_press(&e, &draft);
            badge_editor_move(&e, 64);
            assert(badge_channel_value(&e, i) == (i == BADGE_GREEN ? 63 : 31));
            badge_editor_move(&e, -64);
            assert(!badge_channel_value(&e, i));
            badge_editor_move(&e, i + 1);
            badge_editor_press(&e, &draft);
            badge_editor_move(&e, 1);
        }
        assert(e.channel == BADGE_ACCEPT && !e.history);
        badge_editor_press(&e, &draft);
        assert(e.phase == BADGE_TOOLBAR && e.history == 1);
        uint16_t expected[4];
        memcpy(expected, original.palette, sizeof(expected));
        expected[color] = (1 << 11) | (2 << 5) | 3;
        assert(!memcmp(e.card.palette, expected, sizeof(expected)));
        assert(!memcmp(&draft, &original, sizeof(draft)));
        badge_editor_move(&e, BADGE_DONE - BADGE_MIX);
        assert(badge_editor_press(&e, &draft) == BADGE_APPLY);
        assert(streetpass_save_card(&draft, false));
        streetpass_card_t saved;
        assert(streetpass_get_own_card(&saved));
        assert(!memcmp(saved.palette, expected, sizeof(expected)));
        assert(!memcmp(saved.pixels, original.pixels, sizeof(saved.pixels)));
        badge_editor_move(&e, BADGE_UNDO - BADGE_DONE);
        badge_editor_press(&e, &draft);
        assert(!e.history && !memcmp(e.card.palette, original.palette, sizeof(original.palette)));
    }
}

static void test_card(void)
{
    streetpass_card_t card, saved;
    streetpass_new_card(&card);
    assert(!strcmp(card.name, "博士"));
    assert(streetpass_get_own_card(&card));
    assert(streetpass_set_enabled(false, false));
    card.pixels[0] ^= 3;
    assert(streetpass_badge_index(&card) == -1);
    strcpy(card.name, "测试名片");
    card.bio[0] = 0;
    for (int i = 0; i < 51; ++i) strcat(card.bio, "字");
    assert(streetpass_save_card(&card, false));
    strcat(card.bio, "A");
    assert(!streetpass_save_card(&card, false));
    card.bio[153] = 0;
    assert(streetpass_get_own_card(&saved));
    assert(!strcmp(saved.peer_id, card.peer_id));
    assert(!strcmp(saved.name, card.name) && !strcmp(saved.bio, card.bio));
    assert(!memcmp(saved.pixels, card.pixels, sizeof(card.pixels)));
    assert(!memcmp(saved.palette, card.palette, sizeof(card.palette)));
    streetpass_status_t status;
    assert(streetpass_get_status(&status) && !status.enabled);
    strcpy(card.name, "   ");
    assert(!streetpass_save_card(&card, false));
}

static void test_presets(void)
{
    assert(streetpass_preset_count() == 24);
    badge_library_t lib = {0};
    streetpass_card_t draft = {0};
    badge_editor_t e;
    badge_editor_begin(&e, &draft);
    badge_editor_back(&e);
    badge_editor_move(&e, BADGE_PRESET);
    for (int i = 0; i < streetpass_preset_count(); ++i) {
        streetpass_card_t preset = {0};
        assert(badge_editor_press(&e, &draft) == BADGE_PICK);
        badge_picker_apply(&lib, 1 + i, &preset);
        assert(!preset.icon_kind && preset.preset_id == i);
        assert(badge_picker_index(&lib, &preset) == i + 1);
        badge_editor_replace(&e, &preset);
        assert(*streetpass_preset_name(i));
        assert(streetpass_badge_index(&preset) == i);
        assert(streetpass_badge_index(&e.card) == i);
        uint8_t by_id[32 * 32 * 4], by_pixels[32 * 32 * 4];
        streetpass_render_argb(&preset, by_id, 32);
        streetpass_render_argb(&e.card, by_pixels, 32);
        assert(!memcmp(by_id, by_pixels, sizeof(by_id)));
    }
    badge_picker_apply(&lib, 1, &draft);
    badge_editor_replace(&e, &draft);
    assert(streetpass_badge_index(&e.card) == 0);
    badge_editor_move(&e, BADGE_UNDO - BADGE_PRESET);
    badge_editor_press(&e, &draft);
    assert(streetpass_badge_index(&e.card) == streetpass_preset_count() - 1);
    assert(!strcmp(streetpass_preset_name(UINT16_MAX), streetpass_preset_name(0)));
}

static const char *batch;
static unsigned expected_ack;

bool test_pass_pop(unsigned ack, char *reply, size_t cap)
{
    if (ack) {
        assert(ack == expected_ack);
        batch = NULL;
    }
    int n = snprintf(reply, cap, "{\"items\":[%s]}", batch ? batch : "");
    return n > 0 && (size_t)n < cap;
}

static void test_inbox(void)
{
    char path[] = "/tmp/epass-read-XXXXXX";
    assert(SP_STORE_DIR[0] == '.' && mkdtemp(path) && !chdir(path));
    assert(!mkdir(SP_STORE_DIR, 0700));
    assert(!streetpass_unread_count());

    // A/C 为亮屏名片，B/D 为息屏名片。合并上报的两次偶遇都算未读。
    batch = "{\"seq\":1,\"ts\":200,\"count\":1,\"b64\":\"AgEAAAAAAAAAAQABAEEBAAOP\"},"
            "{\"seq\":2,\"ts\":400,\"count\":2,\"b64\":\"AgAAAAAAAAAAAgABAEICAH71\"},"
            "{\"seq\":3,\"ts\":100,\"count\":1,\"b64\":\"AgEAAAAAAAAAAwABAEMDAOLn\"},"
            "{\"seq\":4,\"ts\":300,\"count\":1,\"b64\":\"AgAAAAAAAAAABAABAEQEAF1M\"}";
    expected_ack = 4;
    const char *first = batch;
    assert(streetpass_sync_inbox() == 4);
    assert(streetpass_unread_count() == 5);
    batch = first;
    assert(streetpass_sync_inbox() == 4 && streetpass_unread_count() == 5);
    streetpass_card_t cards[STREETPASS_MAX_INBOX];
    assert(streetpass_load_inbox(cards, STREETPASS_MAX_INBOX) == 4);
    assert(!strcmp(cards[0].name, "B") && !cards[0].awake && cards[0].unread == 2);
    assert(!strcmp(cards[1].name, "D") && !strcmp(cards[2].name, "A") && cards[2].awake);
    assert(!strcmp(cards[3].name, "C"));
    assert(streetpass_mark_read(cards, 4, 0, 3) && streetpass_unread_count() == 1);
    assert(streetpass_mark_read(cards, 4, 0, 3) && streetpass_unread_count() == 1);

    batch = "{\"seq\":5,\"ts\":500,\"count\":0,\"b64\":\"AgAAAAAAAAAABAABAEQEAF1M\"}";
    expected_ack = 5;
    assert(streetpass_sync_inbox() == 1 && streetpass_unread_count() == 1);
    batch = "{\"seq\":6,\"ts\":600,\"count\":1,\"b64\":\"AgEAAAAAAAAAAwABAEMDAOLn\"}";
    expected_ack = 6;
    assert(streetpass_sync_inbox() == 1 && streetpass_unread_count() == 2);
    assert(streetpass_mark_read(cards, 4, 3, 3) && streetpass_unread_count() == 1);
    assert(streetpass_load_inbox(cards, 2) == 2);
    assert(!strcmp(cards[0].name, "C") && cards[0].count == 2 && cards[0].unread == 1);
    assert(!strcmp(cards[1].name, "D") && cards[1].count == 1 && !cards[1].unread);
    assert(streetpass_delete_peer(cards[0].peer_id, false) && !streetpass_unread_count());

    FILE *f = fopen(SP_STORE_DIR "/inbox.jsonl", "w");
    assert(f);
    for (unsigned i = 1; i <= 70; ++i)
        fprintf(f, "{\"peer_id\":\"%016x\",\"name\":\"x\",\"ts\":%u,\"count\":3}\n", i, 1000 - i);
    assert(!fclose(f));
    assert(streetpass_load_inbox(cards, STREETPASS_MAX_INBOX) == 64);
    assert(cards[0].ts == 999 && cards[63].ts == 936 && streetpass_unread_count() == 0);
    f = fopen(SP_STORE_DIR "/inbox.jsonl", "a");
    assert(f);
    fputs("{\"peer_id\":\"0000000000000001\",\"name\":\"new\",\"ts\":1200,\"count\":2,\"delta\":true}\n", f);
    assert(!fclose(f));
    assert(streetpass_load_inbox(cards, 1) == 1 && cards[0].count == 5 && cards[0].ts == 1200);
    assert(streetpass_unread_count() == 2);
    assert(streetpass_clear_inbox() && !streetpass_unread_count());
    assert(!rmdir(SP_STORE_DIR) && !chdir("/") && !rmdir(path));
}

static void test_library(void)
{
    char path[] = "/tmp/epass-badges-XXXXXX";
    assert(SP_STORE_DIR[0] == '.' && mkdtemp(path) && !chdir(path));
    badge_library_t lib;
    assert(badge_library_load(&lib) && !lib.count);
    streetpass_card_t other = {.preset_id = 14, .name = "他人的资料", .bio = "不应复制"};
    assert(!badge_library_add(&lib, &other, "收藏"));
    streetpass_set_badge(&other, 14);
    assert(!badge_library_add(&lib, &other, "收藏") && lib.count == 1);
    assert(!badge_library_rename(&lib, 0, "   "));
    assert(badge_library_rename(&lib, 0, "水壶"));
    streetpass_card_t draft = {.name = "我的资料", .bio = "签名"};
    badge_picker_apply(&lib, 0, &draft);
    assert(draft.icon_kind && streetpass_badge_index(&draft) == 14);
    assert(!strcmp(draft.name, "我的资料") && !strcmp(draft.bio, "签名"));
    badge_picker_apply(&lib, lib.count, &draft);
    assert(draft.icon_kind && streetpass_badge_index(&draft) == -1);
    for (size_t i = 0; i < sizeof(draft.pixels); ++i) assert(!draft.pixels[i]);
    for (int i = 1; i <= 14; ++i) {
        draft.pixels[0] = i;
        assert(!badge_library_add(&lib, &draft, "画稿"));
    }
    assert(!badge_library_rename(&lib, 1, "水壶"));
    assert(badge_library_move(&lib, 0, 14));
    assert(!badge_library_move(&lib, 0, lib.count));
    assert(!badge_library_delete(&lib, -1));
    assert(badge_library_delete(&lib, 1));
    assert(streetpass_clear_inbox());
    assert(badge_library_load(&lib) && lib.count == 14);
    assert(!strcmp(lib.items[13].name, "水壶"));
    assert(lib.items[1].pixels[0] == 3);
    assert(badge_library_move(&lib, 13, 0));
    assert(badge_picker_index(&lib, &other) == 0);
    assert(badge_library_delete(&lib, 0));
    assert(badge_picker_index(&lib, &other) == lib.count + 15);
    FILE *f = fopen(BADGE_LIBRARY_FILE, "ab");
    assert(f && fputc(1, f) == 1 && !fclose(f));
    assert(!badge_library_load(&lib) && !lib.count);
    assert(badge_library_add(&lib, &other, "收藏"));
    streetpass_factory_reset();
    assert(badge_library_load(&lib) && !lib.count);
    assert(!rmdir(SP_STORE_DIR) && !chdir("/") && !rmdir(path));
}

int main(void)
{
    test_input();
    test_pixels();
    test_palette();
    test_card();
    test_presets();
    test_inbox();
    test_library();
    return 0;
}
