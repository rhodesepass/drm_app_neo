#include "screen_warning.h"

#include <string.h>

#include "screen_common.h"
#include "screen_manager.h"
#include "styles.h"
#include "ui/ui_theme.h"
#include "ui_metrics.h"
#include "icons.h"
#include "dialog_controls.h"

static struct {
    lv_obj_t *panel, *icon, *title, *desc;
    char i[16], t[64], d[160];
    uint32_t color; // 0 = 用语义 danger 底 (取当前主题色)；非 0 = 调用方指定的固定色
} self;

// 告警屏是瞬态 (显示 3s 即消)，每次 show 直接按当前主题解析底色即可，无需随实时切主题翻转。
static void apply_accent(void)
{
    lv_color_t c = self.color ? lv_color_hex(self.color) : ui_color(UI_C_DANGER);
    lv_obj_set_style_border_color(self.panel, c, 0);
    lv_obj_set_style_text_color(self.icon, c, 0);
}

lv_obj_t *screen_warning_create(void)
{
    lv_obj_t *root = ui_screen_root();
    self.panel = hf_panel(root, 16, 452, 328, 172, 241);
    self.icon = dialog_icon(self.panel, self.i[0] ? self.i : UI_ICON_TRIANGLE_EXCLAMATION);
    self.title = hf_label(self.panel, 56, 15, 253, UI_FONT_HEAD, self.t[0] ? self.t : "警告");
    self.desc = hf_label(self.panel, 15, 59, 295, UI_FONT_BODY, self.d);
    lv_label_set_long_mode(self.desc, LV_LABEL_LONG_WRAP);
    apply_accent();

    return root;
}

void screen_warning_show(const char *icon, const char *title, const char *desc, uint32_t color)
{
    lv_strlcpy(self.i, icon ? icon : UI_ICON_TRIANGLE_EXCLAMATION, sizeof(self.i));
    lv_strlcpy(self.t, title ? title : "警告", sizeof(self.t));
    lv_strlcpy(self.d, desc ? desc : "", sizeof(self.d));
    self.color = color;
    if (self.icon) {
        lv_label_set_text(self.icon, self.i);
        lv_label_set_text(self.title, self.t);
        lv_label_set_text(self.desc, self.d);
        apply_accent();
    }
    screen_show(SCREEN_WARNING);
}
