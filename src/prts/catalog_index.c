#include "catalog_index.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#include <sys/inotify.h>
#endif

cJSON *prts_index_read(const char *filename)
{
    FILE *f = fopen(filename, "rb");
    if (!f) return NULL;
    char *data = NULL;
    cJSON *root = NULL;
    if (fseek(f, 0, SEEK_END) != 0) goto out;
    long length = ftell(f);
    if (length <= 0 || length > 8 * 1024 * 1024 || fseek(f, 0, SEEK_SET) != 0) goto out;
    data = malloc((size_t)length + 1);
    if (!data || fread(data, 1, (size_t)length, f) != (size_t)length) goto out;
    data[length] = 0;
    root = cJSON_ParseWithLengthOpts(data, (size_t)length + 1, NULL, 1);
    if (!cJSON_IsArray(cJSON_GetObjectItemCaseSensitive(root, "items"))) {
        cJSON_Delete(root);
        root = NULL;
    }
out:
    free(data);
    fclose(f);
    return root;
}

bool prts_index_watch_changed(prts_index_watch_t *watch, const char *directory)
{
#ifdef _WIN32
    char path[MAX_PATH];
    if (snprintf(path, sizeof(path), "%s/catalog.json", directory) >= (int)sizeof(path)) return false;
    HANDLE handle = CreateFileA(path, FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    if (handle == INVALID_HANDLE_VALUE) return false;
    BY_HANDLE_FILE_INFORMATION info;
    bool ok = GetFileInformationByHandle(handle, &info);
    CloseHandle(handle);
    if (!ok) return false;
    uint64_t id = ((uint64_t)info.nFileIndexHigh << 32) | info.nFileIndexLow;
    uint64_t time = ((uint64_t)info.ftLastWriteTime.dwHighDateTime << 32) | info.ftLastWriteTime.dwLowDateTime;
    bool changed = id != watch->file_id || time != watch->modified;
    watch->file_id = id;
    watch->modified = time;
    return changed;
#else
    if (watch->fd < 0) watch->fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (watch->fd < 0) return false;
    bool changed = false;
    if (watch->wd < 0) {
        watch->wd = inotify_add_watch(watch->fd, directory, IN_MOVED_TO | IN_MOVE_SELF | IN_DELETE_SELF);
        if (watch->wd < 0) return false;
        changed = true;
    }
    char events[4096] __attribute__((aligned(__alignof__(struct inotify_event))));
    ssize_t n;
    do {
        n = read(watch->fd, events, sizeof(events));
        if (n < 0 && errno == EINTR) continue;
        for (ssize_t pos = 0; pos < n;) {
            const struct inotify_event *event = (const void *)(events + pos);
            if (event->mask & IN_Q_OVERFLOW) changed = true;
            if (event->wd == watch->wd) {
                if ((event->mask & IN_MOVED_TO) && event->len && !strcmp(event->name, "catalog.json"))
                    changed = true;
                if (event->mask & (IN_IGNORED | IN_DELETE_SELF | IN_MOVE_SELF)) {
                    if (!(event->mask & IN_IGNORED)) inotify_rm_watch(watch->fd, watch->wd);
                    watch->wd = -1;
                }
            }
            pos += sizeof(*event) + event->len;
        }
    } while (n > 0 || (n < 0 && errno == EINTR));
    return changed;
#endif
}

void prts_index_watch_init(prts_index_watch_t *watch, const char *directory)
{
    *watch = (prts_index_watch_t){.fd = -1, .wd = -1};
    /* 先注册再读快照，覆盖启动加载期间发生的原子替换。 */
    prts_index_watch_changed(watch, directory);
}

void prts_index_watch_close(prts_index_watch_t *watch)
{
#ifndef _WIN32
    if (watch->fd >= 0) close(watch->fd);
#endif
    watch->fd = watch->wd = -1;
}
