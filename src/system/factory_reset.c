#define _POSIX_C_SOURCE 200809L

#include "factory_reset.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define MOUNTINFO_MAX 65536U

static void set_error(char *error, size_t error_size, const char *what)
{
    if (error == NULL || error_size == 0U) return;
    snprintf(error, error_size, "%s: %s", what, strerror(errno));
}

/* line..end 里第 index 个空格分隔字段 (从 0 数) */
static const char *field_at(const char *line, const char *end, size_t index,
                            size_t *length)
{
    const char *cursor = line;
    size_t current = 0U;
    while (cursor < end) {
        const char *start;
        while (cursor < end && *cursor == ' ') ++cursor;
        if (cursor >= end) break;
        start = cursor;
        while (cursor < end && *cursor != ' ') ++cursor;
        if (current == index) {
            *length = (size_t)(cursor - start);
            return start;
        }
        ++current;
    }
    return NULL;
}

/* mountinfo 每行的可选字段个数不定, 用单独的 "-" 字段分隔前后两段 */
static const char *find_separator(const char *line, const char *end)
{
    size_t index = 6U; /* 可选字段最早出现在第 7 个 */
    for (;;) {
        size_t length = 0U;
        const char *field = field_at(line, end, index, &length);
        if (field == NULL) return NULL;
        if (length == 1U && field[0] == '-') return field;
        ++index;
    }
}

bool factory_reset_root_is_overlay(const char *mountinfo)
{
    const char *line;
    if (mountinfo == NULL) return false;
    line = mountinfo;
    while (*line != '\0') {
        const char *end = strchr(line, '\n');
        const char *field;
        size_t length = 0U;
        if (end == NULL) end = line + strlen(line);

        field = field_at(line, end, 4U, &length); /* 挂载点 */
        if (field != NULL && length == 1U && field[0] == '/') {
            const char *separator = find_separator(line, end);
            if (separator != NULL) {
                field = field_at(separator, end, 1U, &length); /* fstype */
                if (field != NULL && length == 7U &&
                    strncmp(field, "overlay", 7U) == 0) {
                    return true;
                }
            }
        }
        line = *end == '\0' ? end : end + 1;
    }
    return false;
}

static bool read_mountinfo(char *buffer, size_t size)
{
    FILE *file = fopen("/proc/self/mountinfo", "r");
    size_t used = 0U;
    if (file == NULL) return false;
    while (used + 1U < size) {
        size_t got = fread(buffer + used, 1U, size - used - 1U, file);
        if (got == 0U) break;
        used += got;
    }
    fclose(file);
    buffer[used] = '\0';
    return used > 0U;
}

void factory_reset_probe(factory_reset_t *state)
{
    static char mountinfo[MOUNTINFO_MAX];
    memset(state, 0, sizeof(*state));

    if (!read_mountinfo(mountinfo, sizeof(mountinfo))) {
        snprintf(state->reason, sizeof(state->reason),
                 "无法读取 /proc/self/mountinfo");
        return;
    }
    if (!factory_reset_root_is_overlay(mountinfo)) {
        snprintf(state->reason, sizeof(state->reason),
                 "当前系统未运行在 overlay 上");
        return;
    }
    state->capable = true;
}

bool factory_reset_capable(const factory_reset_t *state)
{
    return state->capable;
}

const char *factory_reset_reason(const factory_reset_t *state)
{
    return state->reason[0] != '\0' ? state->reason : "";
}

int factory_reset_write_marker(const char *path, char *error, size_t error_size)
{
    /* Only the final name arms preinit. Never publish a failed write. */
    char *temporary = malloc(strlen(path) + sizeof(".XXXXXX"));
    if (temporary == NULL) {
        set_error(error, error_size, "创建标志失败");
        return -1;
    }
    sprintf(temporary, "%s.XXXXXX", path);
    int fd = mkstemp(temporary);
    if (fd < 0) {
        set_error(error, error_size, "创建标志失败");
        free(temporary);
        return -1;
    }
    int failed = fsync(fd) != 0;
    int saved = errno;
    if (close(fd) != 0 && !failed) {
        saved = errno;
        failed = 1;
    }
    if (failed || rename(temporary, path) != 0) {
        if (!failed) saved = errno;
        unlink(temporary);
        free(temporary);
        errno = saved;
        set_error(error, error_size, "标志落盘失败");
        return -1;
    }
    /* reboot_now() syncs the rename before requesting reboot. */
    free(temporary);
    return 0;
}

int factory_reset_arm(const factory_reset_t *state, char *error,
                      size_t error_size)
{
    if (!state->capable) {
        if (error != NULL && error_size > 0U)
            snprintf(error, error_size, "%s", factory_reset_reason(state));
        errno = ENOTSUP;
        return -1;
    }
    return factory_reset_write_marker(FACTORY_RESET_MARKER, error, error_size);
}
