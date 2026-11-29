#pragma once
#include <stdint.h>

const uint32_t *ui_palette_prepare(void);
void ui_palette_row(uint8_t *dst, const uint32_t *src, int count);
// amount 0 原样，255 时透明和半透明项变成不透明黑（盖住底下的画面）。不透明项保持原色。
void ui_palette_dim(const uint32_t *src, uint32_t *dst, int amount);
// amount 0 原样，255 时 256 项全部变成不透明黑，包括本来不透明的界面色。
void ui_palette_blackout(const uint32_t *src, uint32_t *dst, int amount);
