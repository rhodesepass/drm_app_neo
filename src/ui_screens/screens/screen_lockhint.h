#pragma once
//
// 主界面菜单锁 —— 屏幕下侧提示条 (仿原版 warning/confirm 底部弹窗)。
//
// 停靠 UI_LOCKHINT_Y：设备侧 UI 平面下滑到面板底边，只露出本屏顶部一条，
// 视觉上就是屏幕下侧的窄弹窗；PC(SDL) 后端同样按图层 Y 合成，观感一致。
// 本屏内容全部画在顶部 100(基准) 区域内。
//
#include <lvgl/lvgl.h>
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

lv_obj_t *screen_lockhint_create(void);

// 解锁提示：holding=true 时圆环按 elapsed/hold_ms 推进并显示已按住秒数；
// holding=false 时显示"再次长按 KEY1 解除锁定"，圆环归零。
void screen_lockhint_set_state(bool holding, uint32_t elapsed_ms, uint32_t hold_ms);

// 回锁提示：显示"已锁定"，圆环归零。
void screen_lockhint_set_notice(void);

// 长按中途松开：圆环归零并提示"解锁中断"。
void screen_lockhint_set_interrupted(void);

#ifdef __cplusplus
}
#endif
