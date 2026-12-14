#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif
#include "screen_clock.h"

#include "screen_manager.h"
#include "screen_common.h"
#include "ui_metrics.h"
#include "ui_screens/handoff.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { BACK, AUTO, YEAR, MONTH, DAY, HOUR, MINUTE, SAVE, ROWS };
static const char *const names[] = {
    "返回设置", "自动校时", "年", "月", "日", "时", "分", "保存日期和时间",
};
static struct {
    lv_obj_t *row[ROWS], *value[ROWS], *note;
    int focus, offset;
    bool editing, valid;
    struct tm draft;
    uint32_t checked;
} view;

static bool read_settings(int *automatic, int *offset)
{
    int valid = 0;
    *automatic = -1;
    *offset = 480;
    FILE *file = fopen("/run/epass-time", "r");
    if (file) {
        if (fscanf(file, "%d %d %d", &valid, automatic, offset) != 3) {
            valid = 0;
            *automatic = -1;
            *offset = 480;
        }
        fclose(file);
    }
    return valid == 1;
}

static bool read_clock(struct tm *local, int *automatic, int *offset)
{
    bool valid = read_settings(automatic, offset);
    time_t now = time(NULL) + *offset * 60;
    return valid && gmtime_r(&now, local) && local->tm_year >= 120 && local->tm_year < 200;
}

void screen_clock_timestamp(uint32_t ts, char text[16])
{
    struct tm local;
    time_t when = ts;
#if EPASS_PLATFORM_F1C || defined(EPASS_PC_TARGET)
#ifdef _WIN32
    bool valid = localtime_s(&local, &when) == 0;
#else
    bool valid = localtime_r(&when, &local) != NULL;
#endif
#else
    int automatic, offset;
    read_settings(&automatic, &offset);
    when += offset * 60;
    bool valid = gmtime_r(&when, &local) != NULL;
#endif
    if (!valid || local.tm_year < 120 || !strftime(text, 16, "%m-%d %H:%M", &local))
        strcpy(text, "时间未知");
}

void screen_clock_text(char text[6])
{
    struct tm local;
#if EPASS_PLATFORM_F1C || defined(EPASS_PC_TARGET)
    time_t now = time(NULL);
#ifdef _WIN32
    bool valid = localtime_s(&local, &now) == 0;
#else
    bool valid = localtime_r(&now, &local) != NULL;
#endif
    valid = valid && local.tm_year >= 120 && local.tm_year < 200;
#else
    int automatic, offset;
    bool valid = read_clock(&local, &automatic, &offset);
#endif
    if (!valid || strftime(text, 6, "%H:%M", &local) != 5) memcpy(text, "--:--", 6);
}

static bool control(const char *command)
{
    FILE *file = fopen("/sys/class/power_supply/epass-bmc/bmc_control", "w");
    if (!file) return false;
    bool sent = fputs(command, file) >= 0;
    return !fclose(file) && sent;
}

static void field_value(int item, int value)
{
    char text[24];
    snprintf(text, sizeof(text), "%02d", value);
    if (strcmp(lv_label_get_text(view.value[item]), text)) lv_label_set_text(view.value[item], text);
}

static void render(void)
{
    for (int item = 0; item < ROWS; ++item) hf_row_selected(view.row[item], item == view.focus);
    if (!view.valid && !view.editing) {
        for (int item = YEAR; item <= MINUTE; ++item) {
            if (strcmp(lv_label_get_text(view.value[item]), "--")) lv_label_set_text(view.value[item], "--");
        }
        return;
    }
    field_value(YEAR, view.draft.tm_year + 1900);
    field_value(MONTH, view.draft.tm_mon + 1);
    field_value(DAY, view.draft.tm_mday);
    field_value(HOUR, view.draft.tm_hour);
    field_value(MINUTE, view.draft.tm_min);
}

static void change_field(int step)
{
    struct tm *d = &view.draft;
    switch (view.focus) {
    case YEAR: d->tm_year = LV_CLAMP(120, d->tm_year + step, 199); break;
    case MONTH: d->tm_mon = LV_CLAMP(0, d->tm_mon + step, 11); break;
    case DAY: d->tm_mday = LV_CLAMP(1, d->tm_mday + step, 31); break;
    case HOUR: d->tm_hour = (d->tm_hour + step + 24) % 24; break;
    case MINUTE: d->tm_min = (d->tm_min + step + 60) % 60; break;
    }
    struct tm last = {.tm_year = d->tm_year, .tm_mon = d->tm_mon + 1};
    timegm(&last);
    d->tm_mday = LV_MIN(last.tm_mday, d->tm_mday);
}

static void refresh(void)
{
    struct tm local;
    int automatic, offset;
    view.valid = read_clock(&local, &automatic, &offset);
    const char *policy = automatic < 0 ? "—" : automatic ? "开" : "关";
    if (strcmp(lv_label_get_text(view.value[AUTO]), policy)) lv_label_set_text(view.value[AUTO], policy);
    if (!view.editing && view.valid) {
        view.draft = local;
        view.offset = offset;
    }
    if (!view.editing) render();
}

static void enter(lv_event_t *event)
{
    (void)event;
    int automatic;
    view.editing = false;
    if (!read_clock(&view.draft, &automatic, &view.offset))
        view.draft = (struct tm){.tm_year = atoi(&__DATE__[7]) - 1900, .tm_mday = 1};
    lv_label_set_text(view.note, "开启后，连接 App 或管理网页时自动校时。");
    view.focus = AUTO;
    refresh();
    render();
}

lv_obj_t *screen_clock_create(void)
{
    lv_obj_t *root = ui_screen_root();
    lv_obj_t *panel = hf_panel(root, 17, 70, 326, 500, LV_OPA_COVER);
    hf_label_unclipped(panel, 14, 12, 292, UI_FONT_TITLE, "日期和时间");
    for (int i = 0; i < ROWS; ++i) {
        view.row[i] = hf_row(panel, 9, 53 + i * 42, 308, 42);
        hf_center_label(hf_label_unclipped(view.row[i], 10, 0, 190, UI_FONT_BODY, names[i]), 10, 21);
        view.value[i] = hf_label_unclipped(view.row[i], 196, 0, 98, UI_FONT_BODY, "");
        lv_obj_set_style_text_align(view.value[i], LV_TEXT_ALIGN_RIGHT, 0);
        hf_center_label(view.value[i], 196, 21);
    }
    view.note = hf_label(panel, 14, 409, 292, UI_FONT_META, "");
    lv_obj_add_event_cb(root, enter, LV_EVENT_SCREEN_LOAD_START, NULL);
    return root;
}

bool screen_clock_key(uint32_t key)
{
    if (key == LV_KEY_ESC) {
        if (!view.editing) screen_show(SCREEN_SETTINGS);
        else enter(NULL);
        return true;
    }
    if (key == LV_KEY_LEFT || key == LV_KEY_RIGHT) {
        int step = key == LV_KEY_LEFT ? -1 : 1;
        if (view.editing && view.focus >= YEAR && view.focus <= MINUTE) change_field(step);
        else view.focus = LV_CLAMP(BACK, view.focus + step, SAVE);
    } else if (key == LV_KEY_ENTER) {
        if (view.focus == BACK) { screen_show(SCREEN_SETTINGS); return true; }
        if (view.focus == AUTO) {
            if (!control("time-policy toggle"))
                lv_label_set_text(view.note, "无法修改自动校时，请重试。");
            else lv_label_set_text(view.note, "开启后，连接 App 或管理网页时自动校时。");
        } else if (view.focus < SAVE) {
            if (view.editing) ++view.focus;
            else {
                view.editing = true;
                int offset = view.offset;
                int absolute = abs(offset);
                lv_label_set_text_fmt(view.note, "UTC%c%02d:%02d　滑动调整，轻触下一项，长按取消。",
                                      offset < 0 ? '-' : '+', absolute / 60, absolute % 60);
            }
        } else if (view.editing) {
            char command[48];
            struct tm value = view.draft;
            value.tm_sec = 0;
            long long epoch = (long long)timegm(&value) - view.offset * 60LL;
            snprintf(command, sizeof(command), "date %lld %d", epoch, view.offset);
            if (control(command)) {
                view.editing = false;
                lv_label_set_text(view.note, "日期和时间已保存。");
            } else lv_label_set_text(view.note, "无法保存时间，请重试。");
        } else lv_label_set_text(view.note, "请先选择年、月、日或时间进行设置。");
    } else return false;
    render();
    return true;
}

void screen_clock_tick(void)
{
    if (lv_tick_elaps(view.checked) < 500) return;
    view.checked = lv_tick_get();
    refresh();
}
