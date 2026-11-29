#include "ui_theme.h"
#include "font_registry.h"
#include "ui_metrics.h"
#include "ui_screens/styles.h"

// 配色方案：name 作设置屏下拉项，dark 决定 LVGL 基础主题(卡片/文字/滚动条)深浅，
// pal 是本方案的语义色表 (0xRRGGBB)。强调色 primary/warning/danger/success 一律选
// 中等饱和度以便白字可读；neutral/surface/bg 与 dark 标记的明暗保持一致。
typedef struct {
    const char *name;
    bool        dark;
    uint32_t    pal[UI_C_COUNT];
} ui_theme_preset_t;

static const ui_theme_preset_t s_presets[] = {
    { .name = "Sable Ops", .dark = true, .pal = {
        [UI_C_PRIMARY]=0xffa11f, [UI_C_PRIMARY_FOCUS]=0xffb950,
        [UI_C_WARNING]=0xc78227, [UI_C_DANGER]=0xb93030, [UI_C_DANGER_FOCUS]=0xd84545,
        [UI_C_SUCCESS]=0x319673, [UI_C_ACCENT]=0xffa11f, [UI_C_NEUTRAL]=0x2f3a4e,
        [UI_C_MUTED]=0x68768a, [UI_C_SURFACE]=0x0f131b, [UI_C_INFO]=0x3f9dff,
        [UI_C_ON_ACCENT]=0x14130f, [UI_C_BG]=0x0a0d13, [UI_C_TEXT]=0xeef1f5 } },
    { .name = "孤星 Lone Trail", .dark = false, .pal = {
        [UI_C_PRIMARY]=0xe8722a, [UI_C_PRIMARY_FOCUS]=0xf38943,
        [UI_C_WARNING]=0xd18d31, [UI_C_DANGER]=0xbe5044, [UI_C_DANGER_FOCUS]=0xd45f53,
        [UI_C_SUCCESS]=0x367756, [UI_C_ACCENT]=0xe8722a, [UI_C_NEUTRAL]=0xbdb6a6,
        [UI_C_MUTED]=0x6b665a, [UI_C_SURFACE]=0xfbf8f2, [UI_C_INFO]=0x2e5f92,
        [UI_C_ON_ACCENT]=0x14130f, [UI_C_BG]=0xf3ede2, [UI_C_TEXT]=0x14130f } },
};
#define UI_THEME_COUNT ((int)(sizeof(s_presets) / sizeof(s_presets[0])))

static int g_id = 0;

int         ui_theme_count(void)   { return UI_THEME_COUNT; }
const char *ui_theme_name(int id)  { return (id >= 0 && id < UI_THEME_COUNT) ? s_presets[id].name : ""; }
int         ui_theme_current(void) { return g_id; }
bool        ui_theme_is_dark(void) { return s_presets[g_id].dark; }

lv_color_t ui_color(ui_color_role_t r)
{
    if (r < 0 || r >= UI_C_COUNT) return lv_color_hex(0xff00ff);
    return lv_color_hex(s_presets[g_id].pal[r]);
}

void ui_theme_apply(int id)
{
    if (id < 0) id = 0;
    if (id >= UI_THEME_COUNT) id = UI_THEME_COUNT - 1;
    g_id = id;

    lv_display_t *disp = lv_display_get_default();
    lv_theme_t *th = lv_theme_default_init(
        disp,
        ui_color(UI_C_PRIMARY),
        ui_color(UI_C_ACCENT),
        s_presets[id].dark,
        font_get(FONT_BODY, UI_FONT_BODY));   // 中文字体作主题默认字体 -> dropdown 展开列表等默认控件不再豆腐块
    if (disp && th) {
        lv_display_set_theme(disp, th);
        // LVGL 在初次安装主题时会把默认的不透明屏幕样式重新加到底层。
        lv_obj_remove_style_all(lv_display_get_layer_bottom(disp));
        lv_obj_set_style_bg_opa(lv_display_get_layer_bottom(disp), LV_OPA_TRANSP, 0);
        lv_obj_set_style_bg_opa(lv_display_get_layer_top(disp), LV_OPA_TRANSP, 0);
        lv_obj_set_style_bg_opa(lv_display_get_layer_sys(disp), LV_OPA_TRANSP, 0);
    }

    styles_apply_palette();          // 共享 style 按新表重着色
    lv_obj_report_style_change(NULL); // 刷新全场
}
