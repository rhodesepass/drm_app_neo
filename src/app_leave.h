#pragma once
#include <signal.h>

// 渐黑结束后先拆 video 再拆 overlay，然后带退出码离开。
// g_planes_down 之后 release 保持平面关闭。
void app_leave(int held_dim, int exitcode);

extern volatile sig_atomic_t g_leave_committed;
extern volatile sig_atomic_t g_planes_down;
