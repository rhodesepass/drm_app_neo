//
// ui_backend 设备实现 —— 把手写 UI 的数据/动作 seam 接到真实子系统:
// settings(g_settings) / prts(干员) / apps(应用) / statvfs / 扩列图目录扫描。
// 逻辑搬自原 actions_settings/sysinfo/displayimg/oplist/apps。
//
#include "ui_screens/ui_backend.h"
#include "ui_screens/screens/screen_usbselect.h"
#include "ui_screens/ui_services.h"
#include "ui/ui_theme.h"
#include "ui/radio.h"

#include <lvgl/lvgl.h>   // LV_KEY_*
#include "config.h"
#include "prts/prts.h"
#include "apps/apps.h"
#include "apps/apps_types.h"
#include "apps/extmap.h"
#include "render/mediaplayer.h"
#include "utils/settings.h"
#include "utils/log.h"
#include "utils/misc.h"
#include "icons.h"
#include "utils/bmc.h"
#include "system/boot_info.h"
#include "system/boot_source.h"
#if !EPASS_PLATFORM_F1C && defined(__riscv)
#include <epass_chip.h>
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdatomic.h>
#include <limits.h>
#include <dirent.h>
#include <errno.h>
#include <unistd.h>
#ifndef EPASS_PC_TARGET
#include "system/usb_control.h"
#include <sys/socket.h>
#endif
#ifndef _WIN32
#include <sys/statvfs.h>
#include <sys/utsname.h>
#endif
#if !EPASS_PLATFORM_F1C && !defined(EPASS_PC_TARGET)
#include "utils/cJSON.h"
#include <sys/stat.h>
#include <sys/wait.h>
#include <fcntl.h>
#include "ui_screens/screen_manager.h"
#endif

extern settings_t g_settings;
extern mediaplayer_t g_mediaplayer;

static prts_t *s_prts;
static apps_t *s_apps;

// ================= 扩列图 (原 actions_displayimg.c) =================
typedef struct {
    char *img_path;
    bool is_gif;
} dispimg_file_t;

static struct {
    dispimg_file_t *files;
    int  count;
    int  index;
    char forced[DISPLAYIMG_MAX_PATH_LENGTH]; // IPC 强制显图 (优先于列表)
    bool forced_is_gif;
    bool forced_active;
    unsigned revision;
} s_di;

static int dispimg_type(const char *name) // 0=jpg 1=png 2=bmp 3=gif -1=非法
{
    if (!name) return -1;
    const char *dot = strrchr(name, '.');
    if (!dot || dot == name) return -1;
    char ext[8] = {0};
    dot++;
    for (int i = 0; dot[i] && i < 6; i++)
        ext[i] = (dot[i] >= 'A' && dot[i] <= 'Z') ? (dot[i] + 32) : dot[i];
    if (!strcmp(ext, "jpg") || !strcmp(ext, "jpeg")) return 0;
    if (!strcmp(ext, "png")) return 1;
    if (!strcmp(ext, "bmp")) return 2;
    if (!strcmp(ext, "gif")) return 3;
    return -1;
}

static void dispimg_free(dispimg_file_t *files, int count)
{
    for (int i = 0; i < count; i++) free(files[i].img_path);
    free(files);
}

static void dispimg_scan(void)
{
    DIR *dir = opendir(DISPLAYIMG_PATH);
    if (!dir) {
        log_error("dispimg: open dir %s failed", DISPLAYIMG_PATH);
        return;
    }
    // 扫描期间保留正在显示的列表，读目录或分配内存失败时仍可继续翻页。
    dispimg_file_t *files = NULL;
    int count = 0, capacity = 0;
    for (;;) {
        errno = 0;
        struct dirent *e = readdir(dir);
        if (!e) {
            if (errno) goto failed;
            break;
        }
        int t = dispimg_type(e->d_name);
        if (t < 0) continue;
        char abs[PATH_MAX], path[PATH_MAX + 3];
        if (join_path(abs, sizeof(abs), DISPLAYIMG_PATH, e->d_name) != 0) goto failed;
        errno = 0;
        if (!path_is_file(abs)) {
            // 已删除的条目和坏链接可以跳过，其他 stat 错误不能当成扫描完成。
            if (errno && errno != ENOENT && errno != ENOTDIR && errno != ELOOP) goto failed;
            continue;
        }
        if (count == capacity) {
            if (capacity > INT_MAX / 2) goto failed;
            capacity = capacity ? capacity * 2 : 32;
            if ((size_t)capacity > SIZE_MAX / sizeof(*files)) goto failed;
            dispimg_file_t *next = realloc(files, (size_t)capacity * sizeof(*files));
            if (!next) goto failed;
            files = next;
        }
        set_lvgl_path(path, sizeof(path), abs);
        files[count].img_path = strdup(path);
        if (!files[count].img_path) goto failed;
        files[count++].is_gif = (t == 3);
    }
    if (closedir(dir) != 0) goto discard;
    dispimg_free(s_di.files, s_di.count);
    s_di.files = files;
    s_di.count = count;
    s_di.index = 0;
    s_di.forced_active = false;
    s_di.revision++;
    log_info("dispimg: found %d valid files", count);
    return;

failed:
    closedir(dir);
discard:
    dispimg_free(files, count);
    log_error("dispimg: incomplete scan, keeping previous list");
}

const char *ui_backend_dispimg_size(void)
{
    static char buf[32];
    if (s_di.forced_active) return "外部图片";
    snprintf(buf, sizeof(buf), "%d/%d", s_di.count ? s_di.index + 1 : 0, s_di.count);
    return buf;
}
unsigned ui_backend_dispimg_revision(void) { return s_di.revision; }
bool ui_backend_dispimg_has_warning(void)
{
    return !s_di.forced_active && s_di.count == 0;
}
const char *ui_backend_dispimg_path(void)
{
    if (s_di.forced_active) return s_di.forced;
    if (s_di.count == 0) return "";
    return s_di.files[s_di.index].img_path;
}
bool ui_backend_dispimg_is_gif(void)
{
    if (s_di.forced_active) return s_di.forced_is_gif;
    if (s_di.count == 0) return false;
    return s_di.files[s_di.index].is_gif;
}
void ui_backend_displayimg_key(uint32_t key)
{
    s_di.forced_active = false; // 用户翻页即退出强制图
    if (s_di.count == 0) return;
    if (key == LV_KEY_LEFT) {
        if (--s_di.index < 0) s_di.index = 0;
    } else if (key == LV_KEY_RIGHT) {
        if (++s_di.index >= s_di.count) s_di.index = s_di.count - 1;
    }
}
// 供 ui_services_device 的 ui_displayimg_force_dispimg 调用
void ui_backend_dispimg_force(const char *path)
{
    int t = dispimg_type(path);
    if (t < 0) return;
    set_lvgl_path(s_di.forced, sizeof(s_di.forced), path);
    s_di.forced_is_gif = (t == 3);
    s_di.forced_active = true;
    s_di.revision++;
}
// 供 ui_services_device 的 ui_displayimg_rescan 调用 (IPC 素材刷新联动)。
// screen_displayimg_tick 每帧按 s_di 当前状态 diff 重绘，这里只需重扫目录。
void ui_backend_dispimg_rescan(void)
{
    dispimg_scan();
}

// ================= 生命周期 =================
void ui_backend_init(void *prts, void *apps)
{
    s_prts = (prts_t *)prts;
    s_apps = (apps_t *)apps;
    dispimg_scan();
}

// ================= 通用 =================
const char *ui_backend_version(void) { return APP_VERSION_STRING; }

// ================= 亮度 / 设置 (原 actions_settings.c) =================
int32_t ui_backend_brightness_get(void) { return g_settings.brightness; }
void ui_backend_brightness_set(int32_t v)
{
    settings_lock(&g_settings);
    g_settings.brightness = v;
    settings_unlock(&g_settings);
    settings_update(&g_settings);
}
void ui_backend_brightness_apply(int32_t v)
{
    settings_set_brightness(v);
}

int  ui_backend_sw_mode_get(void)     { return (int)g_settings.switch_mode; }
#if !EPASS_PLATFORM_F1C
/* bootinfo is a snapshot taken at power-on; the BMC write takes effect later. */
static _Atomic int last_boot_mode = -2;

int ui_backend_boot_mode_active(void)
{
#ifdef EPASS_PC_TARGET
    return 1;
#else
    FILE *file = fopen("/proc/device-tree/chosen/srgn,bootinfo", "r");
    if (!file) return -1;
    int mode = 1;
    char line[769];
    while (fgets(line, sizeof(line), file)) {
        line[strcspn(line, "\r\n")] = 0;
        if (!strncmp(line, "verbose=", 8) && line[8] >= '0' && line[8] <= '2' && !line[9])
            mode = line[8] - '0';
    }
    if (ferror(file)) mode = -1;
    fclose(file);
    return mode;
#endif
}

int ui_backend_boot_mode_last_saved(void)
{
#ifndef EPASS_PC_TARGET
    if (last_boot_mode == -2) {
        int mode = -1;
        FILE *file = fopen("/run/epass-menu-boot-mode", "r");
        if (file) {
            int c = fgetc(file);
            if (c >= '0' && c <= '2' && fgetc(file) == EOF && !ferror(file))
                mode = c - '0';
            fclose(file);
        }
        int unread = -2;
        atomic_compare_exchange_strong(&last_boot_mode, &unread, mode);
    }
#endif
    return last_boot_mode;
}

bool ui_backend_boot_mode_save(int mode)
{
    if (mode < 0 || mode > 2) return false;
#ifndef EPASS_PC_TARGET
    FILE *control = fopen(EPASS_BMC_SYSFS "/bmc_control", "w");
    if (!control) return false;
    bool sent = fprintf(control, "bootinfo-set verbose=%d", mode) > 0;
    if (fclose(control) || !sent) return false;

    /* The menu can restart when a standalone app exits. Keep its receipt for this boot. */
    FILE *receipt = fopen("/run/epass-menu-boot-mode", "w");
    if (receipt) {
        bool written = fputc('0' + mode, receipt) != EOF;
        if (fclose(receipt) || !written) unlink("/run/epass-menu-boot-mode");
    }
#endif
    last_boot_mode = mode;
    return true;
}
#endif

void ui_backend_sw_mode_set(int v)
{
    settings_lock(&g_settings);
    g_settings.switch_mode = (sw_mode_t)v;
    settings_unlock(&g_settings);
    settings_update(&g_settings);
}
int  ui_backend_sw_interval_get(void) { return (int)g_settings.switch_interval; }
void ui_backend_sw_interval_set(int v)
{
    settings_lock(&g_settings);
    g_settings.switch_interval = (sw_interval_t)v;
    settings_unlock(&g_settings);
    settings_update(&g_settings);
}
static ui_usb_menu_t usb_menu_state;
#ifndef EPASS_PC_TARGET
static int usb_menu_fd = -1;
static uint32_t usb_menu_started;
#endif

ui_usb_menu_t ui_backend_usb_menu_open(void)
{
    if (usb_menu_state == UI_USB_MENU_PENDING) return usb_menu_state;
#ifdef EPASS_PC_TARGET
    usb_menu_state = UI_USB_MENU_FAILED;
#else
    usb_menu_fd = usb_control_request("menu");
    if (usb_menu_fd >= 0) {
        usb_menu_started = lv_tick_get();
        usb_menu_state = UI_USB_MENU_PENDING;
    } else {
        usb_menu_state = UI_USB_MENU_FAILED;
    }
#endif
    return usb_menu_state;
}

ui_usb_menu_t ui_backend_usb_menu_poll(void)
{
#ifndef EPASS_PC_TARGET
    if (usb_menu_state == UI_USB_MENU_PENDING) {
        char reply[64];
        ssize_t n = recv(usb_menu_fd, reply, sizeof(reply), 0);
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) &&
            lv_tick_elaps(usb_menu_started) < 15000)
            return usb_menu_state;
        usb_menu_state = n >= 2 && memcmp(reply, "OK", 2) == 0 ?
                         UI_USB_MENU_OK : UI_USB_MENU_FAILED;
        close(usb_menu_fd);
        usb_menu_fd = -1;
    }
#endif
    return usb_menu_state;
}
int  ui_backend_usb_mode_get(void)    { return (int)g_settings.usb_mode; }
void ui_backend_usb_mode_set(int v)
{
    settings_lock(&g_settings);
    g_settings.usb_mode = (usb_mode_t)v;
    settings_unlock(&g_settings);
    settings_update(&g_settings);
}

bool ui_backend_lowbat_trip_get(void) { return g_settings.ctrl_word.lowbat_trip; }
void ui_backend_lowbat_trip_set(bool v)
{
    settings_lock(&g_settings);
    g_settings.ctrl_word.lowbat_trip = v;
    settings_unlock(&g_settings);
    settings_update(&g_settings);
}
bool ui_backend_no_intro_get(void) { return g_settings.ctrl_word.no_intro_block; }
void ui_backend_no_intro_set(bool v)
{
    settings_lock(&g_settings);
    g_settings.ctrl_word.no_intro_block = v;
    settings_unlock(&g_settings);
    settings_update(&g_settings);
}
bool ui_backend_no_overlay_get(void) { return g_settings.ctrl_word.no_overlay_block; }
void ui_backend_no_overlay_set(bool v)
{
    settings_lock(&g_settings);
    g_settings.ctrl_word.no_overlay_block = v;
    settings_unlock(&g_settings);
    settings_update(&g_settings);
}

int  ui_backend_theme_get(void) { return g_settings.theme_id; }
void ui_backend_theme_set(int id)
{
    settings_lock(&g_settings);
    g_settings.theme_id = (uint8_t)id;
    settings_unlock(&g_settings);
    settings_update(&g_settings);
}

// ================= 存储 / sysinfo (原 actions_sysinfo.c) =================
static void fmt_size(uint64_t bytes, char *buf, size_t sz)
{
    double v = (double)bytes;
    const char *u;
    if (v >= 1024.0 * 1024 * 1024 * 1024) { v /= 1024.0 * 1024 * 1024 * 1024; u = " TiB"; }
    else if (v >= 1024.0 * 1024 * 1024)   { v /= 1024.0 * 1024 * 1024;        u = " GiB"; }
    else                                  { v /= 1024.0 * 1024;               u = " MiB"; }
    if (v >= 100)      snprintf(buf, sz, "%.0f%s", v, u);
    else if (v >= 10)  snprintf(buf, sz, "%.1f%s", v, u);
    else               snprintf(buf, sz, "%.2f%s", v, u);
}

bool ui_backend_has_data_card(void)
{
    return access("/sys/block/mmcblk0", F_OK) == 0;
}

static void read_storage(char *out, size_t size, bool sd)
{
    const char *mountpoint = sd ? SD_MOUNT_POINT : NAND_MOUNT_POINT;
    if (sd && !is_sd_mounted()) {
        snprintf(out, size, "%s", ui_backend_has_data_card() ? "未挂载" : "未插卡");
        return;
    }
    uint64_t total, avail;
#ifdef _WIN32
    total = fs_total_bytes(mountpoint);
    avail = fs_avail_bytes(mountpoint);
#else
    struct statvfs fs;
    if (statvfs(mountpoint, &fs) < 0 || (sd && !is_sd_mounted())) {
        snprintf(out, size, "读取失败");
        return;
    }
    total = (uint64_t)fs.f_blocks * fs.f_frsize;
    avail = (uint64_t)fs.f_bavail * fs.f_frsize;
#endif
    if (total == 0 || avail > total) {
        snprintf(out, size, "读取失败");
        return;
    }
    char used[20], capacity[20];
    fmt_size(total - avail, used, sizeof(used));
    fmt_size(total, capacity, sizeof(capacity));
    snprintf(out, size, "%s / %s", used, capacity);
}

static const uint32_t crc_table[256] = {
    0x00000000L,0x77073096L,0xee0e612cL,0x990951baL,0x076dc419L,0x706af48fL,0xe963a535L,0x9e6495a3L,
    0x0edb8832L,0x79dcb8a4L,0xe0d5e91eL,0x97d2d988L,0x09b64c2bL,0x7eb17cbdL,0xe7b82d07L,0x90bf1d91L,
    0x1db71064L,0x6ab020f2L,0xf3b97148L,0x84be41deL,0x1adad47dL,0x6ddde4ebL,0xf4d4b551L,0x83d385c7L,
    0x136c9856L,0x646ba8c0L,0xfd62f97aL,0x8a65c9ecL,0x14015c4fL,0x63066cd9L,0xfa0f3d63L,0x8d080df5L,
    0x3b6e20c8L,0x4c69105eL,0xd56041e4L,0xa2677172L,0x3c03e4d1L,0x4b04d447L,0xd20d85fdL,0xa50ab56bL,
    0x35b5a8faL,0x42b2986cL,0xdbbbc9d6L,0xacbcf940L,0x32d86ce3L,0x45df5c75L,0xdcd60dcfL,0xabd13d59L,
    0x26d930acL,0x51de003aL,0xc8d75180L,0xbfd06116L,0x21b4f4b5L,0x56b3c423L,0xcfba9599L,0xb8bda50fL,
    0x2802b89eL,0x5f058808L,0xc60cd9b2L,0xb10be924L,0x2f6f7c87L,0x58684c11L,0xc1611dabL,0xb6662d3dL,
    0x76dc4190L,0x01db7106L,0x98d220bcL,0xefd5102aL,0x71b18589L,0x06b6b51fL,0x9fbfe4a5L,0xe8b8d433L,
    0x7807c9a2L,0x0f00f934L,0x9609a88eL,0xe10e9818L,0x7f6a0dbbL,0x086d3d2dL,0x91646c97L,0xe6635c01L,
    0x6b6b51f4L,0x1c6c6162L,0x856530d8L,0xf262004eL,0x6c0695edL,0x1b01a57bL,0x8208f4c1L,0xf50fc457L,
    0x65b0d9c6L,0x12b7e950L,0x8bbeb8eaL,0xfcb9887cL,0x62dd1ddfL,0x15da2d49L,0x8cd37cf3L,0xfbd44c65L,
    0x4db26158L,0x3ab551ceL,0xa3bc0074L,0xd4bb30e2L,0x4adfa541L,0x3dd895d7L,0xa4d1c46dL,0xd3d6f4fbL,
    0x4369e96aL,0x346ed9fcL,0xad678846L,0xda60b8d0L,0x44042d73L,0x33031de5L,0xaa0a4c5fL,0xdd0d7cc9L,
    0x5005713cL,0x270241aaL,0xbe0b1010L,0xc90c2086L,0x5768b525L,0x206f85b3L,0xb966d409L,0xce61e49fL,
    0x5edef90eL,0x29d9c998L,0xb0d09822L,0xc7d7a8b4L,0x59b33d17L,0x2eb40d81L,0xb7bd5c3bL,0xc0ba6cadL,
    0xedb88320L,0x9abfb3b6L,0x03b6e20cL,0x74b1d29aL,0xead54739L,0x9dd277afL,0x04db2615L,0x73dc1683L,
    0xe3630b12L,0x94643b84L,0x0d6d6a3eL,0x7a6a5aa8L,0xe40ecf0bL,0x9309ff9dL,0x0a00ae27L,0x7d079eb1L,
    0xf00f9344L,0x8708a3d2L,0x1e01f268L,0x6906c2feL,0xf762575dL,0x806567cbL,0x196c3671L,0x6e6b06e7L,
    0xfed41b76L,0x89d32be0L,0x10da7a5aL,0x67dd4accL,0xf9b9df6fL,0x8ebeeff9L,0x17b7be43L,0x60b08ed5L,
    0xd6d6a3e8L,0xa1d1937eL,0x38d8c2c4L,0x4fdff252L,0xd1bb67f1L,0xa6bc5767L,0x3fb506ddL,0x48b2364bL,
    0xd80d2bdaL,0xaf0a1b4cL,0x36034af6L,0x41047a60L,0xdf60efc3L,0xa867df55L,0x316e8eefL,0x4669be79L,
    0xcb61b38cL,0xbc66831aL,0x256fd2a0L,0x5268e236L,0xcc0c7795L,0xbb0b4703L,0x220216b9L,0x5505262fL,
    0xc5ba3bbeL,0xb2bd0b28L,0x2bb45a92L,0x5cb36a04L,0xc2d7ffa7L,0xb5d0cf31L,0x2cd99e8bL,0x5bdeae1dL,
    0x9b64c2b0L,0xec63f226L,0x756aa39cL,0x026d930aL,0x9c0906a9L,0xeb0e363fL,0x72076785L,0x05005713L,
    0x95bf4a82L,0xe2b87a14L,0x7bb12baeL,0x0cb61b38L,0x92d28e9bL,0xe5d5be0dL,0x7cdcefb7L,0x0bdbdf21L,
    0x86d3d2d4L,0xf1d4e242L,0x68ddb3f8L,0x1fda836eL,0x81be16cdL,0xf6b9265bL,0x6fb077e1L,0x18b74777L,
    0x88085ae6L,0xff0f6a70L,0x66063bcaL,0x11010b5cL,0x8f659effL,0xf862ae69L,0x616bffd3L,0x166ccf45L,
    0xa00ae278L,0xd70dd2eeL,0x4e048354L,0x3903b3c2L,0xa7672661L,0xd06016f7L,0x4969474dL,0x3e6e77dbL,
    0xaed16a4aL,0xd9d65adcL,0x40df0b66L,0x37d83bf0L,0xa9bcae53L,0xdebb9ec5L,0x47b2cf7fL,0x30b5ffe9L,
    0xbdbdf21cL,0xcabac28aL,0x53b39330L,0x24b4a3a6L,0xbad03605L,0xcdd70693L,0x54de5729L,0x23d967bfL,
    0xb3667a2eL,0xc4614ab8L,0x5d681b02L,0x2a6f2b94L,0xb40bbe37L,0xc30c8ea1L,0x5a05df1bL,0x2d02ef8dL
};
static bool crc32_file(const char *path, uint32_t *out)
{
    FILE *fp = fopen(path, "rb");
    if (!fp) return false;
    unsigned char buf[4096];
    size_t n;
    uint32_t crc = 0xffffffffUL;
    while ((n = fread(buf, 1, sizeof(buf), fp)) > 0)
        for (size_t i = 0; i < n; i++) crc = crc_table[(crc ^ buf[i]) & 0xff] ^ (crc >> 8);
    bool ok = !ferror(fp);
    fclose(fp);
    if (ok) *out = crc ^ 0xffffffffUL;
    return ok;
}

static void read_memory(char *out, size_t size)
{
    FILE *fp = fopen("/proc/meminfo", "r");
    if (!fp) return;
    long total = -1, available = -1, free_kib = -1;
    char line[128];
    while (fgets(line, sizeof(line), fp)) {
        if (sscanf(line, "MemTotal: %ld", &total) == 1) continue;
        if (sscanf(line, "MemFree: %ld", &free_kib) == 1) continue;
        if (sscanf(line, "MemAvailable: %ld", &available) == 1) break;
    }
    fclose(fp);
    if (total >= 0 && available >= 0 && free_kib >= 0)
        snprintf(out, size, "总 %ld · 可用 %ld · 空闲 %ld MiB",
                 total / 1024, available / 1024, free_kib / 1024);
}

static const char *boot_label(boot_source_t source)
{
    switch (source) {
    case BOOT_SOURCE_NAND: return "NAND";
    case BOOT_SOURCE_SD: return "SD 卡";
    default: return "未知";
    }
}

static void read_os(char *out, size_t size)
{
    FILE *fp = fopen("/etc/os-release", "r");
    if (!fp) return;
    char line[256];
    while (fgets(line, sizeof(line), fp)) {
        if (strncmp(line, "PRETTY_NAME=", 12) != 0) continue;
        char *value = line + 12;
        if (*value == '"' || *value == '\'') value++;
        value[strcspn(value, "\r\n\"'")] = '\0';
        if (*value) safe_strcpy(out, size, value);
        break;
    }
    fclose(fp);
}

static void read_kernel(char *out, size_t size)
{
#ifndef _WIN32
    struct utsname name;
    if (uname(&name) == 0 && name.release[0])
        safe_strcpy(out, size, name.release);
#else
    (void)out;
    (void)size;
#endif
}

void ui_backend_device_read(ui_device_info_t *info)
{
    const size_t size = sizeof(info->value[0]);
    static char crc_text[16];
    char raw[80];
    for (int i = 0; i < UI_DEVICE_FIELD_COUNT; ++i)
        safe_strcpy(info->value[i], size, "读取失败");
    read_storage(info->storage[0], sizeof(info->storage[0]), false);
    read_storage(info->storage[1], sizeof(info->storage[1]), true);
    if (bmc_read_attribute("bmc_version", raw, sizeof(raw)) == 0)
        safe_strcpy(info->value[UI_DEVICE_BMC], size, raw);
    if (bmc_read_attribute("status", raw, sizeof(raw)) == 0) {
        const char *power = raw;
        if (strcmp(raw, "Discharging") == 0) power = "电池供电";
        else if (strcmp(raw, "Charging") == 0) power = "充电中";
        else if (strcmp(raw, "Full") == 0) power = "已充满";
        else if (strcmp(raw, "Not charging") == 0) power = "外部供电";
        else if (strcmp(raw, "Unknown") == 0) power = "状态未知";
        safe_strcpy(info->value[UI_DEVICE_POWER], size, power);
    }
    int value;
    if (bmc_read_attribute("voltage_now", raw, sizeof(raw)) == 0 &&
        sscanf(raw, "%d", &value) == 1 && value >= 0 && value <= 20000000)
        snprintf(info->value[UI_DEVICE_VOLTAGE], size, "%d.%03d V",
                 value / 1000000, value / 1000 % 1000);
    if (bmc_read_attribute("capacity", raw, sizeof(raw)) == 0 &&
        sscanf(raw, "%d", &value) == 1 && value >= 0 && value <= 100)
        snprintf(info->value[UI_DEVICE_CHARGE], size, "%d%%", value);
#if !EPASS_PLATFORM_F1C
    char *runtime = info->value[UI_DEVICE_RUNTIME];
    safe_strcpy(runtime, size, "—");
    if (bmc_read_attribute("time_to_empty_now", raw, sizeof(raw)) == 0 &&
        sscanf(raw, "%d", &value) == 1 && value >= 0 && value <= 86400) {
        int minutes = (value + 59) / 60;
        if (minutes >= 60)
            snprintf(runtime, size, "约 %d 小时 %02d 分", minutes / 60, minutes % 60);
        else
            snprintf(runtime, size, "约 %d 分钟", minutes);
    }
#endif
    if (!crc_text[0]) {
        uint32_t crc;
        if (crc32_file("/proc/self/exe", &crc))
            snprintf(crc_text, sizeof(crc_text), "%08X", crc);
    }
    if (crc_text[0]) safe_strcpy(info->value[UI_DEVICE_CRC], size, crc_text);
    safe_strcpy(info->value[UI_DEVICE_VERSION], size, APP_VERSION_STRING);
    safe_strcpy(info->value[UI_DEVICE_BUILD], size, COMPILE_TIME);
    read_memory(info->value[UI_DEVICE_MEMORY], size);
    read_os(info->value[UI_DEVICE_OS], size);
    read_kernel(info->value[UI_DEVICE_KERNEL], size);
#if !EPASS_PLATFORM_F1C && defined(__riscv)
    epass_read_chip(info->value[UI_DEVICE_CHIP], size);
    FILE *signature = fopen("/proc/device-tree/chosen/srgn,touch-signature", "rb");
    if (signature) {
        size_t n = fread(raw, 1, sizeof(raw), signature);
        fclose(signature);
        if (n == 33 && raw[32] == '\0' && strspn(raw, "0123456789abcdef") == 32) {
            snprintf(info->value[UI_DEVICE_TOUCH_CHIP], size, "%.8s", raw);
            safe_strcpy(info->value[UI_DEVICE_TOUCH_UID], size, raw + 8);
        }
    }
#endif
    {
        boot_info_t boot;
        boot_info_load(&boot);
        safe_strcpy(info->value[UI_DEVICE_MODEL], size, boot.model[0] ? boot.model : "未知");
        safe_strcpy(info->value[UI_DEVICE_BOOT], size,
                    boot_label(boot_source_from_cmdline(boot.cmdline)));
    }
}

// ================= 干员列表 (原 actions_oplist.c) =================
int ui_backend_oplist_count(void)
{
    if (!s_prts) return 0;
    if (pthread_mutex_trylock(&s_prts->catalog_lock)) return -1;
    int count = s_prts->operator_count;
    pthread_mutex_unlock(&s_prts->catalog_lock);
    return count;
}
static const char *disp_type_badge(display_type_t t)
{
    switch (t) {
        case DISPLAY_360_640:  return "360×640";
        case DISPLAY_480_854:  return "480×854";
        case DISPLAY_720_1280: return "720×1280";
        default:               return NULL;
    }
}
bool ui_backend_oplist_get(int idx, ui_op_entry_t *out)
{
    if (!s_prts || idx < 0 || pthread_mutex_trylock(&s_prts->catalog_lock)) return false;
    if (idx >= s_prts->operator_count) {
        pthread_mutex_unlock(&s_prts->catalog_lock);
        return false;
    }
    prts_operator_entry_t *op = s_prts->operators[idx];
    snprintf(out->name, sizeof(out->name), "%s", op->operator_name);
    snprintf(out->desc, sizeof(out->desc), "%s", op->description);
    snprintf(out->logo_path, sizeof(out->logo_path), "%s", op->icon_path);
    out->sd        = (op->source != PRTS_SOURCE_NAND);
    out->res       = disp_type_badge(op->disp_type);
    out->uuid      = op->uuid;
    out->deletable = false;
#if !EPASS_PLATFORM_F1C && !defined(EPASS_PC_TARGET)
    out->deletable = op->dir_name[0] != 0;
#endif
    pthread_mutex_unlock(&s_prts->catalog_lock);
    return true;
}
int ui_backend_oplist_current(void)
{
    if (!s_prts || atomic_load(&s_prts->suspended) ||
        pthread_mutex_trylock(&s_prts->catalog_lock))
        return -1;
    int index = s_prts->operator_index;
    int playing = -1;
    if (index >= 0 && index < s_prts->operator_count) {
        const prts_operator_entry_t *op = s_prts->operators[index];
        pthread_rwlock_rdlock(&g_mediaplayer.thread.rwlock);
        if (mediaplayer_get_status(&g_mediaplayer) == MP_STATUS_PLAYING &&
            (!strcmp(g_mediaplayer.input_path, op->loop_video.path) ||
             (op->intro_video.enabled && !strcmp(g_mediaplayer.input_path, op->intro_video.path))))
            playing = index;
        pthread_rwlock_unlock(&g_mediaplayer.thread.rwlock);
    }
    pthread_mutex_unlock(&s_prts->catalog_lock);
    return playing;
}
void ui_backend_oplist_select(int idx)
{
    if (s_prts) prts_request_set_operator(s_prts, idx);
}
void ui_backend_oplist_refresh(void)
{
    if (s_prts) prts_request_reload_assets(s_prts);
}
void ui_backend_playback_hold(void)
{
    if (s_prts) prts_hold_playback(s_prts);
}
void ui_backend_playback_resume(void)
{
    if (s_prts) prts_resume_playback(s_prts);
}
bool ui_backend_catalog_move(bool applications, int from, int to, const uuid_t *uuid, bool sd)
{
    if (applications) return s_apps && apps_move(s_apps, from, to, uuid);
    return s_prts && prts_move_operator(s_prts, from, to, uuid, sd);
}
void ui_backend_catalog_save_order(bool applications)
{
    if (!applications) {
        if (s_prts) prts_order_save(s_prts);
    } else if (s_apps && !apps_order_save(s_apps)) {
        ui_warning_custom("应用顺序保存失败", "请检查系统盘。", UI_ICON_TRIANGLE_EXCLAMATION, UI_COLOR_WARNING);
    }
}

// ================= 应用列表 (原 actions_apps.c) =================
int ui_backend_usb_plugins(usb_plugin_t *out, int capacity)
{
    return apps_usb_plugins(s_apps, out, capacity);
}

int ui_backend_usb_launch(const usb_plugin_t *plugin)
{
    return apps_launch_usb_plugin(s_apps, plugin);
}

bool ui_backend_usb_flight_mode(void)
{
#ifdef EPASS_RADIO
    return radio_flight() == 1;
#else
    return false;
#endif
}

int ui_backend_applist_count(void)
{
    int count = s_apps ? s_apps->app_count : 0;
    while (count && s_apps->apps[count - 1].usb_mode.hide_from_apps) --count;
    return count;
}

void ui_backend_reload_applist(void)
{
    if (!s_apps) return;
    apps_reload(s_apps);
    screen_usbselect_reload();
}
bool ui_backend_applist_get(int idx, ui_app_entry_t *out)
{
    if (idx < 0 || idx >= ui_backend_applist_count()) return false;
    app_entry_t *a = &s_apps->apps[idx];
    out->name      = a->app_name;
    out->desc      = a->description;
    out->logo_path = a->icon_path;
    out->sd        = (a->source != APP_SOURCE_NAND);
    out->version   = a->app_version[0] ? a->app_version : "未知";
    out->kind      = a->type == APP_TYPE_BACKGROUND ? "后台应用" :
                     a->type == APP_TYPE_FOREGROUND_EXTENSION_ONLY ? "文件查看器" : "前台应用";
    out->state = a->type == APP_TYPE_BACKGROUND && a->pid > 0 ? UI_APP_BG : UI_APP_STOPPED;
    out->autostart = UI_APP_AUTOSTART_UNAVAILABLE;
#ifndef _WIN32
    if (a->type == APP_TYPE_BACKGROUND && s_apps->autostart.loaded)
        out->autostart = apps_autostart_enabled(s_apps, &a->uuid) ? UI_APP_AUTOSTART_ON : UI_APP_AUTOSTART_OFF;
#endif
    out->extension_only = (a->type == APP_TYPE_FOREGROUND_EXTENSION_ONLY);
    out->uuid = a->uuid;
    out->deletable = false;
#if !EPASS_PLATFORM_F1C && !defined(EPASS_PC_TARGET)
    out->deletable = (a->manual_install || a->package_id[0]) && out->state != UI_APP_BG;
#endif
    return true;
}

bool ui_backend_applist_set_autostart(int idx, const uuid_t *uuid, bool enabled)
{
    if (idx < 0 || idx >= ui_backend_applist_count()) return false;
    const app_entry_t *app = &s_apps->apps[idx];
    return app->type == APP_TYPE_BACKGROUND && uuid_compare(uuid, &app->uuid) &&
           apps_autostart_set(s_apps, uuid, enabled);
}

#if !EPASS_PLATFORM_F1C && !defined(EPASS_PC_TARGET)
static struct {
    bool applications;
    pid_t child;
    char job[33];
    uint32_t started;
    lv_timer_t *timer;
} deletion;

static bool manual_app_dir(const app_entry_t *app)
{
    const char *root = app->source == APP_SOURCE_SD ? APPS_DIR_SD : APPS_DIR;
    size_t len = strlen(root);
    if (strncmp(app->app_dir, root, len)) return false;
    const char *name = app->app_dir + len;
    struct stat st;
    return *name && *name != '.' && !strchr(name, '/') &&
           !lstat(app->app_dir, &st) && S_ISDIR(st.st_mode);
}

static void poll_deletion(lv_timer_t *timer)
{
    bool ok = false;
    if (deletion.child > 0) {
        int status;
        pid_t got = waitpid(deletion.child, &status, WNOHANG);
        if (!got || (got < 0 && errno == EINTR)) return;
        deletion.child = 0;
        ok = got > 0 && WIFEXITED(status) && !WEXITSTATUS(status);
        if (ok && *deletion.job) return;
    } else {
        char path[160];
        snprintf(path, sizeof(path), "/overlay/persist/packages/jobs/%s/status.json", deletion.job);
        size_t len;
        char *data = read_file_all(path, &len);
        cJSON *reply = data ? cJSON_Parse(data) : NULL;
        free(data);
        const cJSON *error = cJSON_GetObjectItem(reply, "error");
        bool done = cJSON_IsFalse(cJSON_GetObjectItem(reply, "pending")) && cJSON_IsNumber(error);
        ok = done && error->valueint == 0;
        cJSON_Delete(reply);
        if (!done && lv_tick_elaps(deletion.started) < 120000) return;
    }
    lv_timer_delete(timer);
    deletion.timer = NULL;
    if (ok && deletion.applications && !*deletion.job) {
        ui_backend_reload_applist();
        screens_rebuild(SCREEN_APPLIST);
    } else if (!ok) {
        ui_warning_custom("删除失败", "请检查存储设备和条目状态。", UI_ICON_TRIANGLE_EXCLAMATION, UI_COLOR_WARNING);
    }
}
#endif

bool ui_backend_catalog_delete(bool applications, int index, const uuid_t *uuid, bool sd)
{
#if !EPASS_PLATFORM_F1C && !defined(EPASS_PC_TARGET)
    if (deletion.timer || index < 0) return false;
    const char *store = sd ? "sd" : "nand";
    const char *manual = NULL, *id = NULL;
    char request[2048], job[33] = "";
    if (applications) {
        if (!s_apps || index >= s_apps->app_count) return false;
        const app_entry_t *app = &s_apps->apps[index];
        if (!uuid_compare(uuid, &app->uuid) || sd != (app->source == APP_SOURCE_SD) ||
            (app->type == APP_TYPE_BACKGROUND && atomic_load(&app->pid) > 0)) return false;
        if (*app->package_id) {
            char random[40];
            FILE *file = fopen("/proc/sys/kernel/random/uuid", "r");
            if (!file) return false;
            bool read = fgets(random, sizeof(random), file) != NULL;
            fclose(file);
            if (!read) return false;
            unsigned n = 0;
            for (int i = 0; random[i] && n < 32; ++i)
                if (random[i] != '-') job[n++] = random[i];
            if (n != 32) return false;
            id = app->package_id;
        } else if (app->manual_install && manual_app_dir(app)) {
            manual = app->app_dir;
        } else return false;
    } else {
        char dir[sizeof(s_prts->operators[0]->dir_name)] = "";
        if (!s_prts || pthread_mutex_trylock(&s_prts->catalog_lock)) return false;
        if (index < s_prts->operator_count) {
            const prts_operator_entry_t *op = s_prts->operators[index];
            if (uuid_compare(uuid, &op->uuid) && sd == (op->source == PRTS_SOURCE_SD))
                strcpy(dir, op->dir_name);
        }
        pthread_mutex_unlock(&s_prts->catalog_lock);
        if (!*dir) return false;
        char uuid_text[37];
        uuid_format(uuid, uuid_text);
        cJSON *json = cJSON_CreateObject();
        bool ok = cJSON_AddStringToObject(json, "action", "delete") &&
                  cJSON_AddStringToObject(json, "storage", store) &&
                  cJSON_AddStringToObject(json, "dirName", dir) &&
                  cJSON_AddStringToObject(json, "uuid", uuid_text) &&
                  cJSON_PrintPreallocated(json, request, sizeof(request), false);
        cJSON_Delete(json);
        if (!ok) return false;
    }
    lv_timer_t *timer = lv_timer_create(poll_deletion, 300, NULL);
    if (!timer) return false;
    pid_t child = fork();
    if (!child) {
        int null = open("/dev/null", O_WRONLY);
        if (null >= 0) {
            dup2(null, STDOUT_FILENO);
            if (null > STDOUT_FILENO) close(null);
        }
        if (id)
            execl("/rom/usr/bin/epass-packages", "epass-packages", "local", job, store, "remove", id, (char *)NULL);
        else if (manual)
            execl("/bin/sh", "sh", "-c",
                  "/bin/rm -rf -- \"$1\" && exec /rom/usr/bin/epass-packages refresh",
                  "remove-app", manual, (char *)NULL);
        else
            execl("/usr/bin/epass-operators", "epass-operators", "manage", request, (char *)NULL);
        _exit(1);
    }
    if (child < 0) {
        lv_timer_delete(timer);
        return false;
    }
    deletion.applications = applications;
    deletion.child = child;
    strcpy(deletion.job, job);
    deletion.started = lv_tick_get();
    deletion.timer = timer;
    return true;
#else
    (void)applications; (void)index; (void)uuid; (void)sd;
    return false;
#endif
}
bool ui_backend_applist_select(int idx)
{
    if (idx < 0 || idx >= ui_backend_applist_count()) return false;
    app_entry_t *a = &s_apps->apps[idx];
    switch (a->type) {
        case APP_TYPE_FOREGROUND_EXTENSION_ONLY:
            ui_warning(UI_WARNING_APP_NO_DIRECT_START);
            return false;
        case APP_TYPE_FOREGROUND:
            if (apps_try_launch_by_index(s_apps, idx) == 0) return true;
            break;
        case APP_TYPE_BACKGROUND:
            if (apps_toggle_bg_app_by_index(s_apps, idx) == 0) return true;
            break;
        default:
            log_error("applist_select: unknown app type %d", a->type);
            break;
    }
    ui_warning_custom("应用操作失败", "请检查应用文件和存储设备。", UI_ICON_TRIANGLE_EXCLAMATION, UI_COLOR_WARNING);
    return false;
}

// ================= 日志查看 =================
bool ui_backend_log_viewer_available(void)
{
    if (!s_apps) return false;
    app_entry_t *app = NULL;
    return apps_extmap_get(&s_apps->extmap, ".log", &app) == 0 && app != NULL;
}

void ui_backend_open_log(const char *abs_path)
{
    if (!s_apps || !abs_path) return;
    const char *base = path_basename(abs_path);
    if (!base || base == abs_path) { log_error("open_log: not an absolute path: %s", abs_path); return; }

    char dir[128];
    size_t dirlen = (size_t)(base - abs_path) - 1;   // 去掉分隔符本身
    if (dirlen == 0) dirlen = 1;                     // "/x.log" -> "/"
    if (dirlen >= sizeof(dir)) { log_error("open_log: path too long: %s", abs_path); return; }
    memcpy(dir, abs_path, dirlen);
    dir[dirlen] = '\0';

    if (apps_try_launch_by_file(s_apps, dir, base) != 0)
        log_error("open_log: failed to launch viewer for %s", abs_path);
}
