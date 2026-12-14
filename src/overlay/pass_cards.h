#pragma once
#include "overlay/opinfo.h"
#include "render/fbdraw.h"

typedef struct {
    opinfo_type_t type;
    fbdraw_fb_t art;
    void *layers;
    uint32_t accent;
    int rail_cells;
    bool structured, has_logo;
    const struct pass_design *design;
} pass_card_t;

void pass_card_palette(olopinfo_params_t *params);
bool pass_card_prepare(pass_card_t *card, const olopinfo_params_t *params);
void pass_card_release(pass_card_t *card);
void pass_card_draw(const pass_card_t *card, void *screen, void *scratch, size_t scratch_bytes,
                    uint64_t elapsed_ms, int prev_ms, int exit_ms);
