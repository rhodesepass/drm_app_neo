#include "screen_fido.h"

#include "screen_common.h"
#include "screen_manager.h"
#include "ui_screens/handoff.h"
#include "ui_metrics.h"
#include "fido/fido_store.h"
#include "utils/misc.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { VISIBLE = 6, MENU_COUNT = 3 };
enum { CONFIRM_DELETE, CONFIRM_IMPORT };

typedef enum {
    VIEW_MENU,
    VIEW_LIST,
    VIEW_DETAIL,
    VIEW_CONFIRM,
    VIEW_MESSAGE
} view_t;

static struct {
    lv_obj_t *root, *title, *scroll, *body, *note, *counter;
    lv_obj_t *row[VISIBLE], *name[VISIBLE];
    fido_store_key_t *keys;
    int count;
    bool load_failed;
    view_t view;
    view_t message_return;
    int menu_focus, list_focus, confirm_focus, confirm_kind;
    char heading[64];
    char message[512];
} ui;

static bool set_text(lv_obj_t *label, const char *text)
{
    if (strcmp(lv_label_get_text(label), text) == 0) return false;
    lv_label_set_text(label, text);
    return true;
}

static const char *export_block_reason(void)
{
    if (!is_sdcard_inserted()) return "未插入 SD 卡，无法导出。";
    if (!is_sd_mounted()) return "数据盘未挂载，无法导出。";
    return NULL;
}

static void reload(void)
{
    free(ui.keys);
    ui.keys = NULL;
    int listed = fido_store_list(FIDO_STORE_DIR, &ui.keys);
    ui.load_failed = listed < 0;
    ui.count = listed < 0 ? 0 : listed;
    if (ui.list_focus >= ui.count)
        ui.list_focus = ui.count > 0 ? ui.count - 1 : 0;
}

static const char *rp_text(const fido_store_key_t *key)
{
    return key->rp_id[0] != '\0' ? key->rp_id : "U2F 凭据";
}

static void key_line(const fido_store_key_t *key, char *out, size_t size)
{
    if (key->user_name[0] != '\0')
        snprintf(out, size, "%s（%s）", rp_text(key), key->user_name);
    else
        snprintf(out, size, "%s", rp_text(key));
}

static void append_hex(char *destination, size_t capacity,
                       const uint8_t *data, size_t length)
{
    size_t used = strlen(destination);
    for (size_t index = 0; index < length && used + 3U < capacity; ++index) {
        (void)snprintf(destination + used, capacity - used, "%02x", data[index]);
        used += 2U;
    }
}

static void hide_rows(void)
{
    for (int i = 0; i < VISIBLE; ++i)
        lv_obj_add_flag(ui.row[i], LV_OBJ_FLAG_HIDDEN);
}

static void show_rows(const char *const *texts, int count, int focus, int y0)
{
    int start = count > VISIBLE ? LV_CLAMP(0, focus - 2, count - VISIBLE) : 0;
    for (int i = 0; i < VISIBLE; ++i) {
        int item = start + i;
        if (item >= count) {
            lv_obj_add_flag(ui.row[i], LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        lv_obj_remove_flag(ui.row[i], LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_y(ui.row[i], S(y0 + i * 44));
        if (set_text(ui.name[i], texts[item])) hf_center_label(ui.name[i], 10, 22);
        hf_row_selected(ui.row[i], item == focus);
    }
    lv_label_set_text_fmt(ui.counter, "%d / %d", focus + 1, count);
}

static void show_body(const char *text, int height)
{
    hide_rows();
    lv_obj_remove_flag(ui.scroll, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_height(ui.scroll, S(height));
    lv_obj_scroll_to_y(ui.scroll, 0, LV_ANIM_OFF);
    lv_label_set_text(ui.body, text);
}

static void render(void)
{
    char lines[MENU_COUNT][96];
    const char *menu[MENU_COUNT];
    const char *confirm[2];
    const char *back[1];
    switch (ui.view) {
    case VIEW_MENU: {
        const char *blocked = export_block_reason();
        snprintf(lines[0], sizeof(lines[0]), "查看 / 删除密钥（%d）", ui.count);
        if (!blocked)
            snprintf(lines[1], sizeof(lines[1]), "导出到数据盘");
        else if (!is_sdcard_inserted())
            snprintf(lines[1], sizeof(lines[1]), "导出到数据盘（未插卡）");
        else
            snprintf(lines[1], sizeof(lines[1]), "导出到数据盘（未挂载）");
        snprintf(lines[2], sizeof(lines[2]), "从数据盘导入");
        menu[0] = lines[0];
        menu[1] = lines[1];
        menu[2] = lines[2];
        set_text(ui.title, "FIDO 令牌");
        lv_obj_add_flag(ui.scroll, LV_OBJ_FLAG_HIDDEN);
        show_rows(menu, MENU_COUNT, ui.menu_focus, 48);
        if (ui.load_failed)
            set_text(ui.note, "无法读取本机密钥目录。");
        else if (ui.menu_focus == 1 && blocked)
            set_text(ui.note, blocked);
        else
            set_text(ui.note, "通行密钥存在本机，可以导出到数据盘。");
        break;
    }
    case VIEW_LIST:
        set_text(ui.title, "FIDO 密钥");
        if (ui.count == 0) {
            show_body("没有 FIDO 密钥。\n\n在 FIDO 模式下注册的通行密钥会保存在本机。", 300);
            lv_label_set_text(ui.counter, "0 / 0");
            set_text(ui.note, "长按返回。");
        } else {
            const char *texts[VISIBLE];
            char storage[VISIBLE][FIDO_STORE_MAX_RP_ID + FIDO_STORE_MAX_USER_NAME + 8];
            int start = ui.count > VISIBLE
                ? LV_CLAMP(0, ui.list_focus - 2, ui.count - VISIBLE) : 0;
            int shown = ui.count - start;
            if (shown > VISIBLE) shown = VISIBLE;
            for (int i = 0; i < shown; ++i) {
                key_line(&ui.keys[start + i], storage[i], sizeof(storage[i]));
                texts[i] = storage[i];
            }
            lv_obj_add_flag(ui.scroll, LV_OBJ_FLAG_HIDDEN);
            show_rows(texts, shown, ui.list_focus - start, 48);
            lv_label_set_text_fmt(ui.counter, "%d / %d", ui.list_focus + 1, ui.count);
            set_text(ui.note, "轻触查看详情。");
        }
        break;
    case VIEW_DETAIL: {
        const fido_store_key_t *key = &ui.keys[ui.list_focus];
        char text[1024];
        snprintf(text, sizeof(text),
                 "站点：%s\n用户：%s\n签名计数：%u\n\n用户 ID：\n",
                 rp_text(key),
                 key->user_name[0] != '\0' ? key->user_name : "（无）",
                 (unsigned)key->sign_count);
        if (key->user_id_len > 0U)
            append_hex(text, sizeof(text), key->user_id, key->user_id_len);
        else
            strncat(text, "（无）", sizeof(text) - strlen(text) - 1U);
        strncat(text, "\n\n凭据 ID：\n", sizeof(text) - strlen(text) - 1U);
        append_hex(text, sizeof(text), key->cred_id, FIDO_STORE_CRED_ID_LEN);
        set_text(ui.title, "密钥详情");
        show_body(text, 300);
        lv_label_set_text_fmt(ui.counter, "%d / %d", ui.list_focus + 1, ui.count);
        set_text(ui.note, "上下滑动阅读，轻触删除。");
        break;
    }
    case VIEW_CONFIRM:
        set_text(ui.title, ui.confirm_kind == CONFIRM_DELETE ? "删除密钥" : "导入密钥");
        show_body(ui.confirm_kind == CONFIRM_DELETE
                      ? "将永久删除该 FIDO 密钥。\n对应网站的通行密钥登录会失效。"
                      : "将从数据盘的 fido_keys.tar 导入。\n同名凭据会被覆盖。",
                  120);
        confirm[0] = "取消";
        confirm[1] = "确认";
        show_rows(confirm, 2, ui.confirm_focus, 188);
        set_text(ui.note, ui.confirm_kind == CONFIRM_DELETE
                              ? "确认后无法恢复。"
                              : "导入会合并进本机密钥，不会先清空。");
        break;
    case VIEW_MESSAGE:
        set_text(ui.title, ui.heading);
        show_body(ui.message, 160);
        back[0] = "返回";
        show_rows(back, 1, 0, 228);
        set_text(ui.note, "");
        break;
    }
}

static void open_message(const char *heading, const char *text, view_t back)
{
    snprintf(ui.heading, sizeof(ui.heading), "%s", heading);
    snprintf(ui.message, sizeof(ui.message), "%s", text);
    ui.message_return = back;
    ui.view = VIEW_MESSAGE;
}

static void move(int *focus, int count, int step)
{
    if (count <= 0) return;
    *focus = LV_CLAMP(0, *focus + step, count - 1);
}

static void activate_menu(void)
{
    char error[256];
    char text[192];
    int exported;
    switch (ui.menu_focus) {
    case 0:
        ui.list_focus = 0;
        reload();
        ui.view = VIEW_LIST;
        break;
    case 1: {
        const char *blocked = export_block_reason();
        if (blocked) {
            open_message("无法导出", blocked, VIEW_MENU);
            break;
        }
        exported = fido_store_export(FIDO_STORE_DIR, FIDO_STORE_TAR_PATH,
                                     error, sizeof(error));
        if (exported < 0) {
            open_message("导出失败", error, VIEW_MENU);
        } else {
            snprintf(text, sizeof(text), "已导出 %d 个密钥到\n" FIDO_STORE_TAR_PATH, exported);
            open_message("导出成功", text, VIEW_MENU);
        }
        break;
    }
    default:
        ui.confirm_kind = CONFIRM_IMPORT;
        ui.confirm_focus = 0;
        ui.view = VIEW_CONFIRM;
        break;
    }
}

static void activate_confirm(void)
{
    char error[256];
    char text[128];
    error[0] = '\0';
    if (ui.confirm_focus == 0) {
        ui.view = ui.confirm_kind == CONFIRM_DELETE ? VIEW_DETAIL : VIEW_MENU;
        return;
    }
    if (ui.confirm_kind == CONFIRM_DELETE) {
        if (ui.list_focus < ui.count &&
            fido_store_delete(FIDO_STORE_DIR, &ui.keys[ui.list_focus],
                              error, sizeof(error)) == 0) {
            reload();
            open_message("已删除", "该密钥已从本机移除。", VIEW_LIST);
        } else {
            open_message("删除失败", error[0] ? error : "删除凭据文件失败", VIEW_DETAIL);
        }
        return;
    }
    int imported = fido_store_import(FIDO_STORE_DIR, FIDO_STORE_TAR_PATH,
                                     error, sizeof(error));
    reload();
    if (imported < 0) {
        open_message("导入失败", error, VIEW_MENU);
    } else {
        snprintf(text, sizeof(text), "已导入 %d 个密钥。", imported);
        open_message("导入成功", text, VIEW_MENU);
    }
}

static void enter(lv_event_t *event)
{
    if (lv_event_get_target(event) != ui.root) return;
    if (lv_event_get_code(event) == LV_EVENT_SCREEN_LOAD_START) {
        lv_group_remove_all_objs(screens_group());
        ui.view = VIEW_MENU;
        ui.menu_focus = 0;
        reload();
        render();
    }
}

lv_obj_t *screen_fido_create(void)
{
    ui.root = ui_screen_root_bare();
    lv_obj_set_style_bg_opa(ui.root, LV_OPA_TRANSP, 0);
    lv_obj_t *panel = hf_panel(ui.root, 16, 90, 328, 460, ui_theme_is_dark() ? 235 : 245);
    ui.title = hf_label_unclipped(panel, 16, 14, 296, UI_FONT_HEAD, "FIDO 令牌");
    for (int i = 0; i < VISIBLE; ++i) {
        ui.row[i] = hf_row(panel, 8, 48 + 44 * i, 310, 44);
        ui.name[i] = hf_label_unclipped(ui.row[i], 10, 0, 290, UI_FONT_BODY, "");
        lv_obj_set_height(ui.name[i], S(24));
        lv_label_set_long_mode(ui.name[i], LV_LABEL_LONG_DOT);
    }
    ui.scroll = lv_obj_create(panel);
    lv_obj_remove_style_all(ui.scroll);
    lv_obj_set_pos(ui.scroll, S(16), S(48));
    lv_obj_set_size(ui.scroll, S(296), S(300));
    lv_obj_set_scrollbar_mode(ui.scroll, LV_SCROLLBAR_MODE_OFF);
    ui.body = hf_label(ui.scroll, 0, 0, 296, UI_FONT_BODY, "");
    lv_label_set_long_mode(ui.body, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_line_space(ui.body, S(2), 0);
    ui.note = hf_label_unclipped(panel, 16, 360, 296, UI_FONT_BODY, "");
    lv_label_set_long_mode(ui.note, LV_LABEL_LONG_WRAP);
    ui.counter = hf_label_unclipped(panel, 222, 418, 84, UI_FONT_META, "");
    lv_obj_set_style_text_align(ui.counter, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_add_event_cb(ui.root, enter, LV_EVENT_SCREEN_LOAD_START, NULL);
    render();
    return ui.root;
}

bool screen_fido_key(uint32_t key)
{
    int step = key == LV_KEY_RIGHT ? 1 : key == LV_KEY_LEFT ? -1 : 0;
    if (key == LV_KEY_ESC) {
        if (ui.view == VIEW_MENU) {
            screen_show(SCREEN_SETTINGS);
            return true;
        }
        if (ui.view == VIEW_LIST) ui.view = VIEW_MENU;
        else if (ui.view == VIEW_DETAIL) ui.view = VIEW_LIST;
        else if (ui.view == VIEW_CONFIRM)
            ui.view = ui.confirm_kind == CONFIRM_DELETE ? VIEW_DETAIL : VIEW_MENU;
        else ui.view = ui.message_return;
    } else if (ui.view == VIEW_MENU && step) {
        move(&ui.menu_focus, MENU_COUNT, step);
    } else if (ui.view == VIEW_LIST && step && ui.count > 0) {
        move(&ui.list_focus, ui.count, step);
    } else if (ui.view == VIEW_DETAIL && step) {
        lv_obj_scroll_to_y(ui.scroll,
                           lv_obj_get_scroll_y(ui.scroll) + S(step * 48),
                           LV_ANIM_OFF);
    } else if (ui.view == VIEW_CONFIRM && step) {
        move(&ui.confirm_focus, 2, step);
    } else if (key == LV_KEY_ENTER) {
        if (ui.view == VIEW_MENU) activate_menu();
        else if (ui.view == VIEW_LIST && ui.count > 0) ui.view = VIEW_DETAIL;
        else if (ui.view == VIEW_DETAIL) {
            ui.confirm_kind = CONFIRM_DELETE;
            ui.confirm_focus = 0;
            ui.view = VIEW_CONFIRM;
        } else if (ui.view == VIEW_CONFIRM) activate_confirm();
        else if (ui.view == VIEW_MESSAGE) ui.view = ui.message_return;
    } else {
        return false;
    }
    if (ui.view == VIEW_DETAIL && (ui.list_focus < 0 || ui.list_focus >= ui.count))
        ui.view = VIEW_LIST;
    render();
    return true;
}
