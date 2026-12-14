#pragma once

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    char text[241];
    size_t limit;
    enum { INPUT_MENU, INPUT_INITIAL, INPUT_SYLLABLE, INPUT_GROUP, INPUT_CHAR } page;
    int selected[5];
    int first, syllables;
    bool full;
} card_input_t;

void card_input_begin(card_input_t *in, const char *value, size_t limit);
int card_input_count(const card_input_t *in);
int card_input_index(const card_input_t *in);
const char *card_input_label(const card_input_t *in, int index, char buf[32]);
const char *card_input_hint(const card_input_t *in);
void card_input_move(card_input_t *in, int step);
bool card_input_choose(card_input_t *in);
bool card_input_back(card_input_t *in);
