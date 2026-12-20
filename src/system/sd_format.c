#define _GNU_SOURCE

#include "sd_format.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/fs.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define SD_DEVICE "/dev/mmcblk0"
#define SD_PARTITION_FULL "/dev/mmcblk0p1"
#define SD_PARTITION_DATA "/dev/mmcblk0p4"
#define SD_MOUNTPOINT "/sd"
/* 里面是本进程 pid。sd-hotplug 用它判断格式化是否还活着。 */
#define SD_FORMAT_GUARD "/var/run/sd-formatting"
#define SD_MOUNT_LOCK "/var/run/sdmount.lock"

static int sd_lock_fd = -1;

enum {
    CHILD_NONE = 0,
    CHILD_FDISK,
    CHILD_MKFS_FAT,
    CHILD_REFRESH
};

/* 整卡单一 FAT32 (LBA) 分区，起始扇区 2048（1 MiB），结束用默认值（卡末尾）。
 * 必须带 fdisk -u：busybox 默认按柱面读入，2048 会变成第 2048 柱面，
 * 分区从十几 GB 处才开始，电脑会报无法识别的存储卡。 */
static const char FDISK_SCRIPT[] =
    "o\n"
    "n\np\n1\n2048\n\n"
    "t\nc\n"
    "w\n";

static void set_error(sd_format_t *format, const char *text, ...)
{
    va_list arguments;
    if (format == NULL) return;
    format->phase = SD_FORMAT_FAILED;
    format->capable = false;
    va_start(arguments, text);
    (void)vsnprintf(format->error, sizeof(format->error), text, arguments);
    va_end(arguments);
}

static int hotplug_guard_acquire(void)
{
    char text[32];
    int fd;
    int length;
    ssize_t written;
    fd = open(SD_FORMAT_GUARD, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) return -1;
    length = snprintf(text, sizeof(text), "%ld\n", (long)getpid());
    if (length < 0 || (size_t)length >= sizeof(text)) {
        close(fd);
        (void)unlink(SD_FORMAT_GUARD);
        errno = EOVERFLOW;
        return -1;
    }
    written = write(fd, text, (size_t)length);
    if (written != length || fsync(fd) != 0) {
        int saved = errno;
        close(fd);
        (void)unlink(SD_FORMAT_GUARD);
        errno = saved;
        return -1;
    }
    close(fd);
    return 0;
}

void sd_format_release_hotplug(void)
{
    if (sd_lock_fd < 0) return;
    (void)unlink(SD_FORMAT_GUARD);
    close(sd_lock_fd);
    sd_lock_fd = -1;
}

static int64_t monotonic_ms(void)
{
    struct timespec value;
    if (clock_gettime(CLOCK_MONOTONIC, &value) != 0) return 0;
    return (int64_t)value.tv_sec * 1000 + value.tv_nsec / 1000000;
}

void sd_format_init(sd_format_t *format)
{
    if (format != NULL) {
        memset(format, 0, sizeof(*format));
        format->phase = SD_FORMAT_IDLE;
        format->child_pid = -1;
        format->child_stderr = -1;
        (void)snprintf(format->error, sizeof(format->error), "尚未执行预检");
    }
}

const char *sd_format_fdisk_script(void)
{
    return FDISK_SCRIPT;
}

sd_format_mode_t sd_format_mode(const sd_format_t *format)
{
    return format == NULL ? SD_FORMAT_MODE_UNKNOWN : format->mode;
}

static int copy_path(const char *source, char *destination, size_t capacity)
{
    int written = snprintf(destination, capacity, "%s", source);
    if (written < 0 || (size_t)written >= capacity) {
        errno = ENAMETOOLONG;
        return -1;
    }
    return 0;
}

int sd_format_find_tool(const char *name, const char *path_environment,
                        char *resolved, size_t resolved_size)
{
    static const char *const prefixes[] = {
        "/sbin", "/usr/sbin", "/bin", "/usr/bin"
    };
    size_t index;
    if (name == NULL || *name == '\0' || strchr(name, '/') != NULL ||
        resolved == NULL || resolved_size == 0U) {
        errno = EINVAL;
        return -1;
    }
    for (index = 0U; index < sizeof(prefixes) / sizeof(prefixes[0]); ++index) {
        char candidate[SD_FORMAT_PATH_MAX];
        int length = snprintf(candidate, sizeof(candidate), "%s/%s",
                              prefixes[index], name);
        if (length >= 0 && (size_t)length < sizeof(candidate) &&
            access(candidate, X_OK) == 0) {
            return copy_path(candidate, resolved, resolved_size);
        }
    }
    if (path_environment != NULL) {
        const char *cursor = path_environment;
        while (true) {
            const char *end = strchr(cursor, ':');
            size_t length = end == NULL ? strlen(cursor) : (size_t)(end - cursor);
            char candidate[SD_FORMAT_PATH_MAX];
            int written;
            if (length == 0U) {
                written = snprintf(candidate, sizeof(candidate), "./%s", name);
            } else {
                written = snprintf(candidate, sizeof(candidate), "%.*s/%s",
                                   (int)length, cursor, name);
            }
            if (written >= 0 && (size_t)written < sizeof(candidate) &&
                access(candidate, X_OK) == 0) {
                return copy_path(candidate, resolved, resolved_size);
            }
            if (end == NULL) break;
            cursor = end + 1;
        }
    }
    errno = ENOENT;
    return -1;
}

bool sd_format_device_source_is_target_partition(const char *source)
{
    const char *suffix;
    if (source == NULL || strncmp(source, SD_DEVICE "p", 13U) != 0) return false;
    suffix = source + 13;
    if (*suffix == '\0') return false;
    while (*suffix != '\0') {
        if (!isdigit((unsigned char)*suffix)) return false;
        ++suffix;
    }
    return true;
}

static bool source_matches_mode(const char *decoded_source, sd_format_mode_t mode)
{
    if (mode == SD_FORMAT_MODE_DATA_PARTITION) {
        /* SD 启动时根文件系统就在 mmcblk0p2，绝不能碰其它分区。 */
        return strcmp(decoded_source, SD_PARTITION_DATA) == 0;
    }
    return strcmp(decoded_source, SD_DEVICE) == 0 ||
           sd_format_device_source_is_target_partition(decoded_source);
}

static int decode_mount_field(const char *source, size_t length,
                              char *destination, size_t capacity)
{
    size_t input = 0U;
    size_t output = 0U;
    while (input < length) {
        unsigned char value = (unsigned char)source[input++];
        if (value == '\\' && input + 2U < length &&
            source[input] >= '0' && source[input] <= '7' &&
            source[input + 1U] >= '0' && source[input + 1U] <= '7' &&
            source[input + 2U] >= '0' && source[input + 2U] <= '7') {
            value = (unsigned char)((source[input] - '0') * 64 +
                                    (source[input + 1U] - '0') * 8 +
                                    (source[input + 2U] - '0'));
            input += 3U;
        }
        if (output + 1U >= capacity) {
            errno = ENAMETOOLONG;
            return -1;
        }
        destination[output++] = (char)value;
    }
    destination[output] = '\0';
    return 0;
}

static bool mount_fields(const char *line, const char *end,
                         const char **mountpoint, size_t *mountpoint_length,
                         const char **source, size_t *source_length)
{
    const char *separator = strstr(line, " - ");
    const char *cursor = line;
    unsigned int field = 0U;
    if (separator == NULL || separator >= end) return false;
    while (cursor < separator) {
        const char *field_end = memchr(cursor, ' ', (size_t)(separator - cursor));
        if (field_end == NULL) field_end = separator;
        ++field;
        if (field == 5U) {
            *mountpoint = cursor;
            *mountpoint_length = (size_t)(field_end - cursor);
            break;
        }
        cursor = field_end < separator ? field_end + 1 : separator;
    }
    cursor = strchr(separator + 3, ' ');
    if (field != 5U || cursor == NULL || cursor >= end) return false;
    ++cursor;
    *source = cursor;
    {
        const char *source_end = memchr(cursor, ' ', (size_t)(end - cursor));
        if (source_end == NULL) source_end = end;
        *source_length = (size_t)(source_end - cursor);
    }
    return true;
}

int sd_format_mountinfo_collect(const char *mountinfo, sd_format_mode_t mode,
                                sd_format_mounts_t *mounts)
{
    const char *line;
    if (mountinfo == NULL || mounts == NULL ||
        (mode != SD_FORMAT_MODE_FULL_CARD &&
         mode != SD_FORMAT_MODE_DATA_PARTITION)) {
        errno = EINVAL;
        return -1;
    }
    memset(mounts, 0, sizeof(*mounts));
    line = mountinfo;
    while (*line != '\0') {
        const char *end = strchr(line, '\n');
        const char *mountpoint = NULL;
        const char *source = NULL;
        size_t mountpoint_length = 0U;
        size_t source_length = 0U;
        char decoded_source[SD_FORMAT_PATH_MAX];
        if (end == NULL) end = line + strlen(line);
        if (mount_fields(line, end, &mountpoint, &mountpoint_length,
                         &source, &source_length) &&
            decode_mount_field(source, source_length, decoded_source,
                               sizeof(decoded_source)) == 0 &&
            source_matches_mode(decoded_source, mode)) {
            if (mounts->count >= SD_FORMAT_MAX_MOUNTS) {
                mounts->truncated = true;
                return 0;
            }
            if (decode_mount_field(mountpoint, mountpoint_length,
                                   mounts->paths[mounts->count],
                                   sizeof(mounts->paths[mounts->count])) != 0) {
                return -1;
            }
            ++mounts->count;
        }
        line = *end == '\0' ? end : end + 1;
    }
    return 0;
}

static char *read_mountinfo(void)
{
    FILE *file = fopen("/proc/self/mountinfo", "r");
    char *buffer;
    size_t used = 0U;
    size_t capacity = 4096U;
    if (file == NULL) return NULL;
    buffer = malloc(capacity);
    if (buffer == NULL) {
        fclose(file);
        return NULL;
    }
    while (!feof(file)) {
        size_t got;
        if (capacity - used <= 1U) {
            char *larger;
            if (capacity >= 1024U * 1024U) {
                free(buffer);
                fclose(file);
                errno = EFBIG;
                return NULL;
            }
            capacity *= 2U;
            larger = realloc(buffer, capacity);
            if (larger == NULL) {
                free(buffer);
                fclose(file);
                return NULL;
            }
            buffer = larger;
        }
        got = fread(buffer + used, 1U, capacity - used - 1U, file);
        used += got;
        if (ferror(file)) {
            free(buffer);
            fclose(file);
            return NULL;
        }
    }
    buffer[used] = '\0';
    fclose(file);
    return buffer;
}

static int resolve_tools(sd_format_t *format)
{
    const char *path = getenv("PATH");
    if (format->mode == SD_FORMAT_MODE_FULL_CARD &&
        sd_format_find_tool("fdisk", path, format->fdisk_path,
                            sizeof(format->fdisk_path)) != 0) {
        set_error(format, "找不到可执行的 fdisk");
        return -1;
    }
    if (sd_format_find_tool("mkfs.vfat", path, format->fat_tool_path,
                            sizeof(format->fat_tool_path)) != 0 &&
        sd_format_find_tool("mkdosfs", path, format->fat_tool_path,
                            sizeof(format->fat_tool_path)) != 0) {
        set_error(format, "找不到 mkfs.vfat 或 mkdosfs");
        return -1;
    }
    if (sd_format_find_tool("usbaioctl", path, format->refresh_path,
                            sizeof(format->refresh_path)) == 0) {
        format->refresh_uses_usbaioctl = true;
    } else if (sd_format_find_tool("usbctl", path, format->refresh_path,
                                   sizeof(format->refresh_path)) == 0) {
        format->refresh_uses_usbaioctl = false;
    } else {
        /* 刷新只是收尾的锦上添花,没有工具就跳过,不该让格式化本身失败 */
        format->refresh_path[0] = '\0';
    }
    return 0;
}

static int check_block_device(sd_format_t *format, const char *path)
{
    struct stat device_status;
    if (stat(path, &device_status) != 0 || !S_ISBLK(device_status.st_mode) ||
        access(path, W_OK) != 0) {
        set_error(format, "%s 不存在、不是块设备或不可写", path);
        return -1;
    }
    return 0;
}

static bool disk_matches(int fd, uint64_t expected)
{
    uint64_t actual;
    return fd >= 0 && expected && ioctl(fd, BLKGETDISKSEQ, &actual) == 0 &&
           actual == expected;
}

static bool same_card(sd_format_t *format, const char *device)
{
    int fd = open(device, O_RDONLY | O_CLOEXEC);
    bool ok = disk_matches(fd, format->diskseq);
    if (fd >= 0) close(fd);
    if (!ok) set_error(format, "SD 卡已更换或不可用，请返回重新确认");
    return ok;
}

int sd_format_preflight(sd_format_t *format)
{
    boot_source_probe_t boot_probe;
    char boot_error[128];
    if (format == NULL) {
        errno = EINVAL;
        return -1;
    }
    format->phase = SD_FORMAT_PREFLIGHT;
    format->diskseq = 0;
    format->progress = 0U;
    format->capable = false;
    format->mode = SD_FORMAT_MODE_UNKNOWN;
    format->target_partition = NULL;
    format->error[0] = '\0';
    if (boot_source_probe(&boot_probe, boot_error, sizeof(boot_error)) != 0) {
        set_error(format, "%s", boot_error);
        return -1;
    }
    if (boot_probe.executable_on_sd || boot_probe.cwd_on_sd) {
        set_error(format, "程序或工作目录位于 /sd，无法格式化");
        return -1;
    }
    if (boot_probe.source == BOOT_SOURCE_SD) {
        format->mode = SD_FORMAT_MODE_DATA_PARTITION;
        format->target_partition = SD_PARTITION_DATA;
        if (check_block_device(format, SD_PARTITION_DATA) != 0) return -1;
        int fd = open(SD_PARTITION_DATA, O_RDONLY | O_CLOEXEC);
        if (fd < 0 || ioctl(fd, BLKGETDISKSEQ, &format->diskseq) != 0 ||
            !format->diskseq) {
            if (fd >= 0) close(fd);
            set_error(format, "无法识别 SD 卡");
            return -1;
        }
        close(fd);
    } else if (boot_probe.source == BOOT_SOURCE_NAND) {
        int fd;
        uint64_t device_size;
        int sector_size;
        format->mode = SD_FORMAT_MODE_FULL_CARD;
        format->target_partition = SD_PARTITION_FULL;
        if (check_block_device(format, SD_DEVICE) != 0) return -1;
        fd = open(SD_DEVICE, O_RDWR | O_CLOEXEC);
        if (fd < 0 || ioctl(fd, BLKGETDISKSEQ, &format->diskseq) != 0 ||
            !format->diskseq || ioctl(fd, BLKGETSIZE64, &device_size) != 0 ||
            ioctl(fd, BLKSSZGET, &sector_size) != 0) {
            if (fd >= 0) close(fd);
            set_error(format, "无法读取 SD 卡标识、容量或逻辑扇区大小");
            return -1;
        }
        close(fd);
        if (sector_size != 512 ||
            device_size < (uint64_t)SD_FORMAT_FULL_CARD_MIN_BYTES) {
            set_error(format, "SD 卡必须使用 512 字节逻辑扇区且容量至少 32 MiB");
            return -1;
        }
    } else {
        set_error(format, "无法识别启动来源");
        return -1;
    }
    if (resolve_tools(format) != 0) return -1;
    format->capable = true;
    format->phase = SD_FORMAT_IDLE;
    format->progress = 5U;
    (void)snprintf(format->error, sizeof(format->error), "预检通过");
    return 0;
}

static int path_depth(const char *path)
{
    int depth = 0;
    while (*path != '\0') {
        if (*path++ == '/') ++depth;
    }
    return depth;
}

static int deeper_mount_first(const void *left, const void *right)
{
    const char *left_path = left;
    const char *right_path = right;
    int left_depth = path_depth(left_path);
    int right_depth = path_depth(right_path);
    if (left_depth != right_depth) return right_depth - left_depth;
    if (strlen(left_path) < strlen(right_path)) return 1;
    if (strlen(left_path) > strlen(right_path)) return -1;
    return 0;
}

static pid_t spawn_process(sd_format_t *format, const char *path, char *const arguments[],
                           const char *standard_input, int input_fd)
{
    int input_pipe[2] = {-1, -1};
    int errors[2];
    pid_t child;
    /* S01app discards stderr. Keep a bounded diagnostic without blocking a
     * verbose child while the UI is between polls. */
    if (pipe2(errors, O_CLOEXEC | O_NONBLOCK) != 0) return -1;
    if (standard_input != NULL) {
        if (pipe2(input_pipe, O_CLOEXEC) != 0) {
            close(errors[0]);
            close(errors[1]);
            return -1;
        }
        input_fd = input_pipe[0];
    }
    child = fork();
    if (child == 0) {
        /* Original descriptors are all close-on-exec. */
        if (input_fd >= 0) {
            if (dup2(input_fd, STDIN_FILENO) < 0 ||
                fcntl(STDIN_FILENO, F_SETFD, 0) < 0) _exit(126);
        }
        if (dup2(errors[1], STDERR_FILENO) < 0 ||
            fcntl(STDERR_FILENO, F_SETFD, 0) < 0) _exit(126);
        execv(path, arguments);
        _exit(127);
    }
    close(errors[1]);
    if (child < 0) {
        close(errors[0]);
        if (standard_input != NULL) {
            (void)close(input_pipe[0]);
            (void)close(input_pipe[1]);
        }
        return -1;
    }
    format->child_stderr = errors[0];
    if (standard_input != NULL) {
        const char *cursor = standard_input;
        size_t remaining = strlen(standard_input);
        struct sigaction ignore_action;
        struct sigaction old_action;
        (void)close(input_pipe[0]);
        memset(&ignore_action, 0, sizeof(ignore_action));
        ignore_action.sa_handler = SIG_IGN;
        (void)sigaction(SIGPIPE, &ignore_action, &old_action);
        while (remaining > 0U) {
            ssize_t written = write(input_pipe[1], cursor, remaining);
            if (written < 0 && errno == EINTR) continue;
            if (written <= 0) break;
            cursor += written;
            remaining -= (size_t)written;
        }
        (void)close(input_pipe[1]);
        (void)sigaction(SIGPIPE, &old_action, NULL);
    }
    return child;
}

static int spawn_fat(sd_format_t *format, int partition_fd)
{
    char diskseq[48];
    /* mdev may unlink and recreate p1 after fdisk. Reopen the checked inode
     * via stdin, retaining mkfs.fat's O_EXCL and writable-fd diskseq check. */
    if (format->mode == SD_FORMAT_MODE_FULL_CARD) {
        if (!disk_matches(partition_fd, format->diskseq)) {
            set_error(format, "SD 卡已更换或不可用，请返回重新确认");
            return -1;
        }
    } else if (!same_card(format, format->target_partition)) return -1;
    snprintf(diskseq, sizeof(diskseq), "--epass-diskseq=%llu",
             (unsigned long long)format->diskseq);
    char *fat32_arguments[] = {
        format->fat_tool_path, diskseq, "-F", "32", "-n", "EPASS",
        "/proc/self/fd/0", NULL
    };
    char *fat_auto_arguments[] = {
        format->fat_tool_path, diskseq, "-n", "EPASS",
        (char *)format->target_partition, NULL
    };
    char **arguments = format->mode == SD_FORMAT_MODE_FULL_CARD ?
                       fat32_arguments : fat_auto_arguments;
    format->child_pid = spawn_process(format, format->fat_tool_path, arguments, NULL, partition_fd);
    if (format->child_pid < 0) {
        set_error(format, "无法启动 FAT 格式化工具");
        return -1;
    }
    format->destructive = true;
    format->child_kind = CHILD_MKFS_FAT;
    format->phase = SD_FORMAT_CREATING_FILESYSTEM;
    format->progress = 55U;
    return 0;
}

int sd_format_start(sd_format_t *format)
{
    char *mountinfo;
    size_t index;
    if (format == NULL || format->phase != SD_FORMAT_IDLE ||
        !format->capable || !format->diskseq || sd_lock_fd >= 0) {
        errno = EBUSY;
        return -1;
    }
    uint64_t confirmed = format->diskseq;
    sd_format_mode_t mode = format->mode;
    sd_format_init(format);
    if (sd_format_preflight(format) != 0) return -1;
    if (format->diskseq != confirmed || format->mode != mode) {
        set_error(format, "SD 卡或启动方式已更换，请返回重新确认");
        return -1;
    }
    /* Serialize with sdmount and package writers before enumerating mounts.
     * The UI releases this lock alongside the hotplug guard on page exit. */
    int lock = open(SD_MOUNT_LOCK, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (lock < 0 || flock(lock, LOCK_EX | LOCK_NB) != 0) {
        if (lock >= 0) close(lock);
        set_error(format, "SD 卡正忙，稍后请重新确认");
        return -1;
    }
    sd_lock_fd = lock;
    if (hotplug_guard_acquire() != 0) {
        set_error(format, "无法标记格式化进行中: %s", strerror(errno));
        sd_format_release_hotplug();
        return -1;
    }
    mountinfo = read_mountinfo();
    if (mountinfo == NULL ||
        sd_format_mountinfo_collect(mountinfo, format->mode,
                                    &format->mounts) != 0 ||
        format->mounts.truncated) {
        free(mountinfo);
        set_error(format, "无法安全枚举 SD 卡挂载点");
        return -1;
    }
    free(mountinfo);
    qsort(format->mounts.paths, format->mounts.count,
          sizeof(format->mounts.paths[0]), deeper_mount_first);
    if (!same_card(format, SD_DEVICE)) return -1;
    format->phase = SD_FORMAT_UNMOUNTING;
    format->progress = 10U;
    for (index = 0U; index < format->mounts.count; ++index) {
        if (umount2(format->mounts.paths[index], 0) != 0) {
            set_error(format, "卸载 %s 失败: %s",
                      format->mounts.paths[index], strerror(errno));
            return -1;
        }
    }
    if (format->mode == SD_FORMAT_MODE_DATA_PARTITION) return spawn_fat(format, -1);
    if (!same_card(format, SD_DEVICE)) return -1;
    {
        char diskseq[48];
        snprintf(diskseq, sizeof(diskseq), "--epass-diskseq=%llu",
                 (unsigned long long)format->diskseq);
        char *arguments[] = {format->fdisk_path, diskseq, "-u", SD_DEVICE, NULL};
        format->child_pid =
            spawn_process(format, format->fdisk_path, arguments, FDISK_SCRIPT, -1);
    }
    if (format->child_pid < 0) {
        set_error(format, "无法启动 fdisk");
        return -1;
    }
    format->destructive = true;
    format->child_kind = CHILD_FDISK;
    format->phase = SD_FORMAT_PARTITIONING;
    format->progress = 20U;
    return 0;
}

static int create_text_file(const char *path, const char *contents)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    const char *cursor = contents;
    size_t remaining = strlen(contents);
    if (fd < 0) return -1;
    while (remaining > 0U) {
        ssize_t written = write(fd, cursor, remaining);
        if (written < 0 && errno == EINTR) continue;
        if (written <= 0) {
            close(fd);
            return -1;
        }
        cursor += written;
        remaining -= (size_t)written;
    }
    {
        int sync_result = fsync(fd);
        int close_result = close(fd);
        return sync_result == 0 && close_result == 0 ? 0 : -1;
    }
}

static int populate_without_marker(void)
{
    (void)unlink(SD_MOUNTPOINT "/.epass_sd");
    if (mkdir(SD_MOUNTPOINT "/assets", 0755) != 0 && errno != EEXIST) return -1;
    /* 主程序按 APPS_DIR_SD(/sd/app/)扫外部应用,格式化后要把这个坑位留好 */
    if (mkdir(SD_MOUNTPOINT "/app", 0755) != 0 && errno != EEXIST) return -1;
    return create_text_file(
        SD_MOUNTPOINT "/README.txt",
        "电子通行证 SD 卡数据分区\n\n"
        "该分区为 FAT 数据分区。\n"
        "  app/    —— 外部应用,每个应用一个子目录\n"
        "  assets/ —— 素材文件\n");
}

/* status 应答形如 "OK state=ACTIVE func=mtp suspended=0" */
int sd_format_parse_usb_func(const char *reply, char *function, size_t size)
{
    const char *cursor;
    size_t length = 0U;
    if (reply == NULL || function == NULL || size == 0U) {
        errno = EINVAL;
        return -1;
    }
    function[0] = '\0';
    if (strncmp(reply, "OK", 2U) != 0) {
        errno = EPROTO;
        return -1;
    }
    for (cursor = reply; (cursor = strstr(cursor, "func=")) != NULL; cursor += 5) {
        /* 只认独立字段,别被别的键的后缀骗了 */
        if (cursor != reply && cursor[-1] != ' ') continue;
        cursor += 5;
        while (cursor[length] != '\0' && !isspace((unsigned char)cursor[length])) {
            ++length;
        }
        if (length == 0U || length >= size) {
            errno = length == 0U ? EPROTO : ENAMETOOLONG;
            return -1;
        }
        memcpy(function, cursor, length);
        function[length] = '\0';
        return 0;
    }
    errno = EPROTO;
    return -1;
}

/* 同步跑一个命令并收集它的 stdout;失败返回 -1,成功返回退出码 */
static int run_capture(const char *path, char *const arguments[],
                       char *output, size_t size)
{
    int output_pipe[2];
    pid_t child;
    size_t used = 0U;
    int status = 0;
    if (pipe(output_pipe) != 0) return -1;
    child = fork();
    if (child == 0) {
        (void)close(output_pipe[0]);
        if (dup2(output_pipe[1], STDOUT_FILENO) < 0) _exit(126);
        (void)close(output_pipe[1]);
        execv(path, arguments);
        _exit(127);
    }
    (void)close(output_pipe[1]);
    if (child < 0) {
        (void)close(output_pipe[0]);
        return -1;
    }
    while (used + 1U < size) {
        ssize_t got = read(output_pipe[0], output + used, size - used - 1U);
        if (got < 0 && errno == EINTR) continue;
        if (got <= 0) break;
        used += (size_t)got;
    }
    output[used] = '\0';
    (void)close(output_pipe[0]);
    while (waitpid(child, &status, 0) < 0) {
        if (errno != EINTR) return -1;
    }
    if (!WIFEXITED(status)) return -1;
    return WEXITSTATUS(status);
}

static int query_usb_func(const sd_format_t *format, char *function, size_t size)
{
    char *arguments[] = {NULL, "status", NULL};
    char reply[256];
    arguments[0] = (char *)format->refresh_path;
    if (run_capture(format->refresh_path, arguments, reply, sizeof(reply)) != 0) {
        return -1;
    }
    return sd_format_parse_usb_func(reply, function, size);
}

/*
 * 刷新只是让 MTP 重新扫盘。当前功能不是 MTP 时重新 select 会把 USB 从
 * 用户正在用的功能上抢走,所以这种情况直接跳过。
 */
static bool refresh_wanted(const sd_format_t *format)
{
    char function[32];
    if (format->refresh_path[0] == '\0') return false;
    if (!format->refresh_uses_usbaioctl) return false; /* usbctl 无法查询当前功能 */
    if (query_usb_func(format, function, sizeof(function)) != 0) return false;
    return strcmp(function, "mtp") == 0;
}

static int spawn_refresh(sd_format_t *format)
{
    char *aio_arguments[] = {format->refresh_path, "select", "mtp", NULL};
    char *usbctl_arguments[] = {format->refresh_path, "mtp", NULL};
    char **arguments = format->refresh_uses_usbaioctl ?
                       aio_arguments : usbctl_arguments;
    format->child_pid = spawn_process(format, format->refresh_path, arguments, NULL, -1);
    if (format->child_pid < 0) return -1;
    format->child_kind = CHILD_REFRESH;
    format->phase = SD_FORMAT_REFRESHING_MTP;
    format->progress = 95U;
    return 0;
}

static void finalize(sd_format_t *format)
{
    if (!same_card(format, format->target_partition)) return;
    if (create_text_file(SD_MOUNTPOINT "/.epass_sd",
                         "epass-sd-layout-v1\n") != 0 ||
        create_text_file(SD_MOUNTPOINT "/.epass_sd", "") != 0) {
        (void)unlink(SD_MOUNTPOINT "/.epass_sd");
        set_error(format, "创建完成标记失败: %s", strerror(errno));
        return;
    }
    format->phase = SD_FORMAT_COMPLETE;
    format->progress = 100U;
    format->capable = true;
    format->error[0] = '\0';
}

static bool partition_pending(sd_format_t *format)
{
    if (errno != ENOENT && errno != ENXIO && errno != ENODEV) return false;
    if (monotonic_ms() >= format->deadline_ms)
        set_error(format, "等待 SD 分区节点超时");
    return true;
}

static void mount_partition(sd_format_t *format)
{
    if (mkdir(SD_MOUNTPOINT, 0755) != 0 && errno != EEXIST) {
        set_error(format, "无法创建 /sd: %s", strerror(errno));
    } else if (mount(format->target_partition, SD_MOUNTPOINT, "vfat",
                     MS_NOATIME | MS_RDONLY, "utf8=1") != 0) {
        if (!partition_pending(format))
            set_error(format, "挂载 /sd 失败: %s", strerror(errno));
    } else if (!same_card(format, format->target_partition)) {
        (void)umount2(SD_MOUNTPOINT, MNT_DETACH);
    } else if (mount(NULL, SD_MOUNTPOINT, NULL, MS_REMOUNT | MS_NOATIME, NULL) != 0) {
        set_error(format, "无法切换到读写挂载: %s", strerror(errno));
        (void)umount2(SD_MOUNTPOINT, MNT_DETACH);
    } else {
        format->phase = SD_FORMAT_POPULATING;
        format->progress = 90U;
        if (populate_without_marker() != 0) {
            set_error(format, "创建 app/assets/README 失败: %s", strerror(errno));
        } else if (!refresh_wanted(format)) {
            finalize(format);
        } else if (spawn_refresh(format) != 0) {
            set_error(format, "无法刷新 MTP");
        }
    }
}

/* Only retry discovery of a temporarily missing node. Never replay a writer. */
static void poll_partition(sd_format_t *format)
{
    struct stat st;
    if (!same_card(format, SD_DEVICE)) return;
    if (stat(format->target_partition, &st) != 0) {
        if (!partition_pending(format))
            set_error(format, "无法检查 SD 分区: %s", strerror(errno));
        return;
    }
    if (!S_ISBLK(st.st_mode)) {
        set_error(format, "SD 分区不是块设备");
        return;
    }
    int fd = open(format->target_partition, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) {
        if (!partition_pending(format))
            set_error(format, "无法打开 SD 分区: %s", strerror(errno));
        return;
    }
    if (format->phase == SD_FORMAT_MOUNTING) {
        if (!disk_matches(fd, format->diskseq))
            set_error(format, "SD 卡已更换或不可用，请返回重新确认");
        else
            mount_partition(format);
    } else {
        (void)spawn_fat(format, fd);
    }
    close(fd);
}

static void after_child(sd_format_t *format, int child_kind)
{
    if (child_kind == CHILD_FDISK) {
        /* BusyBox fdisk returns success only after its own BLKRRPART.
         * A second scan races mdev's queued remove/add for the same p1. */
        if (!same_card(format, SD_DEVICE)) return;
        format->phase = SD_FORMAT_WAITING_PARTITION;
        format->progress = 40U;
        format->deadline_ms = monotonic_ms() + 10000;
    } else if (child_kind == CHILD_MKFS_FAT) {
        format->phase = SD_FORMAT_MOUNTING;
        format->progress = 85U;
        format->deadline_ms = monotonic_ms() + 10000;
    } else if (child_kind == CHILD_REFRESH) {
        finalize(format);
    }
}

static void child_error(sd_format_t *format, int kind, int status)
{
    const char *path = kind == CHILD_FDISK ? format->fdisk_path :
                       kind == CHILD_MKFS_FAT ? format->fat_tool_path : format->refresh_path;
    const char *tool = strrchr(path, '/');
    char detail[192];
    ssize_t n;
    do {
        n = read(format->child_stderr, detail, sizeof(detail) - 1);
    } while (n < 0 && errno == EINTR);
    while (n > 0 && isspace((unsigned char)detail[n - 1])) --n;
    detail[n > 0 ? n : 0] = '\0';
    if (!same_card(format, SD_DEVICE)) return;
    set_error(format, "%s %s %d%s%s", tool ? tool + 1 : path,
              WIFEXITED(status) ? "退出码" : "终止信号",
              WIFEXITED(status) ? WEXITSTATUS(status) : WTERMSIG(status),
              n > 0 ? "\n" : "", detail);
}

void sd_format_poll(sd_format_t *format)
{
    int status;
    pid_t waited;
    int child_kind;
    if (format == NULL || sd_format_finished(format)) return;
    if (format->phase == SD_FORMAT_WAITING_PARTITION || format->phase == SD_FORMAT_MOUNTING) {
        poll_partition(format);
        return;
    }
    if (format->child_pid <= 0) return;
    waited = waitpid(format->child_pid, &status, WNOHANG);
    if (waited == 0) return;
    if (waited < 0 && errno == EINTR) return;
    child_kind = format->child_kind;
    format->child_pid = -1;
    format->child_kind = CHILD_NONE;
    if (waited < 0) {
        set_error(format, "waitpid 失败: %s", strerror(errno));
    } else if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        child_error(format, child_kind, status);
    }
    close(format->child_stderr);
    format->child_stderr = -1;
    if (!sd_format_finished(format)) after_child(format, child_kind);
}

bool sd_format_cancel(sd_format_t *format)
{
    if (format == NULL || format->destructive) return false;
    if (format->phase == SD_FORMAT_IDLE || format->phase == SD_FORMAT_PREFLIGHT) {
        format->phase = SD_FORMAT_CANCELLED;
        return true;
    }
    return false;
}

bool sd_format_capable(const sd_format_t *format)
{
    return format != NULL && format->capable;
}

const char *sd_format_capability_reason(const sd_format_t *format)
{
    return format == NULL ? "无效状态" : format->error;
}

sd_format_phase_t sd_format_phase(const sd_format_t *format)
{
    return format == NULL ? SD_FORMAT_FAILED : format->phase;
}

unsigned int sd_format_progress(const sd_format_t *format)
{
    return format == NULL ? 0U : format->progress;
}

const char *sd_format_error(const sd_format_t *format)
{
    return format == NULL ? "无效状态" : format->error;
}

bool sd_format_finished(const sd_format_t *format)
{
    return format == NULL || format->phase == SD_FORMAT_COMPLETE ||
           format->phase == SD_FORMAT_FAILED ||
           format->phase == SD_FORMAT_CANCELLED;
}
