#ifndef SYSTEM_MAINTENANCE_FACTORY_RESET_H
#define SYSTEM_MAINTENANCE_FACTORY_RESET_H

#include <stdbool.h>
#include <stddef.h>

/*
 * 恢复出厂 = 清空 overlay 的可写层 (upper)。
 *
 * 根是 preinit 拼出来的 overlay: 只读的固件 (lower) + 可写的 data 分区
 * (upper)。出厂状态下 upper 是空的, 所以"清空 upper"字面上就等于回到出厂。
 *
 * 但不能在运行中删 upper —— 当前根就是这个 overlay, upper 里躺着正在执行的
 * 二进制和打开的 fd, overlayfs 也明确规定挂载期间不得从底下改动 upper/work。
 * 所以这里只放一个标志文件就重启, 真正的清理由 preinit 在 overlay 挂上之前
 * 做。标志本身写在 upper 里, 会被那次清理一并删掉, 天然自消, 不会重启循环;
 * 清理中途断电最坏是下次开机再清一遍, 幂等。
 */

/* preinit 约定的标志路径 (运行时看是根目录, 落盘在 upper 根) */
#define FACTORY_RESET_MARKER "/.factory_reset"

typedef struct {
    bool capable;
    char reason[128];
} factory_reset_t;

/* /proc/self/mountinfo 里根挂载的 fstype 是不是 overlay。
 * 不是就说明系统没跑在 overlay 上 (老固件、host 预览), 清了也没意义 */
bool factory_reset_root_is_overlay(const char *mountinfo);

void factory_reset_probe(factory_reset_t *state);
bool factory_reset_capable(const factory_reset_t *state);
const char *factory_reset_reason(const factory_reset_t *state);

/* 写下标志。返回 0 表示已落盘, 调用方随后 sync() + reboot() 即可 */
int factory_reset_arm(const factory_reset_t *state, char *error,
                      size_t error_size);

/* 单独暴露供单测换路径; 正常调用走 factory_reset_arm */
int factory_reset_write_marker(const char *path, char *error,
                               size_t error_size);

#endif
