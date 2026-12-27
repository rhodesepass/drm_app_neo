#pragma once
#include <stddef.h>

// 发送一条命令，返回由调用方接收回复并关闭的非阻塞 fd，失败返回 -1。
int usb_control_request(const char *command);

// 非阻塞收取 status（plugin 返回当前插件 id，内置模式返回空串）或 release（plugin=NULL）。
// 1 成功，0 仍需等待，-1 错误。调用方负责关闭 fd。
int usb_control_poll(int fd, char *plugin, size_t capacity);

// 仅在采样线程等候 status。1 表示已接管，0 表示未接管，-1 表示本次无法确认。
int usb_control_ble_status(void);
