#pragma once
#include <lvgl/lvgl.h>
lv_obj_t *screen_confirm_create(void);
// 模态服务：设置标题与确认回调并切到确认屏。
void screen_confirm_show(const char *title, void (*on_proceed)(void));
// 扩展版：自定义页头 + 描述，"取消"也有回调（UIX 外部确认要回传否）。cancel 可为 NULL。
void screen_confirm_show2(const char *head, const char *desc,
                          void (*proceed)(void), void (*cancel)(void));
// UIX/FIDO 确认：第二行用正文字号 (FONT_BODY)，取消/退回/超时回 spinner。
void screen_confirm_show_uix(const char *head, const char *desc,
                             void (*proceed)(void), void (*cancel)(void));
// ESC / 退回：等同点"取消"，收屏回 spinner。
void screen_confirm_escape(void);
void screen_confirm_show_shutdown(void (*proceed)(void), void (*cancel)(void));
bool screen_confirm_is_shutdown(void);
void screen_confirm_shutdown_proceed(void);
void screen_confirm_shutdown_cancel(void);
// progress：0 未滑动，255 滑到底。松手未到阈值时由屏幕自己收回。
// 确认后走 app_leave：渐黑，再以 EXITCODE_SHUTDOWN 退出。
void screen_confirm_shutdown_slide(int progress);
void screen_confirm_set_input_sources(bool touch, bool buttons);
