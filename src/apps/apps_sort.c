#include "apps/apps.h"
#include <stdbool.h>

void apps_sort_extension_only_last(apps_t *apps)
{
    if (!apps || apps->app_count <= 0)
        return;

    int n = apps->app_count;
    if (n > APPS_MAX)
        n = APPS_MAX;
    if (n == 1) {
        apps->apps[0].index = 0;
        return;
    }

    int map[APPS_MAX];
    int next = 0;
    for (int i = 0; i < n; i++) {
        if (apps->apps[i].type != APP_TYPE_FOREGROUND_EXTENSION_ONLY)
            map[i] = next++;
    }
    for (int i = 0; i < n; i++) {
        if (apps->apps[i].type == APP_TYPE_FOREGROUND_EXTENSION_ONLY)
            map[i] = next++;
    }

    bool sorted = true;
    for (int i = 0; i < n; i++) {
        if (map[i] != i) {
            sorted = false;
            break;
        }
    }
    if (sorted) {
        for (int i = 0; i < n; i++)
            apps->apps[i].index = i;
        return;
    }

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
