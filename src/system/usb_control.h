#pragma once

// 发送一条命令，返回由调用方接收回复并关闭的非阻塞 fd，失败返回 -1。
int usb_control_request(const char *command);

// 仅在采样线程等候 status。1 表示已接管，0 表示未接管，-1 表示本次无法确认。
int usb_control_ble_status(void);
