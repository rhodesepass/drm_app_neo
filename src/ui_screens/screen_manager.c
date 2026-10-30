#include "screen_manager.h"
#include "ui_plane.h"
#include "config.h"
#include "ui_metrics.h"
#include "styles.h"
#include "ui_backend.h"
#include "utils/log.h"

#include <stdint.h>

#include "screens/screen_mainmenu.h"
#include "screens/screen_oplist.h"
#include "screens/screen_sysinfo.h"
#include "screens/screen_spinner.h"
#include "screens/screen_displayimg.h"
#include "screens/screen_filemanager.h"
#include "screens/screen_settings.h"
#include "screens/screen_applist.h"
#include "screens/screen_warning.h"
#include "screens/screen_confirm.h"
#include "screens/screen_usbselect.h"
#include "screens/screen_lockhint.h"

typedef lv_obj_t *(*screen_create_fn)(void);
typedef void (*screen_tick_fn)(void);

typedef struct {
    screen_create_fn create;
    screen_tick_fn   tick;
    lv_obj_t        *obj;   // 懒创建后缓存
    int              panel_y; // 该屏 UI 平面在面板上的停靠 Y (DEBE 图层坐标)
    bool             rebuild_pending; // 下次实际加载该屏时重建
} screen_entry_t;

static screen_entry_t s_screens[SCREEN_COUNT];
static screen_id_t    s_current = SCREEN_SPINNER;
static lv_group_t    *s_group;

// ---- 平台服务钩子：弱符号默认空实现，设备侧覆盖 ----
__attribute__((weak)) void ui_hook_shutdown_request(void)
{
    log_debug("[nav] shutdown request (no platform handler)");
}
// 过渡动画期间静音/解禁按键,平台侧覆盖(设备接 key_enc_evdev)。默认空实现。
__attribute__((weak)) void ui_hook_input_mute(bool mute)
{
    (void)mute;
}
__attribute__((weak)) void ui_hook_displayimg_key(uint32_t key)
{
    (void)key;
}
__attribute__((weak)) void ui_hook_restart(void)
{
    log_debug("[nav] restart request (no platform handler)");
}
__attribute__((weak)) void ui_hook_format_sd(void)
{
    log_debug("[nav] format SD request (no platform handler)");
}
__attribute__((weak)) void ui_hook_srgn_config(void)
{
    log_debug("[nav] srgn config request (no platform handler)");
}
__attribute__((weak)) void ui_hook_filemanager_mount(lv_obj_t *container)
{
    (void)container;
}
__attribute__((weak)) void ui_hook_filemanager_enter(lv_group_t *group)
{
    (void)group;
}
__attribute__((weak)) void ui_hook_filemanager_leave(void)
{
}

lv_group_t *screens_group(void) { return s_group; }
screen_id_t screens_current(void) { return s_current; }

static void register_screens(void)
{
    // 停靠 Y：mainmenu/oplist 是"滑到下方、上方露出立绘"的卡片；
    // 其余屏停靠 0 (满屏)；spinner 停在 SCREEN_HEIGHT (藏到屏幕下方)。
    s_screens[SCREEN_MAINMENU]   = (screen_entry_t){ screen_mainmenu_create,   screen_mainmenu_tick,   NULL, UI_MAINMENU_Y, false };
    s_screens[SCREEN_OPLIST]     = (screen_entry_t){ screen_oplist_create,     NULL,                   NULL, UI_OPLIST_Y, false };
    s_screens[SCREEN_SYSINFO]    = (screen_entry_t){ screen_sysinfo_create,    screen_sysinfo_tick,    NULL, 0, false };
    s_screens[SCREEN_SPINNER]    = (screen_entry_t){ screen_spinner_create,    NULL,                   NULL, SCREEN_HEIGHT, false };
    s_screens[SCREEN_DISPLAYIMG] = (screen_entry_t){ screen_displayimg_create, screen_displayimg_tick, NULL, 0, false };
    s_screens[SCREEN_FILEMANAGER]= (screen_entry_t){ screen_filemanager_create,NULL,                   NULL, 0, false };
    s_screens[SCREEN_SETTINGS]   = (screen_entry_t){ screen_settings_create,   screen_settings_tick,   NULL, 0, false };
    s_screens[SCREEN_APPLIST]    = (screen_entry_t){ screen_applist_create,    screen_applist_tick,    NULL, 0, false };
    s_screens[SCREEN_WARNING]    = (screen_entry_t){ screen_warning_create,    NULL,                   NULL, UI_WARNING_Y, false };
    s_screens[SCREEN_CONFIRM]    = (screen_entry_t){ screen_confirm_create,    NULL,                   NULL, UI_CONFIRM_Y, false };
    s_screens[SCREEN_USBSELECT]  = (screen_entry_t){ screen_usbselect_create,  NULL,                   NULL, UI_USBSELECT_Y, false };
    s_screens[SCREEN_LOCKHINT]   = (screen_entry_t){ screen_lockhint_create,   NULL,                   NULL, UI_LOCKHINT_Y, false };
}

// 瞬切内容，不做 LVGL 软件过渡。过渡观感交给硬件图层 Y 滑动(ui_plane_move)：
// UI 是单 buffer 直绘，LVGL 的 fade/move 动画会连续多帧全屏重绘，撞上 DEBE 扫描
// 会持续撕裂；DEBE 图层滑动只挪坐标不重绘 FB，才是无撕裂的过渡。
static void load_now(screen_id_t id)
{
    screen_entry_t *screen = &s_screens[id];
    if (!screen->obj) {
        return;
    }

    if (screen->rebuild_pending) {
        lv_obj_t *old = screen->obj;
        lv_obj_t *fresh = screen->create();
        if (!fresh) {
            log_error("screen %d rebuild failed", (int)id);
            return;
        }

        screen->obj = fresh;
        screen->rebuild_pending = false;
        lv_screen_load(fresh);

        // 新屏成为 active 后再删旧屏；旧屏可能仍是切屏前实际显示的页面。
        lv_obj_delete(old);
        return;
    }

    lv_screen_load(screen->obj);
}

// ---- 停靠态 ----
// spinner 停在 SCREEN_HEIGHT = 整层滑出屏幕，DEBE 对屏幕外的图层本就不取数，
// 关不关层都一样(而且关层要重挂、慢且会引发图层重排)。唯一还在白花的是
// spinner 的 lv_anim：每 33ms invalidate 一次 -> LVGL 渲染 + flush memcpy 进扫描
// FB。屏幕外没人看，这就是纯 CPU 浪费。落到隐藏态时把动画停掉即可，图层不动。
static bool s_parked;

static void plane_park(void)
{
    if (s_parked) return;
    s_parked = true;

    screen_spinner_stop_anim();
    screens_rebuild(SCREEN_SPINNER);   // 动画停了回不来，下次显示这屏时重建
    log_debug("ui anim parked");
}

static void plane_unpark(void)
{
    if (!s_parked) return;
    s_parked = false;
}

// ============ 主界面菜单锁 ============
// 主展示(spinner)态下按键防误触：单击 KEY1 呼出屏幕下侧提示条，再次长按 KEY1
// 满设定时长即放行按键；解锁后无操作超过设定时间自动回锁，并弹一次"已锁定"提示。
#define UI_LOCK_ARM_TIMEOUT  4000   // 呼出后一直没长按: 收回提示条(仍锁定)
#define UI_LOCK_NOTICE_MS    2000   // "已锁定"提示停留时长
#define UI_LOCK_INTERRUPT_MS 1500   // "解锁中断"提示停留时长

static struct {
    bool     active;         // 锁定生效 (仅在主展示态有意义)
    bool     holding;        // 正在长按计时
    bool     rised;          // 提示条已露出
    bool     notice;         // 露出的是"已锁定"提示(非解锁提示)
    bool     notice_pending; // 已回锁, 等回到主展示再补提示
    bool     interrupted;    // 长按中途松开: 正在显示"解锁中断"
    uint32_t start_ms;       // 本次长按起点
    uint32_t arm_ms;         // 提示条露出时刻 (超时收回用)
    uint32_t last_act_ms;    // 解锁态最近一次按键时刻 (自动回锁计时)
} s_lock;

static void lock_tick(void);

// LVGL 的 lv_indev_active() 对 encoder 类型通常为 NULL，需按类型遍历取当前 indev。
static lv_indev_t *encoder_indev(void)
{
    lv_indev_t *i = lv_indev_get_next(NULL);
    while (i) {
        if (lv_indev_get_type(i) == LV_INDEV_TYPE_ENCODER) return i;
        i = lv_indev_get_next(i);
    }
    return NULL;
}

// 呼出解锁条：屏内容在屏外重绘(可见区无撕裂)，再把 UI 平面滑到底边露出这一条。
static void lockhint_raise(void)
{
    screen_entry_t *e = &s_screens[SCREEN_LOCKHINT];
    if (!e->obj) {
        e->obj = e->create();
    }
    if (!e->obj) return;

    plane_unpark();
    load_now(SCREEN_LOCKHINT);
    ui_plane_move(SCREEN_HEIGHT, UI_LOCKHINT_Y, 200 * 1000, 0);
    s_current = SCREEN_LOCKHINT;
    s_lock.rised = true;
    s_lock.arm_ms = lv_tick_get();
}

// 收回解锁条，回到主展示隐藏态。
static void lockhint_drop(void)
{
    if (!s_lock.rised) return;
    s_lock.rised = false;
    s_lock.holding = false;
    s_lock.notice = false;
    ui_plane_move(UI_LOCKHINT_Y, SCREEN_HEIGHT, 150 * 1000, 0);
    s_current = SCREEN_SPINNER;
    plane_park();
}

// ---- 过渡幕帘 ----
// partial 单 buffer 下全屏重绘有肉眼可见的自上而下刷新波前。遮盖办法：所有切屏
// 统一走"下潜到只露幕帘条 → 藏着 lv_refr_now 同步画完 → 回升"(原 spinner intro
// 的推广)。幕帘挂在 lv_layer_top()，lv_screen_load 换屏不销毁；停靠 UI_SPINNER_INTRO_Y
// 时屏上只剩这条(像素不变)，底下换什么都看不见。
static lv_obj_t  *s_curtain;
static lv_timer_t *s_swap_timer;   // 在途的换内容定时器 (dip 到位后触发)

static void curtain_build(void)
{
    s_curtain = lv_obj_create(lv_layer_top());
    lv_obj_set_pos(s_curtain, 0, 0);
    lv_obj_set_size(s_curtain, S(UI_BASE_WIDTH), SCREEN_HEIGHT - UI_SPINNER_INTRO_Y);
    lv_obj_set_style_pad_all(s_curtain, 0, LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_set_style_radius(s_curtain, 0, LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_set_style_border_width(s_curtain, 0, LV_PART_MAIN | LV_STATE_DEFAULT);
    add_style_screen_bg(s_curtain);   // 不透明底，盖住底下的换屏重绘

    // 内容与 screen_spinner 顶条一致："正在提交反馈至神经" 过场观感
    lv_obj_t *sp = lv_spinner_create(s_curtain);
    lv_obj_set_pos(sp, S(20), S(5));
    lv_obj_set_size(sp, S(44), S(44));
    lv_obj_set_style_arc_width(sp, S(6), LV_PART_INDICATOR | LV_STATE_DEFAULT);
    lv_obj_set_style_arc_width(sp, S(6), LV_PART_MAIN | LV_STATE_DEFAULT);
    add_style_spinner_arc(sp);

    lv_obj_t *status = lv_label_create(s_curtain);
    lv_obj_set_pos(status, S(80), S(24));
    add_style_label_small(status);
    lv_label_set_text(status, "正在提交反馈至神经...");

    lv_obj_t *log = lv_label_create(s_curtain);
    lv_obj_set_pos(log, S(230), S(0));
    add_style_label_small(log);
    add_style_log_text(log);
    lv_label_set_text(log,
        "RDEP Connection\n==> Rhodes Island\n[OK] TLS Handshake\n[OK] ::43232->::22");

    lv_obj_add_flag(s_curtain, LV_OBJ_FLAG_HIDDEN);
}

static void curtain_show(void)
{
    if (!s_curtain) curtain_build();
    lv_anim_delete(s_curtain, NULL);   // 收帘动画在途时被再次触发：先复位
    lv_obj_set_y(s_curtain, 0);
    lv_obj_remove_flag(s_curtain, LV_OBJ_FLAG_HIDDEN);

    // 过渡动画开始:静音按键直到收帘落地(curtain_retract_done_cb)。链式切屏时
    // 会重复置位,无害;每次过渡最终都会走 swap_cb->curtain_retract->done_cb 解禁。
    ui_hook_input_mute(true);
}

static void curtain_retract_done_cb(lv_anim_t *a)
{
    (void)a;
    lv_obj_add_flag(s_curtain, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_y(s_curtain, 0);

    ui_hook_input_mute(false);   // 过渡落地,解禁按键

    // 收帘完成 = 这次过渡彻底落地(rise 早在 150ms 前就到位了)，FB 内容已定格。
    // 落到 spinner 就是落到隐藏态，此刻才进停靠。过渡途中被打断时 curtain_show
    // 会 lv_anim_delete 掉本动画，本 cb 不会触发，不会误停靠。
    if (s_current == SCREEN_SPINNER) {
        plane_park();
    }
}

// 回升到位后把幕帘往上滑出画面再隐藏，避免顶条内容瞬间跳变。
// 收帘是小面积软件动画(仅幕帘条高)，每帧一个 partial 块，撕裂可忽略。
static void curtain_retract(uint32_t delay_ms)
{
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, s_curtain);
    lv_anim_set_exec_cb(&a, (lv_anim_exec_xcb_t)lv_obj_set_y);
    lv_anim_set_values(&a, 0, -(SCREEN_HEIGHT - UI_SPINNER_INTRO_Y));
    lv_anim_set_duration(&a, UI_TRANSITION_CURTAIN_RETRACT_MS);
    lv_anim_set_delay(&a, delay_ms);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_in);
    lv_anim_set_completed_cb(&a, curtain_retract_done_cb);
    lv_anim_start(&a);
}

// dip 到位：幕帘遮着换内容并同步画完(重绘波前发生在此刻，屏上只剩幕帘)，再回升。
static void swap_cb(lv_timer_t *t)
{
    screen_id_t id = (screen_id_t)(intptr_t)lv_timer_get_user_data(t);
    s_swap_timer = NULL;
    load_now(id);
    lv_refr_now(NULL);
    ui_plane_move(UI_SPINNER_INTRO_Y, s_screens[id].panel_y,
                  UI_TRANSITION_RISE_DURATION, 0);
    curtain_retract(UI_TRANSITION_RISE_DURATION / 1000);
}

void screens_init(void)
{
    s_group = lv_group_create();
    register_screens();

    // 首屏 spinner：UI 平面停在 SCREEN_HEIGHT (隐藏)，与 drm_warpper mount 一致。
    s_current = SCREEN_SPINNER;
    if (!s_screens[SCREEN_SPINNER].obj && s_screens[SCREEN_SPINNER].create) {
        s_screens[SCREEN_SPINNER].obj = s_screens[SCREEN_SPINNER].create();
    }
    load_now(SCREEN_SPINNER);

    // 开机即隐藏态：直接停掉 spinner 动画，第一次按键前不必空转重画。
    plane_park();

    // 主展示态默认上锁：防背包挂载时的误触。
    s_lock.active = true;
}

void screen_show(screen_id_t id)
{
    if (id < 0 || id >= SCREEN_COUNT || !s_screens[id].create) {
        log_warn("screen_show: screen %d not registered (skeleton)", (int)id);
        return;
    }
    if (id == s_current) {
        return;
    }

    // 回到主展示(非解锁条滑出路径)即重新上锁
    if (id == SCREEN_SPINNER && s_current != SCREEN_LOCKHINT) {
        s_lock.active = true;
        s_lock.notice_pending = false;
    }

    // 导航按钮用 LV_EVENT_PRESSED 触发切屏，切走后该按钮收不到 RELEASED，
    // pressed(黑)态会残留到这屏下次显示(屏对象缓存复用不销毁)。切屏前手动把
    // 当前按下项(encoder 下即 group focused)的 pressed 清掉，并复位 indev，
    // 免得这次按压的 release 落到新屏上误触发。
    lv_obj_t *pressed = lv_group_get_focused(s_group);
    if (pressed) {
        lv_obj_remove_state(pressed, LV_STATE_PRESSED);
    }
    lv_indev_t *indev = lv_indev_active();
    if (indev) {
        lv_indev_reset(indev, NULL);
    }

    if (!s_screens[id].obj) {
        s_screens[id].obj = s_screens[id].create();
    }

    plane_unpark();   // 离开隐藏态：清停靠标志，下次落回 spinner 会重新停动画

    // 统一两段式：下潜到只露幕帘 → swap_cb 藏着换内容 → 回升到目标停靠 Y。
    // from==spinner 时 from_y=SCREEN_HEIGHT，第一段就是原 intro 的上浮，同一段代码。
    curtain_show();
    if (!s_swap_timer) {
        ui_plane_move(s_screens[s_current].panel_y, UI_SPINNER_INTRO_Y,
                      UI_TRANSITION_DIP_DURATION, 0);
        s_swap_timer = lv_timer_create(swap_cb, UI_TRANSITION_DIP_DURATION / 1000,
                                       (void *)(intptr_t)id);
        lv_timer_set_repeat_count(s_swap_timer, 1); // 一次性，触发后自动删除
    } else {
        // 上一次过渡还在下潜途中：只改目的地，不再叠一段动画
        lv_timer_set_user_data(s_swap_timer, (void *)(intptr_t)id);
    }

    s_current = id;
}

void screens_tick(void)
{
    lock_tick();
    if (s_screens[s_current].tick) {
        s_screens[s_current].tick();
    }
}

void screens_rebuild(screen_id_t id)
{
    if (id < 0 || id >= SCREEN_COUNT || !s_screens[id].obj) {
        return;
    }

    // 这里只标脏。screen_show 会先把 UI 平面下潜到幕帘位置，swap_cb 真正加载
    // 该屏时才重建，避免刷新完成通知删除仍处于 active 状态的干员页。
    s_screens[id].rebuild_pending = true;
}

static void lock_tick(void)
{
    uint32_t now = lv_tick_get();

    if (!s_lock.active) {
        // 解锁态：无操作超过设定时间 -> 自动回锁
        if (lv_tick_elaps(s_lock.last_act_ms) < ui_backend_auto_lock_ms()) return;
        s_lock.active = true;
        s_lock.notice_pending = true;
    }

    // "解锁中断"停留到期：收起弹窗，本次解锁流程结束
    if (s_lock.interrupted) {
        if (lv_tick_elaps(s_lock.arm_ms) >= UI_LOCK_INTERRUPT_MS) {
            s_lock.interrupted = false;
            lockhint_drop();
        }
        return;
    }

    // 回锁后回到主展示，补一次"已锁定"提示
    if (s_lock.notice_pending && s_current == SCREEN_SPINNER && !s_lock.rised) {
        s_lock.notice_pending = false;
        s_lock.notice = true;
        screen_lockhint_set_notice();
        lockhint_raise();
        return;
    }

    if (s_lock.rised && !s_lock.holding &&
        lv_tick_elaps(s_lock.arm_ms) >=
            (s_lock.notice ? UI_LOCK_NOTICE_MS : UI_LOCK_ARM_TIMEOUT)) {
        lockhint_drop();   // 提示到期：收回，锁定状态不变
        return;
    }
    if (!s_lock.holding) return;

    lv_indev_t *indev = encoder_indev();
    uint32_t elapsed = lv_tick_elaps(s_lock.start_ms);
    uint32_t hold_ms = ui_backend_unlock_hold_ms();
    bool pressed = indev && lv_indev_get_state(indev) == LV_INDEV_STATE_PRESSED;

    if (elapsed >= hold_ms) {
        s_lock.holding = false;
        s_lock.active = false;               // 解锁：本次按键开始放行
        s_lock.last_act_ms = now;            // 从这一刻起算自动回锁
        screen_lockhint_set_state(false, 0, hold_ms);
        lockhint_drop();
        return;
    }
    if (!pressed) {
        // 长按中途松开：进度归零、提示解锁中断，短暂停留后收起弹窗
        s_lock.holding = false;
        s_lock.interrupted = true;
        s_lock.arm_ms = now;
        screen_lockhint_set_interrupted();
        return;
    }
    screen_lockhint_set_state(true, elapsed, hold_ms);
}

// ============ 按键导航状态机 (原 scr_transition.c::screen_key_event_cb) ============
//
// 平台无关的导航策略；屏切换统一走 screen_show，平台服务走 ui_hook_*。
// 注: WARNING / CONFIRM 在新架构里按"模态服务"处理，铺到那步再补对应分支。

void screens_handle_key(uint32_t key)
{
    // 主界面菜单锁：锁定态吞掉全部按键(含关机键)，只认 KEY1 的"单击呼出 + 再次长按"
    if (s_lock.active) {
        if (s_current == SCREEN_SPINNER && key == LV_KEY_LEFT) {
            s_lock.notice = false;
            s_lock.notice_pending = false;
            s_lock.interrupted = false;
            screen_lockhint_set_state(false, 0, ui_backend_unlock_hold_ms());
            lockhint_raise();
        } else if (s_current == SCREEN_LOCKHINT && key == LV_KEY_LEFT) {
            s_lock.notice = false;
            s_lock.interrupted = false;
            s_lock.holding = true;
            s_lock.start_ms = lv_tick_get();
        }
        return;
    }

    s_lock.last_act_ms = lv_tick_get();   // 解锁态有操作: 重置自动回锁计时

    if (key == LV_KEY_END) {
        ui_hook_shutdown_request();
    }

    // 扩列图：3/4 键(ESC/ENTER)关闭回 spinner，其余键交给扩列图自身
    if (s_current == SCREEN_DISPLAYIMG) {
        if (key == LV_KEY_ESC || key == LV_KEY_ENTER) {
            screen_show(SCREEN_SPINNER);
        } else {
            ui_hook_displayimg_key(key);
        }
        return;
    }

    // 确认框：ESC 等同取消，回 spinner
    if (s_current == SCREEN_CONFIRM) {
        if (key == LV_KEY_ESC) {
            screen_confirm_escape();
        }
        return;
    }

    // 干员列表排序模式：方向键移动被拎干员，ESC 退出排序(落盘)，均吞掉按键留在列表屏
    if (s_current == SCREEN_OPLIST && screen_oplist_is_reordering()) {
        if (key == LV_KEY_LEFT || key == LV_KEY_RIGHT) {
            screen_oplist_reorder_move(key);
        } else if (key == LV_KEY_ESC) {
            screen_oplist_exit_reorder(true);
        }
        return;
    }

    // 主菜单 / 干员列表：ESC 回 spinner
    if (s_current == SCREEN_MAINMENU || s_current == SCREEN_OPLIST) {
        if (key == LV_KEY_ESC) {
            screen_show(SCREEN_SPINNER);
        }
        return;
    }

    // 文件管理器：进屏即编辑态浏览文件表，ESC 一下直接回主菜单(不退编辑态)
    if (s_current == SCREEN_FILEMANAGER) {
        if (key == LV_KEY_ESC) {
            ui_hook_filemanager_leave(); // 存当前浏览目录，下次恢复
            screen_show(SCREEN_MAINMENU);
        }
        return;
    }

    // 其他屏(非 spinner)：非编辑态下 ESC 回主菜单，否则退出编辑态
    if (s_current != SCREEN_SPINNER) {
        bool is_editing = lv_group_get_editing(s_group);
        if (key == LV_KEY_ESC) {
            if (!is_editing) {
                screen_show(SCREEN_MAINMENU);
            } else {
                lv_group_set_editing(s_group, false);
            }
        }
        return;
    }

    // spinner(空界面)：方向键出干员列表，回车出扩列图，ESC 出主菜单
    switch (key) {
        case LV_KEY_LEFT:
        case LV_KEY_RIGHT:
            screen_show(SCREEN_OPLIST);
            break;
        case LV_KEY_ENTER:
            screen_show(SCREEN_DISPLAYIMG);
            break;
        case LV_KEY_ESC:
            screen_show(SCREEN_MAINMENU);
            break;
        default:
            break;
    }
}
