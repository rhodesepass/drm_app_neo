#include "badge_editor.h"
#include <string.h>

void badge_editor_begin(badge_editor_t *e, const streetpass_card_t *draft)
{
    memset(e, 0, sizeof(*e));
    e->card = *draft;
    e->color = 2;
    e->x = e->y = BADGE_SIDE / 2 - 1;
    if (!draft->icon_kind) streetpass_set_badge(&e->card, draft->preset_id);
}

int badge_pixel(const badge_editor_t *e, int x, int y)
{
    uint8_t b = e->card.pixels[(y * BADGE_SIDE + x) / 4];
    return (b >> (6 - 2 * (x % 4))) & 3;
}

static void remember(badge_editor_t *e)
{
    if (e->history == BADGE_HISTORY) {
        e->history_trimmed = true;
        --e->history;
        memmove(e->undo, e->undo + 1, e->history * sizeof(e->undo[0]));
    }
    badge_snapshot_t *s = &e->undo[e->history++];
    memcpy(s->pixels, e->card.pixels, sizeof(s->pixels));
    memcpy(s->palette, e->card.palette, sizeof(s->palette));
}

void badge_editor_replace(badge_editor_t *e, const streetpass_card_t *image)
{
    if (!memcmp(e->card.palette, image->palette, sizeof(image->palette)) &&
        !memcmp(e->card.pixels, image->pixels, sizeof(image->pixels))) return;
    remember(e);
    memcpy(e->card.palette, image->palette, sizeof(image->palette));
    memcpy(e->card.pixels, image->pixels, sizeof(image->pixels));
}

static void paint(badge_editor_t *e)
{
    int old = badge_pixel(e, e->x, e->y);
    int next = old == e->color ? 0 : e->color;
    if (old == next) return;
    remember(e);
    int offset = (e->y * BADGE_SIDE + e->x) / 4;
    int shift = 6 - 2 * (e->x % 4);
    uint8_t *b = &e->card.pixels[offset];
    *b = (*b & ~(3u << shift)) | (next << shift);
}

static const int shift[] = {11, 5, 0};

int badge_channel_max(int channel)
{
    return channel == BADGE_GREEN ? 63 : 31;
}

int badge_channel_value(const badge_editor_t *e, int channel)
{
    return (e->card.palette[e->color] >> shift[channel]) & badge_channel_max(channel);
}

void badge_editor_move(badge_editor_t *e, int step)
{
    switch (e->phase) {
    case BADGE_ROW: e->y = (e->y + step + BADGE_SIDE) % BADGE_SIDE; break;
    case BADGE_PIXEL: e->x = (e->x + step + BADGE_SIDE) % BADGE_SIDE; break;
    case BADGE_TOOLBAR: e->tool = (e->tool + step + BADGE_TOOLS) % BADGE_TOOLS; break;
    case BADGE_DISCARD: e->discard = !e->discard; break;
    case BADGE_CHANNEL:
        e->channel = (e->channel + step + BADGE_CHANNELS) % BADGE_CHANNELS;
        break;
    case BADGE_ADJUST: {
        int max = badge_channel_max(e->channel);
        int value = badge_channel_value(e, e->channel) + step;
        if (value < 0) value = 0;
        if (value > max) value = max;
        int offset = shift[e->channel];
        uint16_t *color = &e->card.palette[e->color];
        *color = (*color & ~(max << offset)) | (value << offset);
        break;
    }
    }
}

enum badge_result badge_editor_press(badge_editor_t *e, streetpass_card_t *draft)
{
    switch (e->phase) {
    case BADGE_ROW: e->phase = BADGE_PIXEL; return BADGE_EDITING;
    case BADGE_PIXEL: paint(e); return BADGE_EDITING;
    case BADGE_CHANNEL:
        if (e->channel == BADGE_ACCEPT) {
            if (e->before_mix != e->card.palette[e->color]) {
                // 所有通道共用一次撤销，滑动预览不占用历史记录。
                remember(e);
                e->undo[e->history - 1].palette[e->color] = e->before_mix;
            }
            e->phase = BADGE_TOOLBAR;
        } else {
            e->before_channel = e->card.palette[e->color];
            e->phase = BADGE_ADJUST;
        }
        return BADGE_EDITING;
    case BADGE_ADJUST:
        e->phase = BADGE_CHANNEL;
        return BADGE_EDITING;
    case BADGE_DISCARD:
        if (e->discard) return BADGE_CANCEL;
        e->phase = BADGE_TOOLBAR;
        return BADGE_EDITING;
    case BADGE_TOOLBAR: break;
    }
    switch (e->tool) {
    case BADGE_DRAW: e->phase = BADGE_ROW; break;
    case BADGE_COLOR: e->color = (e->color + 1) % 4; break;
    case BADGE_MIX:
        e->before_mix = e->card.palette[e->color];
        e->channel = BADGE_RED;
        e->phase = BADGE_CHANNEL;
        break;
    case BADGE_UNDO:
        if (e->history) {
            const badge_snapshot_t *s = &e->undo[--e->history];
            memcpy(e->card.pixels, s->pixels, sizeof(s->pixels));
            memcpy(e->card.palette, s->palette, sizeof(s->palette));
        }
        break;
    case BADGE_CLEAR:
        for (size_t i = 0; i < sizeof(e->card.pixels); ++i) {
            if (!e->card.pixels[i]) continue;
            remember(e);
            memset(e->card.pixels, 0, sizeof(e->card.pixels));
            break;
        }
        break;
    case BADGE_PRESET:
        return BADGE_PICK;
    case BADGE_DONE:
        // 未改图时保留原来的预设编号，避免无故缩短签名容量。
        if (memcmp(draft->pixels, e->card.pixels, sizeof(draft->pixels)) ||
            memcmp(draft->palette, e->card.palette, sizeof(draft->palette))) {
            draft->icon_kind = 1;
            memcpy(draft->pixels, e->card.pixels, sizeof(draft->pixels));
            memcpy(draft->palette, e->card.palette, sizeof(draft->palette));
        }
        return BADGE_APPLY;
    }
    return BADGE_EDITING;
}

enum badge_result badge_editor_back(badge_editor_t *e)
{
    switch (e->phase) {
    case BADGE_PIXEL: e->phase = BADGE_ROW; break;
    case BADGE_ROW: e->phase = BADGE_TOOLBAR; e->tool = BADGE_DRAW; break;
    case BADGE_TOOLBAR:
        if (!e->history && !e->history_trimmed) return BADGE_CANCEL;
        e->phase = BADGE_DISCARD;
        e->discard = false;
        break;
    case BADGE_DISCARD: e->phase = BADGE_TOOLBAR; break;
    case BADGE_CHANNEL:
        e->card.palette[e->color] = e->before_mix;
        e->phase = BADGE_TOOLBAR;
        break;
    case BADGE_ADJUST:
        e->card.palette[e->color] = e->before_channel;
        e->phase = BADGE_CHANNEL;
        break;
    }
    return BADGE_EDITING;
}
