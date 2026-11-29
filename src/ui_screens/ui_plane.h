#pragma once
#include <stdbool.h>

void ui_plane_device_bind(void *context);
bool ui_plane_acquire(void);
bool ui_plane_release(void);
void ui_plane_position(int x, int y, int alpha);
bool ui_plane_hide_step(int x, int alpha);
bool ui_plane_palette(void);
void ui_plane_dim(int amount);
// held_dim 是滑动已经压暗的程度。amount 0 停在该状态，255 时整表不透明黑。
void ui_plane_blackout(int held_dim, int amount);
// 640ms 把调色板收到不透明黑，结束时调用 done。没有 UI 平面时立刻调用。
void ui_plane_fade_black(int held_dim, void (*done)(void));
bool ui_plane_fade_active(void);
