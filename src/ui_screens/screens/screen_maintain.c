#include "screen_maintain.h"

#include "screen_common.h"
#include "screen_manager.h"
#include "ui_backend.h"
#include "ui_screens/handoff.h"
#include "ui_metrics.h"
#include "system/bmc_ble_ctrl.h"
#include "system/factory_reset.h"
#include "system/sd_format.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/reboot.h>
#include <unistd.h>

typedef enum {
    VIEW_TEXT = 0,
    VIEW_CONFIRM,
    VIEW_PROGRESS
} view_t;

static struct {
    lv_obj_t *panel, *title, *scroll, *body, *note, *counter;
    lv_obj_t *bar_track, *bar_fill;
    lv_obj_t *row[2], *name[2];
    sd_format_t format;
    factory_reset_t reset;
    maintain_page_t page;
    view_t view;
    int confirm_focus;
    bool playback_held;
    char heading[64];
    char message[1024];
} ui;

static maintain_page_t requested = MAINTAIN_FORMAT;

void screen_maintain_open(maintain_page_t page)
{
    requested = page;
}

bool screen_maintain_busy(void)
{
    return screens_current() == SCREEN_MAINTAIN && ui.view == VIEW_PROGRESS &&
           ui.format.destructive && !sd_format_finished(&ui.format);
}

static bool set_text(lv_obj_t *label, const char *text)
{
    if (strcmp(lv_label_get_text(label), text) == 0) return false;
    lv_label_set_text(label, text);
    return true;
}

static const char *phase_name(sd_format_phase_t phase)
{
    switch (phase) {
    case SD_FORMAT_PREFLIGHT: return "安全检查";
    case SD_FORMAT_UNMOUNTING: return "卸载现有挂载点";
    case SD_FORMAT_PARTITIONING: return "重建分区表";
    case SD_FORMAT_WAITING_PARTITION: return "等待分区设备";
    case SD_FORMAT_CREATING_FILESYSTEM: return "创建 FAT 文件系统";
    case SD_FORMAT_MOUNTING: return "挂载数据分区";
    case SD_FORMAT_POPULATING: return "初始化目录";
    case SD_FORMAT_REFRESHING_MTP: return "刷新 MTP";
    case SD_FORMAT_COMPLETE: return "完成";
    case SD_FORMAT_FAILED: return "失败";
    case SD_FORMAT_CANCELLED: return "已取消";
    default: return "准备";
    }
}

static void show_body(const char *text, int height)
{
    lv_obj_remove_flag(ui.scroll, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_height(ui.scroll, S(height));
    lv_obj_scroll_to_y(ui.scroll, 0, LV_ANIM_OFF);
    lv_label_set_text(ui.body, text);
}

static void hide_choices(void)
{
    lv_obj_add_flag(ui.row[0], LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(ui.row[1], LV_OBJ_FLAG_HIDDEN);
}

static void show_choice(int index, int y, const char *text, bool selected)
{
    lv_obj_remove_flag(ui.row[index], LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_y(ui.row[index], S(y));
    if (set_text(ui.name[index], text)) hf_center_label(ui.name[index], 10, 22);
    hf_row_selected(ui.row[index], selected);
}

static void set_progress(unsigned percent)
{
    if (percent > 100U) percent = 100U;
    lv_obj_remove_flag(ui.bar_track, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_width(ui.bar_fill, S((int)percent * 280 / 100));
}

static void render(void)
{
    if (ui.panel) {
        lv_opa_t opaque = ui.playback_held || ui.view == VIEW_PROGRESS;
        lv_obj_set_style_bg_opa(ui.panel, opaque ? LV_OPA_COVER
                                                 : (lv_opa_t)(ui_theme_is_dark() ? 235 : 245), 0);
    }
    if (ui.view != VIEW_PROGRESS) lv_obj_add_flag(ui.bar_track, LV_OBJ_FLAG_HIDDEN);
    set_text(ui.title, ui.heading);
    if (ui.view == VIEW_PROGRESS) {
        char text[384];
        unsigned percent = sd_format_progress(&ui.format);
        sd_format_phase_t phase = sd_format_phase(&ui.format);
        bool finished = sd_format_finished(&ui.format);
        if (phase == SD_FORMAT_FAILED && sd_format_error(&ui.format)[0] != '\0')
            snprintf(text, sizeof(text), "%s（%u%%）\n\n%s", phase_name(phase), percent,
                     sd_format_error(&ui.format));
        else
            snprintf(text, sizeof(text), "%s（%u%%）", phase_name(phase), percent);
        show_body(text, 120);
        set_progress(percent);
        hide_choices();
        if (finished) show_choice(0, 248, "返回", true);
        if (phase == SD_FORMAT_FAILED)
            set_text(ui.note, "格式化没有完成。");
        else if (phase == SD_FORMAT_CANCELLED)
            set_text(ui.note, "已取消。");
        else if (finished)
            set_text(ui.note, "数据盘已重新格式化。");
        else if (ui.format.destructive)
            set_text(ui.note, "正在写入，请勿关机或拔卡。");
        else
            set_text(ui.note, "正在准备。");
        lv_label_set_text_fmt(ui.counter, "%u%%", percent);
        return;
    }
    show_body(ui.message, ui.view == VIEW_CONFIRM ? 150 : 240);
    hide_choices();
    if (ui.view == VIEW_CONFIRM) {
        show_choice(0, 220, "取消", ui.confirm_focus == 0);
        show_choice(1, 264, "确认", ui.confirm_focus == 1);
        lv_label_set_text_fmt(ui.counter, "%d / 2", ui.confirm_focus + 1);
        set_text(ui.note, ui.page == MAINTAIN_FORMAT ? "确认后先停播再写盘，中途不能取消。"
                             : ui.page == MAINTAIN_FACTORY ? "确认后立即重启。"
                                                           : "轻触确认，长按取消。");
    } else {
        show_choice(0, 308, "返回", true);
        lv_label_set_text(ui.counter, "");
        set_text(ui.note, "长按返回。");
    }
}

static void show_text(const char *heading, const char *text)
{
    snprintf(ui.heading, sizeof(ui.heading), "%s", heading);
    snprintf(ui.message, sizeof(ui.message), "%s", text);
    ui.view = VIEW_TEXT;
}

static void open_format(void)
{
    sd_format_init(&ui.format);
    snprintf(ui.heading, sizeof(ui.heading), "格式化数据盘");
    if (sd_format_preflight(&ui.format) != 0) {
        show_text("无法格式化", sd_format_capability_reason(&ui.format));
        return;
    }
    snprintf(ui.message, sizeof(ui.message), "%s",
             sd_format_mode(&ui.format) == SD_FORMAT_MODE_DATA_PARTITION
                 ? "当前为 SD 启动。\n\n将清空数据分区并重新格式化为 FAT。\n系统分区不受影响。"
                 : "当前为 NAND 启动。\n\n将删除 SD 卡全部数据，并把整张卡重建为单个 FAT32 分区。");
    ui.confirm_focus = 0;
    ui.view = VIEW_CONFIRM;
}

static void open_factory(void)
{
    factory_reset_probe(&ui.reset);
    snprintf(ui.heading, sizeof(ui.heading), "恢复出厂");
    if (!factory_reset_capable(&ui.reset)) {
        show_text("无法恢复出厂", factory_reset_reason(&ui.reset));
        return;
    }
    snprintf(ui.message, sizeof(ui.message),
             "将清空系统盘的个人文件、设置、应用和已隔离的旧修改。\n\n"
             "确认后立即重启，清理在开机时自动进行。\n"
             "固件版本不变，数据盘不受影响。");
    ui.confirm_focus = 0;
    ui.view = VIEW_CONFIRM;
}

static void open_reboot(void)
{
    snprintf(ui.heading, sizeof(ui.heading), "重启系统");
    snprintf(ui.message, sizeof(ui.message), "确定立即重启系统？");
    ui.confirm_focus = 0;
    ui.view = VIEW_CONFIRM;
}

static void reboot_now(const char *armed_note)
{
    sync();
    if (reboot(RB_AUTOBOOT) == 0) return;
    if (armed_note)
        snprintf(ui.message, sizeof(ui.message), "%s\n\n%s", armed_note, strerror(errno));
    else
        snprintf(ui.message, sizeof(ui.message), "%s", strerror(errno));
    snprintf(ui.heading, sizeof(ui.heading), "重启失败");
    ui.view = VIEW_TEXT;
}

static void release_playback(void)
{
    if (!ui.playback_held) return;
    ui.playback_held = false;
    ui_backend_oplist_refresh();
    ui_backend_reload_applist();
    /* 先把重载请求放进队列，再放开 hotplug。同线程的 tick 要等本函数返回才跑。 */
    ui_backend_playback_resume();
    sd_format_release_hotplug();
}

static void confirm_proceed(void)
{
    char error[256];
    if (ui.page == MAINTAIN_FORMAT) {
        ui.playback_held = true;
        ui.view = VIEW_PROGRESS;
        render();
        lv_refr_now(NULL);
        ui_backend_playback_hold();
        if (sd_format_start(&ui.format) != 0) {
            show_text("无法格式化", sd_format_error(&ui.format));
            render();
            return;
        }
        return;
    }
    if (ui.page == MAINTAIN_FACTORY) {
#if !EPASS_PLATFORM_F1C
        bmc_ble_factory_reset();
#endif
        if (factory_reset_arm(&ui.reset, error, sizeof(error)) != 0) {
            show_text("无法恢复出厂", error);
            return;
        }
        reboot_now("恢复出厂已排定，下次开机时执行。");
        return;
    }
    reboot_now(NULL);
}

static void enter(lv_event_t *event)
{
    if (lv_event_get_target(event) != lv_event_get_current_target(event)) return;
    if (lv_event_get_code(event) != LV_EVENT_SCREEN_LOAD_START) return;
    lv_group_remove_all_objs(screens_group());
    if (screen_maintain_busy()) {
        render();
        return;
    }
    ui.page = requested;
    switch (ui.page) {
    case MAINTAIN_FORMAT: open_format(); break;
    case MAINTAIN_FACTORY: open_factory(); break;
    case MAINTAIN_REBOOT: open_reboot(); break;
    }
    render();
}

static void leave(lv_event_t *event)
{
    if (lv_event_get_target(event) != lv_event_get_current_target(event)) return;
    if (lv_event_get_code(event) != LV_EVENT_SCREEN_UNLOADED) return;
    if (screen_maintain_busy()) return;
    release_playback();
}

lv_obj_t *screen_maintain_create(void)
{
    lv_obj_t *root = ui_screen_root_bare();
    lv_obj_set_style_bg_opa(root, LV_OPA_TRANSP, 0);
    ui.panel = hf_panel(root, 16, 90, 328, 460, ui_theme_is_dark() ? 235 : 245);
    lv_obj_t *panel = ui.panel;
    ui.title = hf_label_unclipped(panel, 16, 14, 296, UI_FONT_HEAD, "");
    ui.scroll = lv_obj_create(panel);
    lv_obj_remove_style_all(ui.scroll);
    lv_obj_set_pos(ui.scroll, S(16), S(48));
    lv_obj_set_size(ui.scroll, S(296), S(280));
    lv_obj_set_scrollbar_mode(ui.scroll, LV_SCROLLBAR_MODE_OFF);
    ui.body = hf_label(ui.scroll, 0, 0, 296, UI_FONT_BODY, "");
    lv_label_set_long_mode(ui.body, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_line_space(ui.body, S(2), 0);
    ui.bar_track = lv_obj_create(panel);
    lv_obj_remove_style_all(ui.bar_track);
    lv_obj_remove_flag(ui.bar_track, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(ui.bar_track, S(16), S(188));
    lv_obj_set_size(ui.bar_track, S(280), S(10));
    lv_obj_set_style_bg_color(ui.bar_track, hf_color(UI_C_MUTED), 0);
    lv_obj_set_style_bg_opa(ui.bar_track, LV_OPA_COVER, 0);
    ui.bar_fill = lv_obj_create(ui.bar_track);
    lv_obj_remove_style_all(ui.bar_fill);
    lv_obj_remove_flag(ui.bar_fill, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(ui.bar_fill, 0, S(10));
    lv_obj_set_style_bg_color(ui.bar_fill, hf_color(UI_C_INFO), 0);
    lv_obj_set_style_bg_opa(ui.bar_fill, LV_OPA_COVER, 0);
    for (int i = 0; i < 2; ++i) {
        ui.row[i] = hf_row(panel, 8, 220 + 44 * i, 310, 44);
        ui.name[i] = hf_label_unclipped(ui.row[i], 10, 0, 290, UI_FONT_BODY, "");
        lv_obj_set_height(ui.name[i], S(24));
    }
    ui.note = hf_label_unclipped(panel, 16, 360, 296, UI_FONT_BODY, "");
    lv_label_set_long_mode(ui.note, LV_LABEL_LONG_WRAP);
    ui.counter = hf_label_unclipped(panel, 222, 418, 84, UI_FONT_META, "");
    lv_obj_set_style_text_align(ui.counter, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_add_event_cb(root, enter, LV_EVENT_SCREEN_LOAD_START, NULL);
    lv_obj_add_event_cb(root, leave, LV_EVENT_SCREEN_UNLOADED, NULL);
    return root;
}

void screen_maintain_tick(void)
{
    if (ui.view != VIEW_PROGRESS) return;
    if (!sd_format_finished(&ui.format)) {
        sd_format_phase_t before = sd_format_phase(&ui.format);
        unsigned progress = sd_format_progress(&ui.format);
        sd_format_poll(&ui.format);
        if (before != sd_format_phase(&ui.format) || progress != sd_format_progress(&ui.format))
            render();
    }
}

bool screen_maintain_key(uint32_t key)
{
    int step = key == LV_KEY_RIGHT ? 1 : key == LV_KEY_LEFT ? -1 : 0;
    if (ui.view == VIEW_PROGRESS) {
        if (sd_format_finished(&ui.format)) {
            if (key == LV_KEY_ESC || key == LV_KEY_ENTER) {
                screen_show(SCREEN_SETTINGS);
                return true;
            }
        } else if (key == LV_KEY_ESC && sd_format_cancel(&ui.format)) {
            render();
            return true;
        } else if (step) {
            lv_obj_scroll_to_y(ui.scroll, lv_obj_get_scroll_y(ui.scroll) + S(step * 48), LV_ANIM_OFF);
            return true;
        }
        return true;
    }
    if (key == LV_KEY_ESC || (key == LV_KEY_ENTER && ui.view == VIEW_TEXT)) {
        screen_show(SCREEN_SETTINGS);
        return true;
    }
    if (ui.view == VIEW_TEXT && step) {
        lv_obj_scroll_to_y(ui.scroll, lv_obj_get_scroll_y(ui.scroll) + S(step * 48), LV_ANIM_OFF);
    } else if (ui.view == VIEW_CONFIRM && step) {
        ui.confirm_focus = LV_CLAMP(0, ui.confirm_focus + step, 1);
    } else if (key == LV_KEY_ENTER && ui.view == VIEW_CONFIRM) {
        if (ui.confirm_focus == 0) screen_show(SCREEN_SETTINGS);
        else confirm_proceed();
    } else {
        return false;
    }
    if (screens_current() == SCREEN_MAINTAIN) render();
    return true;
}
