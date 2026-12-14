#include "apps/apps.h"

#include <assert.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

static int started;
static const uuid_t disabled = {{1}}, ready = {{2}}, missing = {{3}}, foreground = {{4}}, failed = {{5}};

bool apps_start_background(app_entry_t *app)
{
    assert(app->type == APP_TYPE_BACKGROUND);
    ++started;
    if (uuid_compare(&app->uuid, &failed)) return false;
    assert(uuid_compare(&app->uuid, &ready));
    return true;
}

int main(void)
{
    char tmp[] = "/tmp/epass-autostart-XXXXXX", notice[256];
    char previous[4096];
    assert(getcwd(previous, sizeof(previous)));
    assert(mkdtemp(tmp) && chdir(tmp) == 0);

    apps_t apps = {.app_count = 3, .catalog_available = true};
    assert(pthread_mutex_init(&apps.scan_lock, NULL) == 0);
    apps.apps[0] = (app_entry_t){.type = APP_TYPE_FOREGROUND, .uuid = foreground};
    apps.apps[1] = (app_entry_t){.type = APP_TYPE_BACKGROUND, .uuid = failed};
    apps.apps[2] = (app_entry_t){.type = APP_TYPE_BACKGROUND, .uuid = ready};

    apps_autostart_boot(&apps, notice, sizeof(notice));
    assert(!*notice && started == 0);
    assert(apps_autostart_set(&apps, &disabled, true));
    assert(apps_autostart_set(&apps, &disabled, false));
    assert(apps_autostart_set(&apps, &ready, true));
    assert(apps_autostart_set(&apps, &ready, true) && apps.autostart.count == 1);
    assert(apps_autostart_set(&apps, &missing, true));
    assert(apps_autostart_set(&apps, &foreground, true));
    assert(apps_autostart_set(&apps, &failed, true));

    apps_autostart_boot(&apps, notice, sizeof(notice));
    assert(!*notice && started == 0);
    assert(unlink(APPS_AUTOSTART_MARKER) == 0);
    apps.catalog_available = false;
    apps_autostart_boot(&apps, notice, sizeof(notice));
    assert(strstr(notice, "无法读取应用目录") && started == 0 && apps.autostart.count == 4);

    assert(unlink(APPS_AUTOSTART_MARKER) == 0);
    apps.catalog_available = true;
    apps_autostart_boot(&apps, notice, sizeof(notice));
    assert(started == 2 && strstr(notice, "找不到 2 个后台应用") && strstr(notice, "1 个后台应用启动失败"));
    assert(apps_autostart_enabled(&apps, &ready) && apps_autostart_enabled(&apps, &failed));
    assert(!apps_autostart_enabled(&apps, &missing) && !apps_autostart_enabled(&apps, &foreground));

    apps_autostart_boot(&apps, notice, sizeof(notice));
    assert(!*notice && started == 2 && apps.autostart.count == 2);
    assert(mkdir(APPS_AUTOSTART_FILE ".tmp", 0700) == 0);
    assert(!apps_autostart_set(&apps, &ready, false) && apps_autostart_enabled(&apps, &ready));
    assert(rmdir(APPS_AUTOSTART_FILE ".tmp") == 0);
    assert(unlink(APPS_AUTOSTART_MARKER) == 0);
    assert(unlink(APPS_AUTOSTART_FILE) == 0);
    assert(chdir(previous) == 0 && rmdir(tmp) == 0);
    pthread_mutex_destroy(&apps.scan_lock);
    puts("PASS: 自启动 UUID 持久化、每次开机仅执行一次、缺失条目清理和启动故障保留");
    return 0;
}
