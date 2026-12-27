#pragma once
//
// UIX（外部交互会话）协议类型 —— 独立小头，UI 侧(sim 也编)与 IPC 侧共用。
// 不要引入 apps/prts 等设备侧头。字段布局即线上格式，改动要同步：
// c_example/lib/ipc_common.h 与 usb_aio_handler/src/ui_ipc.c。
//
#include <stdint.h>

#define UIX_TITLE_MAX 64   // == UI_WARNING_MAX_TITLE_LENGTH
#define UIX_DESC_MAX 128   // == UI_WARNING_MAX_DESC_LENGTH

typedef enum {
    UIX_PENDING = 0,
    UIX_CONFIRMED = 1,   // 确认框选"是"，或选择框选中一项（见 choice）
    UIX_DENIED = 2,      // 用户选"否"/取消
    UIX_CANCELLED = 3,   // 发起方 SESSION_CANCEL 撤回
    UIX_TIMEOUT = 4,     // timeout_ms 到期无人操作
    UIX_NOT_FOUND = 5,   // session_id 不匹配（会话已被顶掉/不存在）
} uix_state_t;

typedef enum {
    UIX_USB_CHOICE_MTP = 0,
    UIX_USB_CHOICE_EPASS = 1,
    UIX_USB_CHOICE_FIDO = 2,
    UIX_USB_CHOICE_CHARGE_ONLY = 3,
    UIX_USB_CHOICE_COUNT,
} uix_usb_choice_t;

#define UIX_USB_MODE_MASK      ((1u << UIX_USB_CHOICE_COUNT) - 1u)
#define UIX_USB_CURRENT_SHIFT  8
#define UIX_USB_SELECT_MANUAL  (1u << 16)
#define UIX_USB_SELECT_CONNECTED (1u << 17)
#define UIX_USB_SELECT_BLE_FAILED (1u << 18)
#define UIX_USB_SELECT_PLUGINS (1u << 19)
#define UIX_USB_SELECT_PLUGIN_FAILED (1u << 20)

// 外部确认（是/否弹窗）- 请求数据。
typedef struct {
    char title[UIX_TITLE_MAX];
    char desc[UIX_DESC_MAX];
    uint32_t timeout_ms;  // 0 = 不超时（发起方自管）
} ipc_req_uix_confirm_start_data_t;

// 低 4 位为内置模式，8..11 位标记当前内置模式。插件不占 choice 编号。
typedef struct {
    uint32_t func_mask;
    uint32_t timeout_ms;
} ipc_req_uix_usb_select_start_data_t;

// 两个 START 的响应数据。
typedef struct {
    uint32_t session_id;
} ipc_resp_uix_session_start_data_t;

// POLL / CANCEL - 请求数据。
typedef struct {
    uint32_t session_id;
} ipc_req_uix_session_data_t;

// POLL - 响应数据。
typedef struct {
    uint32_t state;   // uix_state_t
    uint32_t choice;  // 仅 USB_SELECT 且 CONFIRMED 时有效（uix_usb_choice_t）
} ipc_resp_uix_session_poll_data_t;
