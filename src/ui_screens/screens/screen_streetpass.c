#include "screen_streetpass.h"

#include "badge_editor.h"
#ifdef EPASS_RADIO
#include <epass_ime.h>
#else
#include "card_input.h"
#endif
#include "screen_clock.h"
#include "screen_common.h"
#include "screen_manager.h"
#include "system/badge_library.h"
#include "system/streetpass.h"
#include "ui/font_registry.h"
#include "ui/radio.h"
#include "ui_metrics.h"
#include "ui_screens/handoff.h"

#include <stdio.h>
#include <string.h>

typedef enum {
    SP_VIEW_MAIN = 0,
    SP_VIEW_NOTICE,
    SP_VIEW_INBOX,
    SP_VIEW_CARD_MENU,
    SP_VIEW_EDIT,
    SP_VIEW_INPUT,
    SP_VIEW_BADGE,
    SP_VIEW_PICKER,
    SP_VIEW_MANAGE,
    SP_VIEW_DELETE,
    SP_VIEW_RENAME,
} sp_view_t;

enum { EDIT_NAME, EDIT_BIO, EDIT_BADGE, EDIT_DRAW, EDIT_SAVE, EDIT_CANCEL };
enum { MANAGE_MOVE, MANAGE_RENAME, MANAGE_DELETE, MANAGE_CANCEL };
enum { CARD_RETURN, CARD_COLLECT, CARD_DELETE, CARD_BLOCK };
enum {
    SP_VISIBLE_ROWS = 5,
    SP_VALUE_X = 148,
    SP_POLL_MS = 1500,
    SP_MINI_PX = 32,
    SP_CARDS_PER_PAGE = 3,
    CELL = 9,
    GRID = CELL * BADGE_SIDE,
    PICK_COLS = 6,
    LOCAL_SLOTS = 2 * PICK_COLS,
    PRESET_SLOTS = 4 * PICK_COLS,
    PICK_SLOTS = LOCAL_SLOTS + PRESET_SLOTS,
};

static uint8_t mini_argb[S(SP_MINI_PX) * S(SP_MINI_PX) * 4];
static uint32_t card_argb[SP_CARDS_PER_PAGE][32 * 32];
static uint32_t thumb_argb[PICK_SLOTS][32 * 32];

typedef struct {
    lv_obj_t *row, *canvas, *name, *meta, *bio;
} inbox_row_t;

static struct {
    lv_obj_t *root, *panel, *title, *sub_line;
    lv_obj_t *mini_canvas;

    /* Main menu view */
    lv_obj_t *main_box;
    lv_obj_t *row[SP_VISIBLE_ROWS], *row_name[SP_VISIBLE_ROWS], *row_val[SP_VISIBLE_ROWS];
    lv_obj_t *note, *count, *hint;
    lv_obj_t *notice, *notice_button[2];

    lv_obj_t *inbox_box, *card_hint, *card_idx, *card_detail;
    inbox_row_t cards[SP_CARDS_PER_PAGE];

    lv_obj_t *menu_box, *menu_title;
    lv_obj_t *menu_row[4], *menu_label[4];
    badge_library_t library;
    lv_obj_t *picker, *local_title, *picker_tip, *new_tile;
    lv_obj_t *tile[PICK_SLOTS], *thumb[PICK_SLOTS];
    int cached[PICK_SLOTS], selected, moving_from;
    bool picking_for_canvas, creating;

    sp_view_t view;
    streetpass_status_t status;
    streetpass_card_t own_card;
    bool have_status, have_own_card;
    bool usb_ble;
    streetpass_card_t draft;
    int edit_focus;
#ifndef EPASS_RADIO
    card_input_t input;
#endif
    badge_editor_t painter;
    lv_obj_t *studio, *grid, *cursor, *swatch[4], *brush, *tools[BADGE_TOOLS], *guide;
    lv_obj_t *confirm[2];
    lv_obj_t *channels[BADGE_CHANNELS], *channel_text[BADGE_CHANNELS], *track, *level;

    streetpass_card_t inbox[STREETPASS_MAX_INBOX];
    int inbox_count;
    int focus;
    int inbox_idx, inbox_first;
    int action_focus;
    uint32_t last_poll_ms;
} ui;

static bool set_text(lv_obj_t *label, const char *text)
{
    if (!label) return false;
    if (strcmp(lv_label_get_text(label), text) == 0) return false;
    lv_label_set_text(label, text);
    return true;
}

static const char *mode_label(streetpass_mode_t m)
{
    switch (m) {
    case SP_MODE_AWAKE: return "仅亮屏高频";
    default:            return "亮屏高频+灭屏低频";
    }
}

static int main_item_count(void)
{
    return ui.inbox_count > 0 ? 7 : 6;
}

static void refresh_all(bool sync_bmc)
{
    if (sync_bmc) (void)streetpass_sync_inbox();
    ui.have_status = streetpass_get_status(&ui.status);
    ui.have_own_card = streetpass_get_own_card(&ui.own_card);
    ui.inbox_count = streetpass_load_inbox(ui.inbox, STREETPASS_MAX_INBOX);
    ui.inbox_first = -1;
    ui.status.inbox_total = ui.inbox_count;
    int count = main_item_count();
    if (ui.focus >= count) ui.focus = count - 1;
    if (ui.focus < 0) ui.focus = 0;
    if (ui.inbox_idx >= ui.inbox_count) ui.inbox_idx = ui.inbox_count > 0 ? ui.inbox_count - 1 : 0;
}

static void paint_mini_badge(const streetpass_card_t *card)
{
    if (!ui.mini_canvas) return;
    streetpass_render_argb(card, mini_argb, S(SP_MINI_PX));
    lv_obj_invalidate(ui.mini_canvas);
}

static const char *card_signature(const streetpass_card_t *card)
{
    return card->bio[0] ? card->bio : "（这位博士没有留下签名）";
}

static void render_inbox(void)
{
    int page = ui.inbox_idx / SP_CARDS_PER_PAGE;
    int pages = (ui.inbox_count + SP_CARDS_PER_PAGE - 1) / SP_CARDS_PER_PAGE;
    int first = page * SP_CARDS_PER_PAGE;
    bool read_ok = true;
    if (first != ui.inbox_first) {
        lv_label_set_text_fmt(ui.card_idx, "%d / %d 页", page + 1, pages);
        for (int i = 0; i < SP_CARDS_PER_PAGE; ++i) {
            inbox_row_t *slot = &ui.cards[i];
            lv_obj_set_flag(slot->row, LV_OBJ_FLAG_HIDDEN, first + i >= ui.inbox_count);
            if (first + i >= ui.inbox_count) continue;
            const streetpass_card_t *c = &ui.inbox[first + i];
            streetpass_render_argb(c, (uint8_t *)card_argb[i], 32);
            lv_obj_invalidate(slot->canvas);
            set_text(slot->name, c->name[0] ? c->name : "未知博士");
            const char *dist = c->rssi >= -55 ? "近距" : (c->rssi >= -72 ? "擦肩" : "远距");
            char when[16];
            screen_clock_timestamp(c->ts, when);
            lv_label_set_text_fmt(slot->meta, "%s · 偶遇 %u 次\n%s · %s (%d dBm)",
                                  when, (unsigned)(c->count ? c->count : 1),
                                  c->awake ? "亮屏高频" : "灭屏低频", dist, c->rssi);
            set_text(slot->bio, card_signature(c));
        }
        read_ok = streetpass_mark_read(ui.inbox, ui.inbox_count, first, SP_CARDS_PER_PAGE);
        if (read_ok) ui.inbox_first = first;
    }
    for (int i = 0; i < SP_CARDS_PER_PAGE; ++i)
        hf_row_selected(ui.cards[i].row, first + i == ui.inbox_idx);
    set_text(ui.card_hint, read_ok ? "滑动选择 · 轻触详情 · 长按返回" : "已读状态保存失败");
}

static void show_row(int i, const char *name, const char *value, bool focused)
{
    lv_obj_remove_flag(ui.row[i], LV_OBJ_FLAG_HIDDEN);
    if (set_text(ui.row_name[i], name)) hf_center_label(ui.row_name[i], 10, 21);
    if (set_text(ui.row_val[i], value)) hf_center_label(ui.row_val[i], SP_VALUE_X, 21);
    hf_row_selected(ui.row[i], focused);
}

static void render_editor(void)
{
    int local = badge_library_find(&ui.library, &ui.draft);
    int preset = streetpass_badge_index(&ui.draft);
    const char *badge = local >= 0 ? ui.library.items[local].name :
                        preset >= 0 ? streetpass_preset_name(preset) : "自定义";
    const char *labels[] = {"昵称", "签名", "选择徽章", "绘制徽章", "保存名片", "取消编辑"};
    const char *values[] = {ui.draft.name, ui.draft.bio[0] ? ui.draft.bio : "未填写", badge, "›", "›", "‹"};
    int count = EDIT_CANCEL + 1, focus = ui.edit_focus;
    const char *hint = "轻触选择，长按取消";
    const char *preview = NULL;
#ifndef EPASS_RADIO
    bool rename = ui.view == SP_VIEW_RENAME;
    bool typing = ui.view == SP_VIEW_INPUT || rename;
    if (typing) {
        count = card_input_count(&ui.input);
        focus = card_input_index(&ui.input);
        preview = ui.input.text;
        hint = card_input_hint(&ui.input);
        if (!rename) paint_mini_badge(&ui.draft);
        set_text(ui.title, rename ? "徽章重命名" : ui.edit_focus == EDIT_NAME ? "编辑昵称" : "编辑签名");
        lv_label_set_text_fmt(ui.sub_line, "%d / %d 字节", (int)strlen(ui.input.text), (int)ui.input.limit);
    } else
#endif
    {
        paint_mini_badge(&ui.draft);
        set_text(ui.title, "编辑名片");
        set_text(ui.sub_line, "开启擦身后，附近的通行证可收到名片");
    }
    int start = LV_CLAMP(0, focus - 2, LV_MAX(0, count - SP_VISIBLE_ROWS));
    for (int i = 0; i < SP_VISIBLE_ROWS; ++i) {
        int idx = start + i;
        if (idx >= count) {
            lv_obj_add_flag(ui.row[i], LV_OBJ_FLAG_HIDDEN);
            continue;
        }
#ifndef EPASS_RADIO
        char buf[32];
        const char *label = typing ? card_input_label(&ui.input, idx, buf) : labels[idx];
        show_row(i, label, typing ? "" : values[idx], idx == focus);
#else
        show_row(i, labels[idx], values[idx], idx == focus);
#endif
    }
    if (!preview) preview =
        focus == EDIT_NAME ? ui.draft.name : focus == EDIT_BIO ? ui.draft.bio :
        focus == EDIT_BADGE ? "从徽章库选择，或点「+」新建。\n超长按我的徽章可以移动、改名或删除。" :
        focus == EDIT_DRAW ? "修改当前徽章，完成后另存到徽章库。\n原图保留。" :
        focus == EDIT_SAVE ? (ui.status.enabled ? "保存后，附近的设备可以收到这张名片。" :
                              "仅保存到本机，不会开启擦身通信。") :
        "放弃本次修改，返回擦身通信。";
    set_text(ui.note, *preview ? preview : "尚未填写");
    lv_obj_update_layout(ui.note);
    lv_obj_set_y(ui.note, LV_MIN(0, lv_obj_get_height(lv_obj_get_parent(ui.note)) - lv_obj_get_height(ui.note)));
    set_text(ui.hint, hint);
    lv_label_set_text_fmt(ui.count, "%d / %d", focus + 1, count);
}

static lv_color_t badge_color(uint16_t c)
{
    unsigned r = c >> 11, g = (c >> 5) & 63, b = c & 31;
    return lv_color_make((r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2));
}

static void draw_pixels(lv_event_t *event)
{
    lv_area_t box;
    lv_obj_get_coords(lv_event_get_target_obj(event), &box);
    lv_layer_t *layer = lv_event_get_layer(event);
    const lv_area_t *clip = &layer->_clip_area;
    lv_draw_rect_dsc_t rect;
    lv_draw_rect_dsc_init(&rect);
    lv_color_t colors[4];
    for (int i = 0; i < 4; ++i) colors[i] = badge_color(ui.painter.card.palette[i]);
    // 直接按脏区绘制，避免为放大的画布分配整屏缓冲或 1024 个控件。
    for (int y = 0; y < BADGE_SIDE; ++y) {
        int top = box.y1 + S(y * CELL);
        if (top > clip->y2 || top + S(CELL) <= clip->y1) continue;
        for (int x = 0; x < BADGE_SIDE; ++x) {
            int left = box.x1 + S(x * CELL);
            if (left > clip->x2 || left + S(CELL) <= clip->x1) continue;
            lv_area_t cell = {left + (x % 8 ? 1 : S(1)), top + (y % 8 ? 1 : S(1)),
                              left + S(CELL) - 1, top + S(CELL) - 1};
            rect.bg_color = colors[badge_pixel(&ui.painter, x, y)];
            lv_draw_rect(layer, &rect, &cell);
        }
    }
}

static lv_obj_t *paint_box(lv_obj_t *parent, int x, int y, int w, int h)
{
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(obj, S(x), S(y));
    lv_obj_set_size(obj, S(w), S(h));
    return obj;
}

static lv_obj_t *tool_button(int x, int width, const char *text, lv_obj_t **caption)
{
    lv_obj_t *button = hf_row(ui.studio, x, 344, width, 38);
    lv_obj_t *label = hf_label_unclipped(button, 0, 0, width, UI_FONT_UI, text);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    hf_center_label(label, 0, 19);
    if (caption) *caption = label;
    return button;
}

static void create_studio(void)
{
    static const char *const tools[] = {"绘制", "换笔", "调色", "撤销", "清空", "图库", "完成"};
    ui.studio = paint_box(ui.panel, 0, 68, 326, 436);
    ui.grid = paint_box(ui.studio, 18, 4, GRID, GRID);
    lv_obj_set_style_bg_color(ui.grid, lv_color_hex(0x53606e), 0);
    lv_obj_set_style_bg_opa(ui.grid, LV_OPA_COVER, 0);
    lv_obj_add_event_cb(ui.grid, draw_pixels, LV_EVENT_DRAW_MAIN, NULL);
    ui.cursor = paint_box(ui.studio, 0, 0, GRID, CELL);
    lv_obj_set_style_border_color(ui.cursor, lv_color_white(), 0);
    lv_obj_set_style_border_width(ui.cursor, S(1), 0);
    lv_obj_set_style_outline_width(ui.cursor, S(1), 0);
    lv_obj_set_style_outline_color(ui.cursor, lv_color_black(), 0);
    for (int i = 0; i < 4; ++i) {
        ui.swatch[i] = paint_box(ui.studio, 20 + i * 48, 306, 41, 22);
        lv_obj_set_style_bg_opa(ui.swatch[i], LV_OPA_COVER, 0);
        lv_obj_set_style_outline_pad(ui.swatch[i], S(2), 0);
        lv_obj_set_style_outline_color(ui.swatch[i], hf_color(UI_C_ACCENT), 0);
        lv_obj_set_style_outline_width(ui.swatch[i], S(2), LV_STATE_CHECKED);
    }
    ui.brush = hf_label_unclipped(ui.studio, 212, 307, 94, UI_FONT_BODY, "");
    lv_obj_set_style_text_align(ui.brush, LV_TEXT_ALIGN_RIGHT, 0);
    for (int i = 0; i < BADGE_TOOLS; ++i)
        ui.tools[i] = tool_button(10 + i * 44, 41, tools[i], NULL);
    ui.confirm[0] = tool_button(9, 151, "继续绘制", NULL);
    ui.confirm[1] = tool_button(165, 151, "放弃修改", NULL);
    for (int i = 0; i < BADGE_CHANNELS; ++i)
        ui.channels[i] = tool_button(9 + i * 78, 73, i == BADGE_ACCEPT ? "应用" : "00", &ui.channel_text[i]);
    ui.track = paint_box(ui.studio, 11, 391, 302, 6);
    lv_obj_set_style_bg_color(ui.track, hf_color(UI_C_NEUTRAL), 0);
    lv_obj_set_style_bg_opa(ui.track, LV_OPA_COVER, 0);
    ui.level = paint_box(ui.track, 0, 0, 0, 6);
    lv_obj_set_style_bg_opa(ui.level, LV_OPA_COVER, 0);
    ui.guide = hf_label_unclipped(ui.studio, 10, 391, 306, UI_FONT_META, "");
    lv_obj_set_style_text_align(ui.guide, LV_TEXT_ALIGN_CENTER, 0);
}

static void render_mixer(const badge_editor_t *e)
{
    static const char *const names[] = {"红", "绿", "蓝"};
    static const uint32_t colors[] = {0xff5858, 0x45ce7d, 0x549eff};
    lv_color_t old = badge_color(e->before_mix);
    lv_color_t now = badge_color(e->card.palette[e->color]);
    char label[64];
    snprintf(label, sizeof(label), "原色 #%02X%02X%02X    新色 #%02X%02X%02X",
             old.red, old.green, old.blue, now.red, now.green, now.blue);
    set_text(ui.sub_line, label);
    for (int i = 0; i < BADGE_CHANNELS; ++i) {
        hf_row_selected(ui.channels[i], i == e->channel);
        if (i == BADGE_ACCEPT) continue;
        snprintf(label, sizeof(label), "%s %02d", names[i], badge_channel_value(e, i));
        if (set_text(ui.channel_text[i], label)) hf_center_label(ui.channel_text[i], 0, 19);
    }
    if (e->phase == BADGE_ADJUST) {
        int max = badge_channel_max(e->channel);
        lv_obj_set_width(ui.level, S(302) * badge_channel_value(e, e->channel) / max);
        lv_obj_set_style_bg_color(ui.level, lv_color_hex(colors[e->channel]), 0);
        lv_label_set_text_fmt(ui.guide, "滑动调整 0–%d，轻触确认，长按还原", max);
    } else if (e->channel == BADGE_ACCEPT) {
        set_text(ui.guide, "轻触应用到所有使用该颜色的像素\n长按取消本次调色");
    } else {
        set_text(ui.guide, "滑动选择红、绿、蓝，轻触调整\n选「应用」保留颜色，长按取消");
    }
}

static void render_studio(void)
{
    const badge_editor_t *e = &ui.painter;
    bool pixel = e->phase == BADGE_PIXEL;
    bool tools = e->phase == BADGE_TOOLBAR;
    bool discard = e->phase == BADGE_DISCARD;
    bool mixing = e->phase == BADGE_CHANNEL || e->phase == BADGE_ADJUST;
    set_text(ui.title, mixing ? "画笔调色" : "绘制徽章");
    if (!mixing)
        lv_label_set_text_fmt(ui.sub_line, "32 × 32    第 %02d 行   第 %02d 列", e->y + 1, e->x + 1);
    lv_obj_set_flag(ui.cursor, LV_OBJ_FLAG_HIDDEN, tools || discard || mixing);
    lv_obj_set_pos(ui.cursor, S(18 + (pixel ? e->x * CELL : 0)), S(4 + e->y * CELL));
    lv_obj_set_width(ui.cursor, S(pixel ? CELL : GRID));
    for (int i = 0; i < 4; ++i) {
        lv_obj_set_style_bg_color(ui.swatch[i], badge_color(e->card.palette[i]), 0);
        lv_obj_set_state(ui.swatch[i], LV_STATE_CHECKED, i == e->color);
    }
    if (!e->color) set_text(ui.brush, mixing ? "背景色" : "橡皮擦");
    else lv_label_set_text_fmt(ui.brush, "画笔 %d", e->color);
    for (int i = 0; i < BADGE_TOOLS; ++i) {
        lv_obj_set_flag(ui.tools[i], LV_OBJ_FLAG_HIDDEN, discard || mixing);
        hf_row_selected(ui.tools[i], tools && i == e->tool);
    }
    for (int i = 0; i < 2; ++i) {
        lv_obj_set_flag(ui.confirm[i], LV_OBJ_FLAG_HIDDEN, !discard);
        hf_row_selected(ui.confirm[i], discard && i == e->discard);
    }
    for (int i = 0; i < BADGE_CHANNELS; ++i)
        lv_obj_set_flag(ui.channels[i], LV_OBJ_FLAG_HIDDEN, !mixing);
    lv_obj_set_flag(ui.track, LV_OBJ_FLAG_HIDDEN, e->phase != BADGE_ADJUST);
    lv_obj_set_y(ui.guide, S(e->phase == BADGE_ADJUST ? 405 : 391));
    if (mixing) {
        render_mixer(e);
        return;
    }
    const char *tips[] = {
        "轻触回到画布", "轻触切换画笔，第一格是橡皮擦", "修改当前画笔的颜色，同色像素一起变化",
        e->history ? "轻触撤销上一步" : "没有可撤销的操作",
        "轻触清空画布，可撤销", "从徽章库选图，可撤销", "保存画稿并放入名片草稿"
    };
    if (discard) set_text(ui.guide, "放弃后会恢复进入画布前的徽章");
    else if (tools) lv_label_set_text_fmt(ui.guide, "%s\n滑动切换工具，长按取消绘制", tips[e->tool]);
    else if (pixel) set_text(ui.guide, "滑动选列，轻触上色，再点擦除\n长按返回选行");
    else set_text(ui.guide, "滑动选行，轻触锁定这一行\n长按打开工具栏");
}

static void create_picker(void)
{
    ui.picker = paint_box(ui.panel, 0, 68, 326, 436);
    ui.local_title = hf_label_unclipped(ui.picker, 14, 0, 298, UI_FONT_UI, "");
    lv_obj_t *divider = paint_box(ui.picker, 14, 136, 298, 1);
    lv_obj_set_style_bg_opa(divider, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(divider, hf_color(UI_C_MUTED), 0);
    hf_label_unclipped(ui.picker, 14, 146, 298, UI_FONT_UI, "预设徽章");
    for (int i = 0; i < PICK_SLOTS; ++i) {
        int y = i < LOCAL_SLOTS ? 30 + i / PICK_COLS * 49 : 176 + (i - LOCAL_SLOTS) / PICK_COLS * 49;
        lv_obj_t *tile = paint_box(ui.picker, 15 + i % PICK_COLS * 50, y, 44, 44);
        ui.tile[i] = tile;
        lv_obj_set_style_bg_color(tile, hf_color(UI_C_NEUTRAL), 0);
        lv_obj_set_style_bg_opa(tile, LV_OPA_50, 0);
        lv_obj_set_style_outline_color(tile, hf_color(UI_C_ACCENT), LV_STATE_CHECKED);
        lv_obj_set_style_outline_width(tile, S(2), LV_STATE_CHECKED);
        lv_obj_set_style_outline_pad(tile, -S(2), LV_STATE_CHECKED);
        lv_obj_set_style_bg_color(tile, hf_color(UI_C_ACCENT), LV_STATE_EDITED);
        lv_obj_set_style_bg_opa(tile, LV_OPA_COVER, LV_STATE_EDITED);
        lv_obj_t *img = lv_canvas_create(tile);
        ui.thumb[i] = img;
        lv_canvas_set_buffer(img, thumb_argb[i], 32, 32, LV_COLOR_FORMAT_ARGB8888);
        lv_obj_set_pos(img, S(6), S(6));
        lv_image_set_pivot(img, 0, 0);
        lv_image_set_antialias(img, false);
        lv_image_set_scale(img, UI_SCALE * LV_SCALE_NONE);
        ui.cached[i] = -1;
    }
    ui.new_tile = paint_box(ui.picker, 0, 0, 44, 44);
    for (int i = 0; i < 2; ++i) {
        lv_obj_t *bar = paint_box(ui.new_tile, i ? 21 : 12, i ? 12 : 21, i ? 2 : 20, i ? 20 : 2);
        lv_obj_set_style_bg_color(bar, hf_color(UI_C_ACCENT), 0);
        lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
    }
    ui.picker_tip = hf_label_unclipped(ui.picker, 10, 383, 306, UI_FONT_META, "");
    lv_obj_set_style_text_align(ui.picker_tip, LV_TEXT_ALIGN_CENTER, 0);
}

static int preview_index(int index)
{
    int from = ui.moving_from;
    if (from < 0) return index;
    if (index == ui.selected) return from;
    if (index >= from && index < ui.selected) return index + 1;
    if (index <= from && index > ui.selected) return index - 1;
    return index;
}

static void render_picker(void)
{
    int n = ui.library.count;
    int page = LV_MIN(n, ui.selected) / LOCAL_SLOTS;
    int preset = ui.selected - n - 1;
    int start = LV_MAX(0, preset / PRESET_SLOTS * PRESET_SLOTS);
    bool moving = ui.moving_from >= 0;
    int source = preview_index(ui.selected);
    set_text(ui.title, moving ? "移动徽章" : "徽章库");
    const char *name = source < n ? ui.library.items[source].name :
                       source == n ? "新建徽章" : streetpass_preset_name(preset);
    set_text(ui.sub_line, name);
    streetpass_card_t card = {0};
    badge_picker_apply(&ui.library, source, &card);
    paint_mini_badge(source == n ? &ui.draft : &card);
    if (n >= LOCAL_SLOTS)
        lv_label_set_text_fmt(ui.local_title, "我的徽章   %d 枚     第 %d / %d 页", n, page + 1, n / LOCAL_SLOTS + 1);
    else lv_label_set_text_fmt(ui.local_title, "我的徽章   %d 枚", n);
    lv_obj_set_flag(ui.new_tile, LV_OBJ_FLAG_HIDDEN, page != n / LOCAL_SLOTS);
    for (int i = 0; i < PICK_SLOTS; ++i) {
        bool local = i < LOCAL_SLOTS;
        int idx = local ? page * LOCAL_SLOTS + i : n + 1 + start + i - LOCAL_SLOTS;
        bool hidden = local ? idx > n : idx > n + streetpass_preset_count();
        lv_obj_set_flag(ui.tile[i], LV_OBJ_FLAG_HIDDEN, hidden);
        if (hidden) continue;
        lv_obj_set_state(ui.tile[i], LV_STATE_CHECKED, idx == ui.selected);
        lv_obj_set_state(ui.tile[i], LV_STATE_EDITED, moving && idx == ui.selected);
        lv_obj_set_flag(ui.thumb[i], LV_OBJ_FLAG_HIDDEN, idx == n);
        if (idx == n) {
            lv_obj_set_pos(ui.new_tile, S(15 + i % PICK_COLS * 50), S(30 + i / PICK_COLS * 49));
            continue;
        }
        int art = preview_index(idx);
        if (ui.cached[i] == art) continue;
        badge_picker_apply(&ui.library, art, &card);
        streetpass_render_argb(&card, (uint8_t *)thumb_argb[i], 32);
        lv_obj_invalidate(ui.thumb[i]);
        ui.cached[i] = art;
    }
    set_text(ui.picker_tip, !ui.library.ready ? "徽章库读取失败，仍可选用预设" :
             moving ? "滑动调整位置\n轻触或长按保存顺序" :
             source < n ? "轻触选用，超长按管理\n滑动选择，长按返回" :
             source == n ? "轻触新建空白画布\n滑动选择，长按返回" :
             "轻触选用预设徽章\n滑动选择，长按返回");
}

static void render_menu(const char *title, const char *const *labels, int count)
{
    bool detail = ui.view == SP_VIEW_CARD_MENU;
    lv_obj_set_flag(ui.card_detail, LV_OBJ_FLAG_HIDDEN, !detail);
    int top = 76;
    if (detail) {
        bool changed = set_text(ui.menu_title, title);
        if (set_text(ui.card_detail, card_signature(&ui.inbox[ui.inbox_idx])) || changed) {
            lv_obj_set_style_text_font(ui.card_detail, font_get(FONT_BODY, UI_FONT_BODY), 0);
            lv_obj_update_layout(ui.menu_box);
            int y = S(24) + lv_obj_get_height(ui.menu_title);
            lv_obj_set_y(ui.card_detail, y);
            if (y + lv_obj_get_height(ui.card_detail) > S(224))
                lv_obj_set_style_text_font(ui.card_detail, font_get(FONT_BODY, UI_FONT_META), 0);
            lv_obj_update_layout(ui.menu_box);
        }
        int bottom = lv_obj_get_y(ui.card_detail) + lv_obj_get_height(ui.card_detail);
        top = LV_CLAMP(120, bottom / UI_SCALE + 24, 240);
    } else {
        set_text(ui.menu_title, title);
    }
    for (int i = 0; i < 4; ++i) {
        lv_obj_set_y(ui.menu_row[i], S(top + i * 48));
        lv_obj_set_flag(ui.menu_row[i], LV_OBJ_FLAG_HIDDEN, i >= count);
        if (i >= count) continue;
        if (set_text(ui.menu_label[i], labels[i])) hf_center_label(ui.menu_label[i], 10, 22);
        hf_row_selected(ui.menu_row[i], i == ui.action_focus);
    }
}

static void create_notice(void)
{
    static const char *const paragraphs[] = {
        "擦身通信采用去中心化设计，\n名片由设备间直接交换，#%s 内容未经审核。#\n"
        "请文明用语，让每一次擦身而过，\n都能传递一份善意。",
        "#%s 匿名不代表无法被追踪。#\n包括本产品在内的同类设备，\n均可能成为随身的定位信标。\n"
        "若有人建立蓝牙接收网络，\n就有可能追踪你的行程。",
        "名片通过蓝牙公开广播，任何人都可能\n接收并保存，#%s 且无法撤回。#\n请勿填写个人敏感信息。",
        "默认模式下，关机后仍可能持续\n收发名片，#%s 最长 24 小时。#",
    };
    ui.notice = paint_box(ui.panel, 0, 68, 326, 436);
    const char *red = ui_theme_is_dark() ? "ff7777" : "b32626";
    int y = S(4);
    for (size_t i = 0; i < sizeof(paragraphs) / sizeof(paragraphs[0]); ++i) {
        lv_obj_t *p = hf_label(ui.notice, 14, 0, 296, UI_FONT_BODY, "");
        lv_label_set_recolor(p, true);
        lv_label_set_text_fmt(p, paragraphs[i], red);
        lv_obj_set_style_text_line_space(p, S(4), 0);
        lv_obj_set_y(p, y);
        lv_obj_update_layout(p);
        y += lv_obj_get_height(p) + S(13);
    }
    for (int i = 0; i < 2; ++i) {
        lv_obj_t *button = hf_row(ui.notice, 10 + i * 156, 350, 148, 42);
        lv_obj_t *label = hf_label_unclipped(button, 0, 0, 148, UI_FONT_BODY,
                                             i ? "我已知晓，开启" : "暂不开启");
        lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
        hf_center_label(label, 0, 21);
        ui.notice_button[i] = button;
    }
    hf_label_unclipped(ui.notice, 14, 404, 296, UI_FONT_META, "滑动选择 · 轻触确认 · 长按返回");
}

static void render(void)
{
    bool editing = ui.view == SP_VIEW_EDIT || ui.view == SP_VIEW_INPUT || ui.view == SP_VIEW_RENAME;
    bool manage = ui.view == SP_VIEW_MANAGE || ui.view == SP_VIEW_DELETE;
    if (ui.picker) lv_obj_set_flag(ui.picker, LV_OBJ_FLAG_HIDDEN, ui.view != SP_VIEW_PICKER);
    if (ui.studio) lv_obj_set_flag(ui.studio, LV_OBJ_FLAG_HIDDEN, ui.view != SP_VIEW_BADGE);
    lv_obj_set_flag(ui.main_box, LV_OBJ_FLAG_HIDDEN, ui.view != SP_VIEW_MAIN && !editing);
    lv_obj_set_flag(ui.inbox_box, LV_OBJ_FLAG_HIDDEN, ui.view != SP_VIEW_INBOX);
    lv_obj_set_flag(ui.menu_box, LV_OBJ_FLAG_HIDDEN, ui.view != SP_VIEW_CARD_MENU && !manage);
    if (ui.notice) lv_obj_set_flag(ui.notice, LV_OBJ_FLAG_HIDDEN, ui.view != SP_VIEW_NOTICE);

    if (ui.view == SP_VIEW_NOTICE) {
        if (!ui.notice) create_notice();
        set_text(ui.title, "开启擦身通信？");
        set_text(ui.sub_line, ui.status.configured ? "开启后自动收发名片" : "开启后，创建名片即可开始收发");
        for (int i = 0; i < 2; ++i) hf_row_selected(ui.notice_button[i], i == ui.action_focus);
        return;
    }
    if (ui.view == SP_VIEW_PICKER) {
        if (!ui.picker) create_picker();
        render_picker();
        return;
    }
    if (manage) {
        static const char *const actions[] = {"移动", "重命名", "删除", "取消"};
        static const char *const confirm[] = {"取消", "确认删除"};
        if (ui.view == SP_VIEW_DELETE) render_menu("从徽章库删除？", confirm, 2);
        else render_menu("管理徽章", actions, 4);
        return;
    }
    if (ui.view == SP_VIEW_BADGE) {
        if (!ui.studio) create_studio();
        paint_mini_badge(&ui.painter.card);
        lv_obj_invalidate(ui.grid);
        render_studio();
        return;
    }
    if (editing) {
        render_editor();
        return;
    }
    if (ui.view == SP_VIEW_INBOX) {
        set_text(ui.title, "擦身名册");
        lv_label_set_text_fmt(ui.sub_line, "第 %d 位 · 共 %d 位博士", ui.inbox_idx + 1, ui.inbox_count);
        paint_mini_badge(ui.have_own_card ? &ui.own_card : NULL);
        render_inbox();
        return;
    }
    if (ui.view == SP_VIEW_CARD_MENU) {
        const streetpass_card_t *c = &ui.inbox[ui.inbox_idx];
        static const char *const opts[] = {"返回名册", "保存到徽章库", "删除此名片", "删除并屏蔽此 ID"};
        set_text(ui.title, "名片详情");
        lv_label_set_text_fmt(ui.sub_line, "偶遇 %u 次 · %d dBm · #%s",
                              (unsigned)(c->count ? c->count : 1), c->rssi, c->peer_id + 12);
        paint_mini_badge(c);
        render_menu(c->name, opts, 4);
        return;
    }
    lv_obj_set_y(ui.note, 0);
    set_text(ui.title, "擦身通信");
    set_text(ui.hint, "轻触选择，长按返回");
    paint_mini_badge(ui.have_own_card ? &ui.own_card : NULL);
    char sub[96];
    ui.usb_ble = radio_usb_ble();
    if (ui.usb_ble) {
        snprintf(sub, sizeof(sub), "电脑正使用蓝牙 · 擦身通信暂停");
    } else if (!ui.have_status || (ui.status.configured && !ui.have_own_card)) {
        snprintf(sub, sizeof(sub), "名片读取失败，请重新进入");
    } else if (!ui.status.configured) {
        snprintf(sub, sizeof(sub), "选择「创建名片」制作擦身名片");
    } else if (!ui.status.enabled) {
        snprintf(sub, sizeof(sub), "%s · 擦身通信已关闭",
                 ui.have_own_card ? ui.own_card.name : "本机名片");
    } else {
        snprintf(sub, sizeof(sub), "%s · %s", ui.own_card.name,
                 !strcmp(ui.status.rf, "off") ? "广播暂停" : "正在广播");
    }
    set_text(ui.sub_line, sub);

    if (ui.view == SP_VIEW_MAIN) {
        int count = main_item_count();
        int max_start = count > SP_VISIBLE_ROWS ? count - SP_VISIBLE_ROWS : 0;
        int start = LV_CLAMP(0, ui.focus - 2, max_start);
        char inbox_val[48];
        uint64_t unread = 0;
        for (int i = 0; i < ui.inbox_count; ++i) unread += ui.inbox[i].unread;
        if (unread) snprintf(inbox_val, sizeof(inbox_val), "%d 人 · %llu 未读 ›",
                             ui.inbox_count, (unsigned long long)unread);
        else snprintf(inbox_val, sizeof(inbox_val), "%d 人 ›", ui.inbox_count);

        for (int i = 0; i < SP_VISIBLE_ROWS; ++i) {
            int idx = start + i;
            if (idx >= count) {
                lv_obj_add_flag(ui.row[i], LV_OBJ_FLAG_HIDDEN);
                continue;
            }
            const char *name = "";
            const char *val = "";
            if (idx == 0) {
                name = "返回主菜单";
                val = "‹";
            } else if (idx == 1) {
                name = "擦身名册";
                val = inbox_val;
            } else if (idx == 2) {
                name = "擦身总开关";
                val = !ui.have_status ? "未知" : ui.status.enabled ? "已开启" : "已关闭";
            } else if (idx == 3) {
                name = "广播策略";
                val = ui.have_status ? mode_label(ui.status.mode) : "未知";
            } else if (idx == 4) {
                name = ui.status.configured ? "编辑名片" : "创建名片";
                val = "›";
            } else if (idx == 5) {
                name = "刷新匿名 ID";
                val = ui.have_own_card ? ui.own_card.peer_id + 12 : "未设置";
            } else {
                name = "清空擦身名册";
                val = "›";
            }
            show_row(i, name, val, idx == ui.focus);
        }

        if (ui.focus == 1) {
            set_text(ui.note, ui.inbox_count > 0
                     ? "查看遇到的博士、他们的徽章和签名。"
                     : "还没有收到名片。双方开启擦身通信后，靠近即可自动交换。");
        } else if (ui.focus == 2) {
            set_text(ui.note, !ui.have_status ? "无法读取开关状态，请轻触重试。" :
                     !ui.status.enabled ? "开启后自动广播和接收名片。关闭时仍可编辑名片、查看名册。" :
                     !ui.status.configured ? "已开启。创建名片后开始收发。" :
                     "关闭后停止广播和接收，已收到的名片仍保留在名册中。");
        } else if (ui.focus == 3) {
            if (!ui.have_status)
                set_text(ui.note, "无法读取广播策略，请重新进入。");
            else if (ui.status.mode == SP_MODE_AUTO)
                set_text(ui.note, "亮屏时高频交换，灭屏后低频交换。\n最长持续 24 小时，低电量时停止。");
            else
                set_text(ui.note, "仅在亮屏时高频交换名片，灭屏后停止。");
        } else if (ui.focus == 4) {
            set_text(ui.note, "编辑昵称、签名和徽章。\n选择「保存名片」后生效。");
        } else if (ui.focus == 5) {
            set_text(ui.note, "轻触更换匿名 ID。其他通行证会将你识别为新用户，本机名册不变。");
        } else if (ui.focus == 6) {
            set_text(ui.note, "清空本机已保存的全部擦身名片记录。");
        } else {
            set_text(ui.note, "名片仅在本地交换。轻触或长按返回主菜单。");
        }

        char cnt[20];
        snprintf(cnt, sizeof(cnt), "%d / %d", ui.focus + 1, count);
        set_text(ui.count, cnt);
    }
}

static void start_editor(void)
{
    refresh_all(false);
    if (!ui.have_status || ui.have_own_card != ui.status.configured) {
        set_text(ui.note, "名片读取失败，请轻触重试。");
        return;
    }
    if (ui.have_own_card) ui.draft = ui.own_card;
    else streetpass_new_card(&ui.draft);
    ui.edit_focus = EDIT_NAME;
    ui.view = SP_VIEW_EDIT;
    render();
}

static void open_picker(bool for_canvas)
{
    ui.picking_for_canvas = for_canvas;
    ui.selected = badge_picker_index(&ui.library, for_canvas ? &ui.painter.card : &ui.draft);
    ui.moving_from = -1;
    memset(ui.cached, -1, sizeof(ui.cached));
    ui.view = SP_VIEW_PICKER;
}

bool screen_streetpass_supports_extra_hold(void)
{
    return ui.view == SP_VIEW_PICKER && ui.moving_from < 0 && ui.selected < ui.library.count;
}

void screen_streetpass_extra_hold(void)
{
    if (!screen_streetpass_supports_extra_hold()) return;
    ui.view = SP_VIEW_MANAGE;
    ui.action_focus = MANAGE_CANCEL;
    render();
}

#ifdef EPASS_RADIO
static bool card_output(void *ctx, ime_event_t event, const char *text)
{
    (void)ctx;
    if (event == IME_DONE) {
        if (ui.view == SP_VIEW_PICKER) {
            if (!badge_library_rename(&ui.library,ui.selected,text)) return false;
        } else if (ui.edit_focus == EDIT_NAME) {
            if (!text[strspn(text," ")]) return false;
            strcpy(ui.draft.name,text);
        } else strcpy(ui.draft.bio,text);
    }
    lv_obj_remove_flag(ui.panel,LV_OBJ_FLAG_HIDDEN);
    render();
    return true;
}

static bool open_card_input(const char *title, const char *text, size_t limit)
{
    const char *reason = ui.view == SP_VIEW_PICKER ? "请检查重名、空名或存储空间" : "昵称不能为空";
    if (!epass_ime_open(&(ime_config_t){.title=title,.initial=text,.limit=limit,.output=card_output,
            .theme=ui_theme_is_dark() ? IME_SABLE : IME_LONE,.reject_hint=reason}))
        return false;
    lv_obj_add_flag(ui.panel,LV_OBJ_FLAG_HIDDEN);
    return true;
}
#endif

static void picker_key(uint32_t key)
{
    int n = ui.library.count;
    int step = key == LV_KEY_LEFT ? -1 : 1;
    bool move = key == LV_KEY_LEFT || key == LV_KEY_RIGHT;
    const char *error = NULL;
#ifndef EPASS_RADIO
    if (ui.view == SP_VIEW_RENAME) {
        if (move) card_input_move(&ui.input, step);
        else if (key == LV_KEY_ESC && card_input_back(&ui.input)) ui.view = SP_VIEW_PICKER;
        else if (key == LV_KEY_ENTER && card_input_choose(&ui.input)) {
            if (!badge_library_rename(&ui.library, ui.selected, ui.input.text)) {
                set_text(ui.hint, "请检查重名、空名或存储空间");
                return;
            }
            ui.view = SP_VIEW_PICKER;
        }
    } else
#endif
    if (ui.view == SP_VIEW_MANAGE || ui.view == SP_VIEW_DELETE) {
        if (move) {
            int last = ui.view == SP_VIEW_MANAGE ? MANAGE_CANCEL : 1;
            ui.action_focus = LV_CLAMP(0, ui.action_focus + step, last);
        } else if (key == LV_KEY_ESC) {
            ui.view = SP_VIEW_PICKER;
        } else if (key == LV_KEY_ENTER) {
            if (ui.view == SP_VIEW_DELETE) {
                if (ui.action_focus && !badge_library_delete(&ui.library, ui.selected)) error = "删除失败";
                memset(ui.cached, -1, sizeof(ui.cached));
                ui.view = SP_VIEW_PICKER;
            } else {
                ui.view = SP_VIEW_PICKER;
                switch (ui.action_focus) {
                case MANAGE_MOVE: ui.moving_from = ui.selected; break;
                case MANAGE_RENAME:
#ifdef EPASS_RADIO
                    if (open_card_input("徽章名称",ui.library.items[ui.selected].name,BADGE_NAME_BYTES)) return;
                    error = "无法打开输入法";
#else
                    card_input_begin(&ui.input, ui.library.items[ui.selected].name, BADGE_NAME_BYTES);
                    ui.view = SP_VIEW_RENAME;
#endif
                    break;
                case MANAGE_DELETE:
                    ui.action_focus = 0;
                    ui.view = SP_VIEW_DELETE;
                    break;
                }
            }
        }
    } else if (ui.moving_from >= 0) {
        if (move) ui.selected = LV_CLAMP(0, ui.selected + step, n - 1);
        else if (key == LV_KEY_ENTER || key == LV_KEY_ESC) {
            if (!badge_library_move(&ui.library, ui.moving_from, ui.selected)) {
                error = "顺序保存失败";
                ui.selected = ui.moving_from;
            }
            ui.moving_from = -1;
            memset(ui.cached, -1, sizeof(ui.cached));
        }
    } else if (move) {
        int count = n + 1 + streetpass_preset_count();
        ui.selected = (ui.selected + step + count) % count;
    } else if (key == LV_KEY_ESC) {
        ui.view = ui.picking_for_canvas ? SP_VIEW_BADGE : SP_VIEW_EDIT;
    } else if (key == LV_KEY_ENTER) {
        streetpass_card_t image = ui.draft;
        badge_picker_apply(&ui.library, ui.selected, &image);
        if (ui.picking_for_canvas) {
            badge_editor_replace(&ui.painter, &image);
            ui.view = SP_VIEW_BADGE;
        } else if (ui.selected == n) {
            ui.creating = true;
            badge_editor_begin(&ui.painter, &image);
            ui.view = SP_VIEW_BADGE;
        } else {
            ui.draft = image;
            ui.view = SP_VIEW_EDIT;
        }
    }
    render();
    if (error) set_text(ui.picker_tip, error);
}

static void set_enabled(bool enabled, bool confirm)
{
    bool ok = streetpass_set_enabled(enabled, confirm);
    refresh_all(false);
    render();
    if (!ok || !ui.have_status || ui.status.enabled != enabled)
        set_text(ui.note, "擦身开关切换失败，请重试。");
}

static void edit_key(uint32_t key)
{
    int step = key == LV_KEY_LEFT ? -1 : 1;
    bool move = key == LV_KEY_LEFT || key == LV_KEY_RIGHT;
#ifndef EPASS_RADIO
    if (ui.view == SP_VIEW_INPUT) {
        if (move) card_input_move(&ui.input, step);
        else if (key == LV_KEY_ESC && card_input_back(&ui.input))
            ui.view = SP_VIEW_EDIT;
        else if (key == LV_KEY_ENTER && card_input_choose(&ui.input)) {
            if (ui.edit_focus == EDIT_NAME && !ui.input.text[strspn(ui.input.text, " ")]) {
                set_text(ui.hint, "昵称不能为空");
                return;
            }
            char *dest = ui.edit_focus == EDIT_NAME ? ui.draft.name : ui.draft.bio;
            strcpy(dest, ui.input.text);
            ui.view = SP_VIEW_EDIT;
        }
    } else
#endif
    if (move) {
        ui.edit_focus = LV_CLAMP(EDIT_NAME, ui.edit_focus + step, EDIT_CANCEL);
    } else if (key == LV_KEY_ESC || (key == LV_KEY_ENTER && ui.edit_focus == EDIT_CANCEL)) {
        ui.view = SP_VIEW_MAIN;
    } else if (key == LV_KEY_ENTER) {
        if (ui.edit_focus == EDIT_NAME || ui.edit_focus == EDIT_BIO) {
            bool name = ui.edit_focus == EDIT_NAME;
#ifdef EPASS_RADIO
            if (open_card_input(name ? "昵称" : "签名",name ? ui.draft.name : ui.draft.bio,
                                name ? sizeof(ui.draft.name)-1 : streetpass_bio_limit(&ui.draft))) return;
            set_text(ui.note, "无法打开输入法");
            return;
#else
            card_input_begin(&ui.input, name ? ui.draft.name : ui.draft.bio,
                             name ? sizeof(ui.draft.name) - 1 : streetpass_bio_limit(&ui.draft));
            ui.view = SP_VIEW_INPUT;
#endif
        } else if (ui.edit_focus == EDIT_BADGE) {
            open_picker(false);
        } else if (ui.edit_focus == EDIT_DRAW) {
            ui.creating = false;
            badge_editor_begin(&ui.painter, &ui.draft);
            ui.view = SP_VIEW_BADGE;
        } else if (ui.edit_focus == EDIT_SAVE) {
            if (strlen(ui.draft.bio) > streetpass_bio_limit(&ui.draft)) {
                set_text(ui.note, "签名过长，请缩短签名或换回原徽章。");
                return;
            }
            if (!streetpass_save_card(&ui.draft, false)) {
                set_text(ui.note, "无法确认保存结果，草稿已保留。请轻触重试。");
                return;
            }
            ui.view = SP_VIEW_MAIN;
            refresh_all(false);
            render();
            set_text(ui.note, "名片已保存。");
            return;
        }
    }
    render();
}

bool screen_streetpass_key(uint32_t key)
{
    if (ui.view == SP_VIEW_NOTICE) {
        if (key == LV_KEY_LEFT || key == LV_KEY_RIGHT) {
            ui.action_focus = key == LV_KEY_RIGHT;
            render();
        } else if (key == LV_KEY_ENTER || key == LV_KEY_ESC) {
            ui.view = SP_VIEW_MAIN;
            if (key == LV_KEY_ENTER && ui.action_focus) set_enabled(true, true);
            else render();
        }
        return true;
    }
    if (ui.view == SP_VIEW_PICKER || ui.view == SP_VIEW_MANAGE ||
        ui.view == SP_VIEW_DELETE || ui.view == SP_VIEW_RENAME) {
        picker_key(key);
        return true;
    }
    if (ui.view == SP_VIEW_BADGE) {
        enum badge_result result = BADGE_EDITING;
        int color = ui.painter.color;
        uint16_t previous = ui.painter.card.palette[color];
        bool dot = key == LV_KEY_ENTER && ui.painter.phase == BADGE_PIXEL;
        bool repaint = key == LV_KEY_ENTER && ui.painter.phase == BADGE_TOOLBAR &&
                       (ui.painter.tool == BADGE_UNDO || ui.painter.tool == BADGE_CLEAR ||
                        ui.painter.tool == BADGE_PRESET);
        streetpass_card_t next = ui.draft;
        if (key == LV_KEY_LEFT || key == LV_KEY_RIGHT)
            badge_editor_move(&ui.painter, key == LV_KEY_LEFT ? -1 : 1);
        else if (key == LV_KEY_ENTER) result = badge_editor_press(&ui.painter, &next);
        else if (key == LV_KEY_ESC) result = badge_editor_back(&ui.painter);
        else return false;
        if (result == BADGE_PICK) {
            open_picker(true);
            render();
        } else if (result == BADGE_APPLY) {
            int preset = streetpass_badge_index(&next);
            if (preset >= 0) {
                next.icon_kind = 0;
                next.preset_id = preset;
            } else {
                const char *error = badge_library_add(&ui.library, &next, "画稿");
                if (error) {
                    set_text(ui.guide, error);
                    return true;
                }
            }
            ui.draft = next;
            ui.view = SP_VIEW_EDIT;
            render();
        } else if (result == BADGE_CANCEL) {
            if (ui.creating) open_picker(false);
            else ui.view = SP_VIEW_EDIT;
            render();
        } else if (dot) {
            paint_mini_badge(&ui.painter.card);
            lv_obj_invalidate(ui.cursor);
        } else if (repaint || previous != ui.painter.card.palette[color]) {
            render();
        } else {
            render_studio();
        }
        return true;
    }
    if (ui.view == SP_VIEW_EDIT || ui.view == SP_VIEW_INPUT) {
        edit_key(key);
        return true;
    }
    if (ui.view == SP_VIEW_CARD_MENU) {
        if (key == LV_KEY_ESC) {
            ui.view = SP_VIEW_INBOX;
            render();
            return true;
        }
        if (key == LV_KEY_LEFT || key == LV_KEY_RIGHT) {
            int step = key == LV_KEY_LEFT ? -1 : 1;
            ui.action_focus = LV_CLAMP(0, ui.action_focus + step, CARD_BLOCK);
            render();
            return true;
        }
        if (key == LV_KEY_ENTER) {
            if (ui.action_focus == CARD_COLLECT) {
                const streetpass_card_t *card = &ui.inbox[ui.inbox_idx];
                bool exists = badge_library_find(&ui.library, card) >= 0;
                const char *error = badge_library_add(&ui.library, card, "收藏");
                ui.view = SP_VIEW_INBOX;
                render();
                set_text(ui.card_hint, error ? error : exists ? "徽章已在本地库中" : "已保存到徽章库");
                return true;
            }
            if (ui.action_focus == CARD_DELETE || ui.action_focus == CARD_BLOCK) {
                (void)streetpass_delete_peer(ui.inbox[ui.inbox_idx].peer_id, ui.action_focus == CARD_BLOCK);
                refresh_all(false);
                ui.view = ui.inbox_count > 0 ? SP_VIEW_INBOX : SP_VIEW_MAIN;
            } else {
                ui.view = SP_VIEW_INBOX;
            }
            render();
            return true;
        }
        return false;
    }

    if (ui.view == SP_VIEW_INBOX) {
        if (key == LV_KEY_ESC) {
            ui.view = SP_VIEW_MAIN;
            render();
            return true;
        }
        if (key == LV_KEY_LEFT || key == LV_KEY_RIGHT) {
            if (ui.inbox_count > 0) {
                int step = key == LV_KEY_LEFT ? -1 : 1;
                ui.inbox_idx = LV_CLAMP(0, ui.inbox_idx + step, ui.inbox_count - 1);
                render();
            }
            return true;
        }
        if (key == LV_KEY_ENTER && ui.inbox_count > 0) {
            ui.action_focus = 0;
            ui.view = SP_VIEW_CARD_MENU;
            render();
            return true;
        }
        return false;
    }

    if (key == LV_KEY_ESC || (key == LV_KEY_ENTER && ui.focus == 0)) {
        screen_show(SCREEN_MAINMENU);
        return true;
    }
    if (key == LV_KEY_LEFT || key == LV_KEY_RIGHT) {
        int step = key == LV_KEY_LEFT ? -1 : 1;
        ui.focus = LV_CLAMP(0, ui.focus + step, main_item_count() - 1);
        render();
        return true;
    }
    if (key == LV_KEY_ENTER) {
        if (ui.focus == 1) {
            refresh_all(true);
            if (ui.inbox_count > 0) {
                ui.inbox_idx = 0;
                ui.view = SP_VIEW_INBOX;
            }
            render();
            return true;
        }
        if (ui.focus == 2 || ui.focus == 3) {
            // 其他管理端可能已经完成这次切换，以屏幕上看到的状态为准。
            bool known = ui.have_status;
            bool enabled = ui.status.enabled;
            streetpass_mode_t mode = ui.status.mode;
            refresh_all(false);
            if (!known || !ui.have_status ||
                (ui.focus == 2 ? enabled != ui.status.enabled : mode != ui.status.mode)) {
                render();
                return true;
            }
            if (ui.focus == 2) {
                if (!ui.status.confirmed) {
                    ui.view = SP_VIEW_NOTICE;
                    ui.action_focus = 0;
                    render();
                } else set_enabled(!ui.status.enabled, false);
                return true;
            }
            streetpass_mode_t next = ui.status.mode == SP_MODE_AUTO ? SP_MODE_AWAKE : SP_MODE_AUTO;
            bool ok = streetpass_set_mode(next);
            refresh_all(false);
            render();
            if (!ok || !ui.have_status || ui.status.mode != next)
                set_text(ui.note, "广播策略切换失败，请重试。");
            return true;
        }
        if (ui.focus == 4) {
            start_editor();
            return true;
        }
        if (ui.focus == 5) {
            refresh_all(false);
            if (!ui.have_own_card) {
                set_text(ui.note, "请先创建名片，再更换匿名 ID。");
                return true;
            }
            bool ok = streetpass_save_card(&ui.own_card, true);
            refresh_all(false);
            render();
            set_text(ui.note, ok ? "匿名 ID 已更新。" : "无法确认匿名 ID 是否已更新。");
            return true;
        }
        if (ui.focus == 6 && ui.inbox_count > 0) {
            (void)streetpass_clear_inbox();
            refresh_all(false);
            render();
            set_text(ui.note, "已清空本机擦身名册。");
            return true;
        }
    }
    return false;
}

void screen_streetpass_tick(void)
{
    if (ui.view != SP_VIEW_MAIN && ui.view != SP_VIEW_INBOX) return;
    if (ui.view == SP_VIEW_MAIN && ui.usb_ble != radio_usb_ble()) {
        refresh_all(false);
        render();
    }
    if (lv_tick_elaps(ui.last_poll_ms) < SP_POLL_MS) return;
    ui.last_poll_ms = lv_tick_get();

    int unread = streetpass_peek_bmc_unread();
    int synced = 0;
    if (unread > 0 || unread < 0)
        synced = streetpass_sync_inbox();
    if (synced > 0) {
        // 新记录会插到列表首部，保留正在浏览的那张名片。
        char selected[sizeof(ui.inbox[0].peer_id)] = {0};
        if (ui.view == SP_VIEW_INBOX)
            memcpy(selected, ui.inbox[ui.inbox_idx].peer_id, sizeof(selected));
        refresh_all(false);
        if (ui.view == SP_VIEW_INBOX) {
            if (!ui.inbox_count) ui.view = SP_VIEW_MAIN;
            for (int i = 0; i < ui.inbox_count; ++i) {
                if (!strcmp(selected, ui.inbox[i].peer_id)) {
                    ui.inbox_idx = i;
                    break;
                }
            }
        }
        render();
    }
}

static void on_enter(lv_event_t *e)
{
    lv_obj_remove_flag(ui.panel,LV_OBJ_FLAG_HIDDEN);
    (void)e;
    lv_group_remove_all_objs(screens_group());
    ui.view = SP_VIEW_MAIN;
    ui.focus = 1;
    badge_library_load(&ui.library);
    ui.last_poll_ms = lv_tick_get();
    refresh_all(true);
    render();
}

lv_obj_t *screen_streetpass_create(void)
{
    ui.notice = NULL;
    ui.studio = NULL;
    ui.picker = NULL;
    ui.root = ui_screen_root();
    ui.panel = hf_panel(ui.root, 17, 64, 326, 512, LV_OPA_COVER);
    ui.mini_canvas = lv_canvas_create(ui.panel);
    lv_canvas_set_buffer(ui.mini_canvas, mini_argb, S(SP_MINI_PX), S(SP_MINI_PX), LV_COLOR_FORMAT_ARGB8888);
    lv_obj_set_pos(ui.mini_canvas, S(14), S(14));
    ui.title = hf_label_unclipped(ui.panel, 54, 12, 258, UI_FONT_TITLE, "擦身通信");
    ui.sub_line = hf_label_unclipped(ui.panel, 54, 42, 260, UI_FONT_META, "");
    lv_obj_set_height(ui.sub_line, S(21));
    lv_label_set_long_mode(ui.sub_line, LV_LABEL_LONG_DOT);

    /* Main list subview */
    ui.main_box = lv_obj_create(ui.panel);
    lv_obj_remove_style_all(ui.main_box);
    lv_obj_remove_flag(ui.main_box, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(ui.main_box, S(0), S(68));
    lv_obj_set_size(ui.main_box, S(326), S(436));
    for (int i = 0; i < SP_VISIBLE_ROWS; ++i) {
        ui.row[i] = hf_row(ui.main_box, 9, i * 44, 308, 42);
        ui.row_name[i] = hf_label_unclipped(ui.row[i], 10, 0, SP_VALUE_X - 12, UI_FONT_BODY, "");
        ui.row_val[i] = hf_label_unclipped(ui.row[i], SP_VALUE_X, 0, 298 - SP_VALUE_X, UI_FONT_UI, "");
        lv_obj_set_height(ui.row_val[i], S(24));
        lv_label_set_long_mode(ui.row_val[i], LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_align(ui.row_val[i], LV_TEXT_ALIGN_RIGHT, 0);
    }
    lv_obj_t *preview = lv_obj_create(ui.main_box);
    lv_obj_remove_style_all(preview);
    lv_obj_remove_flag(preview, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(preview, S(14), S(238));
    lv_obj_set_size(preview, S(296), S(148));
    ui.note = hf_label(preview, 0, 0, 296, UI_FONT_BODY, "");
    lv_label_set_long_mode(ui.note, LV_LABEL_LONG_WRAP);
    ui.hint = hf_label_unclipped(ui.main_box, 14, 404, 212, UI_FONT_META, "");
    ui.count = hf_label_unclipped(ui.main_box, 222, 404, 84, UI_FONT_META, "");
    lv_obj_set_style_text_align(ui.count, LV_TEXT_ALIGN_RIGHT, 0);

    ui.inbox_box = paint_box(ui.panel, 0, 68, 326, 436);
    for (int i = 0; i < SP_CARDS_PER_PAGE; ++i) {
        inbox_row_t *slot = &ui.cards[i];
        slot->row = hf_row(ui.inbox_box, 9, i * 132, 308, 126);
        slot->canvas = lv_canvas_create(slot->row);
        lv_canvas_set_buffer(slot->canvas, card_argb[i], 32, 32, LV_COLOR_FORMAT_ARGB8888);
        lv_obj_set_pos(slot->canvas, S(10), S(10));
        lv_image_set_pivot(slot->canvas, 0, 0);
        lv_image_set_antialias(slot->canvas, false);
        lv_image_set_scale(slot->canvas, 2 * UI_SCALE * LV_SCALE_NONE);
        slot->name = hf_label_unclipped(slot->row, 86, 9, 212, UI_FONT_HEAD, "");
        lv_obj_set_height(slot->name, S(28));
        lv_label_set_long_mode(slot->name, LV_LABEL_LONG_DOT);
        slot->meta = hf_label_unclipped(slot->row, 86, 38, 212, UI_FONT_META, "");
        lv_obj_set_height(slot->meta, S(36));
        lv_label_set_long_mode(slot->meta, LV_LABEL_LONG_DOT);
        slot->bio = hf_label_unclipped(slot->row, 10, 81, 288, UI_FONT_UI, "");
        lv_obj_set_height(slot->bio, S(43));
        lv_label_set_long_mode(slot->bio, LV_LABEL_LONG_DOT);
    }
    ui.card_hint = hf_label_unclipped(ui.inbox_box, 14, 404, 222, UI_FONT_META, "");
    ui.card_idx = hf_label_unclipped(ui.inbox_box, 236, 404, 72, UI_FONT_META, "");
    lv_obj_set_style_text_align(ui.card_idx, LV_TEXT_ALIGN_RIGHT, 0);

    /* Card management submenu */
    ui.menu_box = lv_obj_create(ui.panel);
    lv_obj_remove_style_all(ui.menu_box);
    lv_obj_remove_flag(ui.menu_box, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(ui.menu_box, S(0), S(68));
    lv_obj_set_size(ui.menu_box, S(326), S(436));
    ui.menu_title = hf_label_unclipped(ui.menu_box, 14, 12, 296, UI_FONT_HEAD, "");
    ui.card_detail = hf_label(ui.menu_box, 14, 56, 296, UI_FONT_BODY, "");
    for (int i = 0; i < 4; ++i) {
        ui.menu_row[i] = hf_row(ui.menu_box, 9, 76 + i * 48, 308, 44);
        ui.menu_label[i] = hf_label_unclipped(ui.menu_row[i], 10, 0, 286, UI_FONT_BODY, "");
    }

    lv_obj_add_event_cb(ui.root, on_enter, LV_EVENT_SCREEN_LOAD_START, NULL);
    return ui.root;
}
