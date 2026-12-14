#pragma once

#include "system/streetpass.h"

enum { BADGE_SIDE = 32, BADGE_HISTORY = 16 };
enum badge_tool { BADGE_DRAW, BADGE_COLOR, BADGE_MIX, BADGE_UNDO, BADGE_CLEAR, BADGE_PRESET, BADGE_DONE, BADGE_TOOLS };
enum badge_phase { BADGE_ROW, BADGE_PIXEL, BADGE_TOOLBAR, BADGE_DISCARD, BADGE_CHANNEL, BADGE_ADJUST };
enum { BADGE_RED, BADGE_GREEN, BADGE_BLUE, BADGE_ACCEPT, BADGE_CHANNELS };
enum badge_result { BADGE_EDITING, BADGE_APPLY, BADGE_CANCEL, BADGE_PICK };

typedef struct {
    uint16_t palette[4];
    uint8_t pixels[256];
} badge_snapshot_t;

typedef struct {
    streetpass_card_t card;
    badge_snapshot_t undo[BADGE_HISTORY];
    int history, x, y, color, tool;
    int channel;
    uint16_t before_mix, before_channel;
    enum badge_phase phase;
    bool discard, history_trimmed;
} badge_editor_t;

void badge_editor_begin(badge_editor_t *editor, const streetpass_card_t *draft);
void badge_editor_replace(badge_editor_t *editor, const streetpass_card_t *image);
int badge_pixel(const badge_editor_t *editor, int x, int y);
int badge_channel_max(int channel);
int badge_channel_value(const badge_editor_t *editor, int channel);
void badge_editor_move(badge_editor_t *editor, int step);
enum badge_result badge_editor_press(badge_editor_t *editor, streetpass_card_t *draft);
enum badge_result badge_editor_back(badge_editor_t *editor);
