#include "apps/apps.h"
#include "utils/log.h"

#include <errno.h>
#include <string.h>
#ifndef _WIN32
#include <unistd.h>
#include <fcntl.h>
#endif

static size_t find_uuid(const apps_t *apps, const uuid_t *uuid)
{
    size_t i = 0;
    while (i < apps->autostart.count && !uuid_compare(uuid, &apps->autostart.uuids[i])) ++i;
    return i;
}

bool apps_autostart_enabled(const apps_t *apps, const uuid_t *uuid)
{
    return find_uuid(apps, uuid) < apps->autostart.count;
}

static bool save_list(apps_t *apps, const uuid_t *uuids, size_t count)
{
    const char *tmp = APPS_AUTOSTART_FILE ".tmp";
    FILE *file = fopen(tmp, "w");
    if (!file) return false;
    bool ok = true;
    for (size_t i = 0; i < count && ok; ++i) {
        char text[37];
        uuid_format(&uuids[i], text);
        ok = fprintf(file, "%s\n", text) > 0;
    }
#ifndef _WIN32
    if (ok) ok = fflush(file) == 0 && fsync(fileno(file)) == 0;
#endif
    if (fclose(file)) ok = false;
    if (!ok || rename(tmp, APPS_AUTOSTART_FILE)) {
        remove(tmp);
        return false;
    }
    memcpy(apps->autostart.uuids, uuids, count * sizeof(uuids[0]));
    apps->autostart.count = count;
    return true;
}

bool apps_autostart_set(apps_t *apps, const uuid_t *uuid, bool enabled)
{
    if (!apps->autostart.loaded) return false;
    size_t count = apps->autostart.count;
    size_t index = find_uuid(apps, uuid);
    if ((index < count) == enabled) return true;
    if (enabled && count == APPS_MAX) return false;
    uuid_t changed[APPS_MAX];
    memcpy(changed, apps->autostart.uuids, count * sizeof(changed[0]));
    if (enabled) changed[count++] = *uuid;
    else {
        --count;
        memmove(&changed[index], &changed[index + 1], (count - index) * sizeof(changed[0]));
    }
    return save_list(apps, changed, count);
}

static bool load_list(apps_t *apps)
{
    apps->autostart.count = 0;
    FILE *file = fopen(APPS_AUTOSTART_FILE, "r");
    if (!file) return errno == ENOENT;
    char line[64];
    while (fgets(line, sizeof(line), file)) {
        line[strcspn(line, "\r\n")] = '\0';
        uuid_t uuid;
        if (!uuid_parse(line, &uuid) && !apps_autostart_enabled(apps, &uuid)) {
            if (apps->autostart.count == APPS_MAX) {
                fclose(file);
                apps->autostart.count = 0;
                return false;
            }
            apps->autostart.uuids[apps->autostart.count++] = uuid;
        }
    }
    bool ok = !ferror(file);
    fclose(file);
    if (!ok) apps->autostart.count = 0;
    return ok;
}

void apps_autostart_boot(apps_t *apps, char *notice, size_t capacity)
{
    if (capacity) notice[0] = '\0';
    apps->autostart.loaded = load_list(apps);
#ifdef _WIN32
    return;
#else
#ifdef APPS_AUTOSTART_MARKER
    int fd = open(APPS_AUTOSTART_MARKER, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd < 0) {
        if (errno != EEXIST)
            snprintf(notice, capacity, "无法记录本次开机的自启动状态。");
        return;
    }
    close(fd);
#endif
    if (!apps->autostart.loaded) {
        snprintf(notice, capacity, "无法读取开机自启动设置。");
        return;
    }
    if (!apps->autostart.count) return;
    if (!apps->catalog_available) {
        snprintf(notice, capacity, "无法读取应用目录，已保留自启动设置。");
        return;
    }

    uuid_t found[APPS_MAX];
    size_t count = 0, failed = 0;
    pthread_mutex_lock(&apps->scan_lock);
    for (size_t i = 0; i < apps->autostart.count; ++i) {
        const uuid_t *uuid = &apps->autostart.uuids[i];
        int index = 0;
        while (index < apps->app_count) {
            const app_entry_t *app = &apps->apps[index];
            if (app->type == APP_TYPE_BACKGROUND && !app->usb_mode.hide_from_apps &&
                uuid_compare(&app->uuid, uuid)) break;
            ++index;
        }
        if (index == apps->app_count) {
            char text[37];
            uuid_format(uuid, text);
            log_error("autostart background app not found: %s", text);
            continue;
        }
        found[count++] = *uuid;
        if (!apps_start_background(&apps->apps[index])) ++failed;
    }
    pthread_mutex_unlock(&apps->scan_lock);

    size_t missing = apps->autostart.count - count;
    if (missing) {
        bool saved = save_list(apps, found, count);
        snprintf(notice, capacity, "找不到 %zu 个后台应用。%s", missing,
                 saved ? "已移除对应的自启动设置。" : "移除对应的自启动设置失败。");
    }
    if (failed && capacity) {
        size_t used = strlen(notice);
        snprintf(notice + used, capacity - used, "%zu 个后台应用启动失败，已保留其自启动设置。", failed);
    }
#endif
}
