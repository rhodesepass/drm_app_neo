#pragma once

#include "system/streetpass.h"

#define BADGE_LIBRARY_FILE SP_STORE_DIR "/badges.bin"
enum { BADGE_CAPACITY = 64, BADGE_NAME_BYTES = 39 };

typedef struct {
    char name[BADGE_NAME_BYTES + 1];
    uint16_t palette[4];
    uint8_t pixels[256];
} local_badge_t;

typedef struct {
    local_badge_t items[BADGE_CAPACITY];
    int count;
    bool ready;
} badge_library_t;

bool badge_library_load(badge_library_t *lib);
int badge_library_find(const badge_library_t *lib, const streetpass_card_t *card);
const char *badge_library_add(badge_library_t *lib, const streetpass_card_t *card, const char *prefix);
bool badge_library_move(badge_library_t *lib, int from, int to);
bool badge_library_rename(badge_library_t *lib, int index, const char *name);
bool badge_library_delete(badge_library_t *lib, int index);

// 选择器中本地项之后是新建格，再之后是预设。
int badge_picker_index(const badge_library_t *lib, const streetpass_card_t *card);
void badge_picker_apply(const badge_library_t *lib, int index, streetpass_card_t *card);
