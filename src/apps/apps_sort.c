#include "apps/apps.h"
#include <stdbool.h>

static void apply_order(apps_t *apps, const int *map, int n)
{
    bool done[APPS_MAX] = {false};
    for (int i = 0; i < n; i++) {
        if (done[i] || map[i] == i) {
            done[i] = true;
            continue;
        }
        app_entry_t carry = apps->apps[i];
        int cur = i;
        while (!done[cur]) {
            int dst = map[cur];
            done[cur] = true;
            app_entry_t prev = apps->apps[dst];
            apps->apps[dst] = carry;
            carry = prev;
            cur = dst;
        }
    }

    for (int i = 0; i < n; i++)
        apps->apps[i].index = i;

    for (int i = 0; i < apps->extmap.extmap_count; i++) {
        app_entry_t *old_ptr = apps->extmap.extmap[i].app;
        if (old_ptr >= apps->apps && old_ptr < apps->apps + n) {
            int old_idx = (int)(old_ptr - apps->apps);
            apps->extmap.extmap[i].app = &apps->apps[map[old_idx]];
        }
    }
}

void apps_sort_extension_only_last(apps_t *apps)
{
    if (!apps || apps->app_count <= 0) return;
    int n = apps->app_count > APPS_MAX ? APPS_MAX : apps->app_count;
    int map[APPS_MAX], next = 0;
    for (int group = 0; group < 3; ++group)
        for (int i = 0; i < n; ++i) {
            const app_entry_t *app = &apps->apps[i];
            int rank = app->usb_mode.hide_from_apps ? 2 :
                       app->type == APP_TYPE_FOREGROUND_EXTENSION_ONLY ? 1 : 0;
            if (rank == group) map[i] = next++;
        }
    apply_order(apps, map, n);
}

bool apps_move(apps_t *apps, int from, int to, const uuid_t *expected)
{
    pthread_mutex_lock(&apps->scan_lock);
    int n = apps->app_count;
    bool ok = from >= 0 && to >= 0 && from < n && to < n &&
              (from - to == 1 || to - from == 1) &&
              !apps->apps[from].usb_mode.hide_from_apps &&
              !apps->apps[to].usb_mode.hide_from_apps &&
              uuid_compare(expected, &apps->apps[from].uuid) &&
              (apps->apps[from].type == APP_TYPE_FOREGROUND_EXTENSION_ONLY) ==
              (apps->apps[to].type == APP_TYPE_FOREGROUND_EXTENSION_ONLY);
    if (ok) {
        int map[APPS_MAX];
        for (int i = 0; i < n; ++i) map[i] = i;
        map[from] = to;
        map[to] = from;
        apply_order(apps, map, n);
        apps->order_changed = true;
    }
    pthread_mutex_unlock(&apps->scan_lock);
    return ok;
}

void apps_order_load(apps_t *apps)
{
    FILE *file = fopen(APPS_ORDER_FILE, "r");
    if (!file) return;
    int map[APPS_MAX], n = apps->app_count, next = 0;
    for (int i = 0; i < n; ++i) map[i] = -1;
    char line[64];
    while (next < n && fgets(line, sizeof(line), file)) {
        line[strcspn(line, "\r\n")] = 0;
        uuid_t uuid;
        if (uuid_parse(line, &uuid)) continue;
        for (int i = 0; i < n; ++i) {
            if (map[i] >= 0 || !uuid_compare(&uuid, &apps->apps[i].uuid)) continue;
            map[i] = next++;
            break;
        }
    }
    fclose(file);
    for (int i = 0; i < n; ++i)
        if (map[i] < 0) map[i] = next++;
    apply_order(apps, map, n);
}

bool apps_order_save(apps_t *apps)
{
    if (!apps->order_changed) return true;
    const char *temp = APPS_ORDER_FILE ".tmp";
    FILE *file = fopen(temp, "w");
    if (!file) return false;
    bool ok = true;
    for (int i = 0; i < apps->app_count && ok; ++i) {
        char uuid[37];
        uuid_format(&apps->apps[i].uuid, uuid);
        ok = fprintf(file, "%s\n", uuid) > 0;
    }
    if (fclose(file)) ok = false;
    if (ok && !rename(temp, APPS_ORDER_FILE)) {
        apps->order_changed = false;
        return true;
    }
    remove(temp);
    return false;
}
