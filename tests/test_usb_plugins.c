#include "apps/apps.h"
#include "apps/apps_cfg_parse.h"
#include "apps/extmap.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static bool left;

void app_leave(int held_dim, int code)
{
    assert(!held_dim && code == EXITCODE_APPSTART);
    left = true;
}

static void write_file(const char *path, const char *text)
{
    FILE *f = fopen(path, "w");
    assert(f && fputs(text, f) >= 0 && !fclose(f));
}

static void config(const char *type, const char *entry, const char *id, const char *extra)
{
    char json[1024];
    snprintf(json, sizeof(json),
             "{\"version\":2,\"type\":\"%s\",\"uuid\":\"10203040-1234-1234-1234-123456789abc\","
             "\"executable\":{\"file\":\"%s\"},\"extensions\":[\".foo\"],"
             "\"usb_mode\":{\"id\":\"%s\",\"name\":\"串口\",\"description\":\"仅本次使用\","
             "\"exclusive\":true,\"requires_host\":true,\"hide_from_apps\":true,%s}}",
             type, entry, id, extra);
    write_file("demo/appconfig.json", json);
}

static void expect_run(void)
{
    FILE *f = fopen("demo/args", "r");
    char line[64];
    assert(f && fgets(line, sizeof(line), f) && !strcmp(line, "1 --usb"));
    assert(!fclose(f) && !unlink("demo/args"));
}

int main(void)
{
    char dir[] = "/tmp/epass-plugins-XXXXXX";
    assert(APPSTART_PATH[0] == '.' && mkdtemp(dir) && !chdir(dir));
    assert(!mkdir("demo", 0700) && !mkdir("demo/bin", 0700));
    write_file("demo/bin/test", "#!/bin/sh\nprintf '%s %s' \"$#\" \"$1\" > args\n");
    assert(!chmod("demo/bin/test", 0755));
    apps_t apps = {0};
    pthread_mutex_init(&apps.scan_lock, NULL);
    apps_extmap_init(&apps.extmap);
    usb_plugin_t plugin;
    const char *valid = "\"remember\":false";
    const char *bad_id[] = {"", "012", "A", "ble other", "a/", "greeter", "epass",
                            "charge", "fido", "mtp", "none", "a1234567890123456789012345678901"};
    for (size_t i = 0; i < sizeof(bad_id) / sizeof(bad_id[0]); ++i) {
        config("bg", "bin/test", bad_id[i], valid);
        assert(apps_cfg_try_load(&apps, apps.apps, "demo", APP_SOURCE_NAND, 0));
    }
    config("fg_ext", "bin/test", "test", valid);
    assert(apps_cfg_try_load(&apps, apps.apps, "demo", APP_SOURCE_NAND, 0));
    config("fg", "../demo/bin/test", "test", valid);
    assert(apps_cfg_try_load(&apps, apps.apps, "demo", APP_SOURCE_NAND, 0));
    config("fg", "bin/test", "test", "\"remember\":true");
    assert(apps_cfg_try_load(&apps, apps.apps, "demo", APP_SOURCE_NAND, 0));
    config("fg", "bin/test", "test", "\"remember\":false,\"requires_bmc_hci\":0");
    assert(apps_cfg_try_load(&apps, apps.apps, "demo", APP_SOURCE_NAND, 0));

    config("bg", "bin/test", "serial_1-2", valid);
    assert(!apps_cfg_scan(&apps, ".", APP_SOURCE_NAND));
    assert(apps.app_count == 1 && !apps.extmap.extmap_count);
    assert(apps_usb_plugins(&apps, &plugin, 0) == 0);
    assert(apps_usb_plugins(&apps, &plugin, 1) == 1);
    assert(!strcmp(plugin.id, "serial_1-2") && !strcmp(plugin.name, "串口"));
    assert(plugin.hide_from_apps && !plugin.requires_bmc_hci);
    assert(!apps_start_background(&apps.apps[0]));
    assert(apps_toggle_bg_app_by_index(&apps, 0) == -1);
    apps.apps[1] = apps.apps[0];
    apps.apps[1].uuid.data[0]++;
    apps.app_count = 2;
    assert(!apps_usb_plugins(&apps, &plugin, 1));
    assert(apps_launch_usb_plugin(&apps, &plugin) == -1);
    apps.apps[1] = (app_entry_t){ .type = APP_TYPE_FOREGROUND_EXTENSION_ONLY, .pid = -1 };
    apps_extmap_add(&apps.extmap, ".txt", &apps.apps[1]);
    apps_sort_extension_only_last(&apps);
    assert(apps.apps[1].usb_mode.hide_from_apps);
    assert(apps.extmap.extmap[0].app == &apps.apps[0]);
    assert(!apps_move(&apps, 1, 0, &plugin.uuid));
    assert(!apps_launch_usb_plugin(&apps, &plugin) && !left);
    int status;
    pid_t pid = apps.apps[1].pid;
    assert(pid > 0 && waitpid(pid, &status, 0) == pid && WIFEXITED(status) && !WEXITSTATUS(status));
    expect_run();
    apps.app_count = 1;
    assert(apps_launch_usb_plugin(&apps, &plugin) == -1);

    config("fg", "bin/test", "screen", valid);
    assert(!apps_cfg_try_load(&apps, apps.apps, "demo", APP_SOURCE_SD, 0));
    assert(apps_launch_usb_plugin(&apps, &plugin) == -1);
    assert(apps_try_launch_by_index(&apps, 0) == -1);
    assert(apps_usb_plugins(&apps, &plugin, 1) == 1);
    assert(!apps_launch_usb_plugin(&apps, &plugin) && left);
    assert(!system("sh ./appstart"));
    expect_run();
    assert(!unlink("demo/bin/test"));
    assert(apps_launch_usb_plugin(&apps, &plugin) == -1);
    assert(!apps_usb_plugins(&apps, &plugin, 1));
    assert(!unlink(APPSTART_PATH) && !unlink("demo/appconfig.json"));
    assert(!rmdir("demo/bin") && !rmdir("demo") && !chdir("/") && !rmdir(dir));
    pthread_mutex_destroy(&apps.scan_lock);
    return 0;
}
