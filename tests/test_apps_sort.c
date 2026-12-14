#include "apps/apps.h"
#include "apps/extmap.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void init_app(app_entry_t *e, int idx, const char *name, app_type_t type, int pid)
{
    memset(e, 0, sizeof(*e));
    e->index = idx;
    e->uuid.data[0] = (uint8_t)idx;
    snprintf(e->app_name, sizeof(e->app_name), "%s", name);
    e->type = type;
    e->pid = pid;
}

static void check_empty_and_single(void)
{
    apps_t apps;
    memset(&apps, 0, sizeof(apps));
    apps_extmap_init(&apps.extmap);
    apps.app_count = 0;
    apps_sort_extension_only_last(&apps);
    assert(apps.app_count == 0);
    apps_sort_extension_only_last(NULL);

    init_app(&apps.apps[0], 5, "solo_ext", APP_TYPE_FOREGROUND_EXTENSION_ONLY, -1);
    apps.app_count = 1;
    apps_extmap_add(&apps.extmap, ".txt", &apps.apps[0]);
    apps_sort_extension_only_last(&apps);
    assert(apps.apps[0].index == 0);
    app_entry_t *found = NULL;
    assert(apps_extmap_get(&apps.extmap, ".txt", &found) == 0);
    assert(found == &apps.apps[0] && strcmp(found->app_name, "solo_ext") == 0);
}

static void check_all_normal_and_all_ext(void)
{
    apps_t apps;
    memset(&apps, 0, sizeof(apps));
    apps_extmap_init(&apps.extmap);

    init_app(&apps.apps[0], 0, "fg_a", APP_TYPE_FOREGROUND, -1);
    init_app(&apps.apps[1], 1, "bg_b", APP_TYPE_BACKGROUND, 42);
    init_app(&apps.apps[2], 2, "fg_c", APP_TYPE_FOREGROUND, -1);
    apps.app_count = 3;
    apps_sort_extension_only_last(&apps);
    assert(strcmp(apps.apps[0].app_name, "fg_a") == 0 && apps.apps[0].index == 0);
    assert(strcmp(apps.apps[1].app_name, "bg_b") == 0 && apps.apps[1].index == 1 && apps.apps[1].pid == 42);
    assert(strcmp(apps.apps[2].app_name, "fg_c") == 0 && apps.apps[2].index == 2);

    memset(&apps, 0, sizeof(apps));
    apps_extmap_init(&apps.extmap);
    init_app(&apps.apps[0], 0, "ext_1", APP_TYPE_FOREGROUND_EXTENSION_ONLY, -1);
    init_app(&apps.apps[1], 1, "ext_2", APP_TYPE_FOREGROUND_EXTENSION_ONLY, -1);
    apps.app_count = 2;
    apps_extmap_add(&apps.extmap, ".log", &apps.apps[0]);
    apps_extmap_add(&apps.extmap, ".md", &apps.apps[1]);
    apps_sort_extension_only_last(&apps);
    assert(strcmp(apps.apps[0].app_name, "ext_1") == 0 && apps.apps[0].index == 0);
    assert(strcmp(apps.apps[1].app_name, "ext_2") == 0 && apps.apps[1].index == 1);
    app_entry_t *found = NULL;
    assert(apps_extmap_get(&apps.extmap, ".md", &found) == 0);
    assert(found == &apps.apps[1] && strcmp(found->app_name, "ext_2") == 0);
}

static void check_already_sorted(void)
{
    apps_t apps;
    memset(&apps, 0, sizeof(apps));
    apps_extmap_init(&apps.extmap);
    init_app(&apps.apps[0], 0, "fg_1", APP_TYPE_FOREGROUND, -1);
    init_app(&apps.apps[1], 1, "bg_1", APP_TYPE_BACKGROUND, 100);
    init_app(&apps.apps[2], 2, "ext_1", APP_TYPE_FOREGROUND_EXTENSION_ONLY, -1);
    apps.app_count = 3;
    apps_extmap_add(&apps.extmap, ".txt", &apps.apps[2]);
    apps_sort_extension_only_last(&apps);
    assert(strcmp(apps.apps[0].app_name, "fg_1") == 0 && apps.apps[0].index == 0);
    assert(strcmp(apps.apps[1].app_name, "bg_1") == 0 && apps.apps[1].index == 1 && apps.apps[1].pid == 100);
    assert(strcmp(apps.apps[2].app_name, "ext_1") == 0 && apps.apps[2].index == 2);
    app_entry_t *found = NULL;
    assert(apps_extmap_get(&apps.extmap, ".txt", &found) == 0);
    assert(found == &apps.apps[2]);
}

static void check_interleaved_and_extmap(void)
{
    apps_t apps;
    memset(&apps, 0, sizeof(apps));
    apps_extmap_init(&apps.extmap);

    init_app(&apps.apps[0], 0, "ext_first",  APP_TYPE_FOREGROUND_EXTENSION_ONLY, -1);
    init_app(&apps.apps[1], 1, "fg_first",   APP_TYPE_FOREGROUND, -1);
    init_app(&apps.apps[2], 2, "ext_second", APP_TYPE_FOREGROUND_EXTENSION_ONLY, -1);
    init_app(&apps.apps[3], 3, "bg_active",  APP_TYPE_BACKGROUND, 2026);
    init_app(&apps.apps[4], 4, "fg_second",  APP_TYPE_FOREGROUND, -1);
    init_app(&apps.apps[5], 5, "ext_third",  APP_TYPE_FOREGROUND_EXTENSION_ONLY, -1);
    init_app(&apps.apps[6], 6, "bg_stopped", APP_TYPE_BACKGROUND, -1);
    apps.app_count = 7;

    apps_extmap_add(&apps.extmap, ".log", &apps.apps[0]);
    apps_extmap_add(&apps.extmap, ".txt", &apps.apps[2]);
    apps_extmap_add(&apps.extmap, ".bin", &apps.apps[4]);
    apps_extmap_add(&apps.extmap, ".mp4", &apps.apps[5]);

    apps_sort_extension_only_last(&apps);

    const char *expected_names[] = {
        "fg_first", "bg_active", "fg_second", "bg_stopped",
        "ext_first", "ext_second", "ext_third"
    };
    const app_type_t expected_types[] = {
        APP_TYPE_FOREGROUND, APP_TYPE_BACKGROUND, APP_TYPE_FOREGROUND, APP_TYPE_BACKGROUND,
        APP_TYPE_FOREGROUND_EXTENSION_ONLY, APP_TYPE_FOREGROUND_EXTENSION_ONLY, APP_TYPE_FOREGROUND_EXTENSION_ONLY
    };
    for (int i = 0; i < 7; i++) {
        assert(strcmp(apps.apps[i].app_name, expected_names[i]) == 0);
        assert(apps.apps[i].type == expected_types[i]);
        assert(apps.apps[i].index == i);
    }
    assert(apps.apps[1].pid == 2026);
    assert(apps.apps[3].pid == -1);

    app_entry_t *found = NULL;
    assert(apps_extmap_get(&apps.extmap, ".log", &found) == 0);
    assert(found == &apps.apps[4] && strcmp(found->app_name, "ext_first") == 0 &&
           found->type == APP_TYPE_FOREGROUND_EXTENSION_ONLY);

    assert(apps_extmap_get(&apps.extmap, ".txt", &found) == 0);
    assert(found == &apps.apps[5] && strcmp(found->app_name, "ext_second") == 0 &&
           found->type == APP_TYPE_FOREGROUND_EXTENSION_ONLY);

    assert(apps_extmap_get(&apps.extmap, ".bin", &found) == 0);
    assert(found == &apps.apps[2] && strcmp(found->app_name, "fg_second") == 0 &&
           found->type == APP_TYPE_FOREGROUND);

    assert(apps_extmap_get(&apps.extmap, ".mp4", &found) == 0);
    assert(found == &apps.apps[6] && strcmp(found->app_name, "ext_third") == 0 &&
           found->type == APP_TYPE_FOREGROUND_EXTENSION_ONLY);
}

static void check_move_and_reload(void)
{
    char previous[4096];
    assert(getcwd(previous, sizeof(previous)));
    char tmp[] = "/tmp/epass-app-order-XXXXXX";
    assert(mkdtemp(tmp) && chdir(tmp) == 0);

    apps_t apps = {.app_count = 3};
    assert(pthread_mutex_init(&apps.scan_lock, NULL) == 0);
    init_app(&apps.apps[0], 0, "fg", APP_TYPE_FOREGROUND, -1);
    init_app(&apps.apps[1], 1, "bg", APP_TYPE_BACKGROUND, 42);
    init_app(&apps.apps[2], 2, "viewer", APP_TYPE_FOREGROUND_EXTENSION_ONLY, -1);
    apps_extmap_add(&apps.extmap, ".txt", &apps.apps[0]);
    uuid_t foreground = apps.apps[0].uuid;
    assert(!apps_move(&apps, 1, 0, &foreground));
    assert(apps_move(&apps, 0, 1, &foreground));
    assert(!apps_move(&apps, 1, 2, &foreground));
    assert(apps.apps[0].pid == 42 && apps.apps[0].index == 0);
    app_entry_t *handler = NULL;
    assert(apps_extmap_get(&apps.extmap, ".txt", &handler) == 0 && handler == &apps.apps[1]);
    assert(apps_order_save(&apps));
    assert(apps_move(&apps, 1, 0, &foreground));
    apps_order_load(&apps);
    apps_sort_extension_only_last(&apps);
    assert(!strcmp(apps.apps[0].app_name, "bg") && apps.apps[0].pid == 42);
    assert(!strcmp(apps.apps[1].app_name, "fg") && !strcmp(apps.apps[2].app_name, "viewer"));
    assert(apps_extmap_get(&apps.extmap, ".txt", &handler) == 0 && handler == &apps.apps[1]);
    pthread_mutex_destroy(&apps.scan_lock);
    assert(unlink(APPS_ORDER_FILE) == 0 && chdir(previous) == 0 && rmdir(tmp) == 0);
}

int main(void)
{
    check_empty_and_single();
    check_all_normal_and_all_ext();
    check_already_sorted();
    check_interleaved_and_extmap();
    check_move_and_reload();
    puts("PASS: 应用稳定排序、移动与落盘，维持索引、后台 PID 和文件关联");
    return 0;
}
