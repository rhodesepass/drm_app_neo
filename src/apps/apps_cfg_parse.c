#include "apps/apps.h"
#include "apps/apps_cfg_parse.h"
#include "utils/log.h"
#include "utils/misc.h"
#include "utils/respath.h"
#include "utils/cJSON.h"
#include "config.h"
#include "utils/timer.h"
#include "utils/uuid.h"
#include <apps/extmap.h>
#include <dirent.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifndef _WIN32
#include <unistd.h>
#endif


static int cfg_try_load_inner(apps_t *apps,app_entry_t* app,char * app_dir,app_source_t source,int index);

static bool parse_usb_mode(app_entry_t *app, cJSON *mode, const char *entry)
{
    static const char *reserved[] = {"greeter", "epass", "mtp", "fido", "charge", "none"};
    const char *id = json_get_string(mode, "id");
    const char *name = json_get_string(mode, "name");
    const char *desc = json_get_string(mode, "description");
    const cJSON *hide = cJSON_GetObjectItem(mode, "hide_from_apps");
    const cJSON *hci = cJSON_GetObjectItem(mode, "requires_bmc_hci");
    usb_plugin_t *plugin = &app->usb_mode;
    if (!cJSON_IsObject(mode) || !id || *id < 'a' || *id > 'z' ||
        strlen(id) >= sizeof(plugin->id) || id[strspn(id, "abcdefghijklmnopqrstuvwxyz0123456789_-")] ||
        !name || !*name || strlen(name) >= sizeof(plugin->name) || strpbrk(name, "\r\n\t") ||
        !desc || !*desc || strlen(desc) >= sizeof(plugin->description) ||
        !cJSON_IsTrue(cJSON_GetObjectItem(mode, "exclusive")) ||
        !cJSON_IsTrue(cJSON_GetObjectItem(mode, "requires_host")) ||
        !cJSON_IsFalse(cJSON_GetObjectItem(mode, "remember")) ||
        (hide && !cJSON_IsBool(hide)) || (hci && !cJSON_IsBool(hci))) return false;
    for (size_t i = 0; i < sizeof(reserved) / sizeof(reserved[0]); ++i)
        if (!strcmp(id, reserved[i])) return false;

    // 插件只能引用应用目录内的入口。禁止 join_path 截断后意外落到另一文件。
    if (*entry == '/' || strlen(app->app_dir) + 1 + strlen(entry) >= sizeof(app->executable_path))
        return false;
    for (const char *p = entry; p; ) {
        if (!strncmp(p, "..", 2) && (!p[2] || p[2] == '/')) return false;
        p = strchr(p, '/');
        if (p) ++p;
    }
    plugin->uuid = app->uuid;
    strcpy(plugin->id, id);
    strcpy(plugin->name, name);
    strcpy(plugin->description, desc);
    plugin->hide_from_apps = cJSON_IsTrue(hide);
    plugin->requires_bmc_hci = cJSON_IsTrue(hci);
    return true;
}

int apps_cfg_try_load(apps_t *apps,app_entry_t* app,char * app_dir,app_source_t source,int index){
    int ret = cfg_try_load_inner(apps, app, app_dir, source, index);
    if (ret != 0 && app_dir && app_dir[0] != '\0')
        parse_log_dump_context(apps->parse_log_f, app_dir, APPS_CONFIG_FILENAME);
    return ret;
}

static int cfg_try_load_inner(apps_t *apps,app_entry_t* app,char * app_dir,app_source_t source,int index){
    if (!app || !app_dir) return -1;

    memset(app, 0, sizeof(*app));
    app->pid = -1;
    app->source = source;
    app->index = index;

    safe_strcpy(app->app_dir, sizeof(app->app_dir), app_dir);

    char config_path[256];
    join_path(config_path, sizeof(config_path), app_dir, APPS_CONFIG_FILENAME);

    size_t json_len = 0;
    char* buf = read_file_all(config_path, &json_len);
    if (!buf) {
        parse_log_file(apps->parse_log_f, app_dir, APPS_CONFIG_FILENAME "不存在或读取失败", PARSE_LOG_ERROR);
        return -1;
    }

    // 解析 JSON
    cJSON* json = cJSON_Parse(buf);
    free(buf);
    if (!json) {
        parse_log_file(apps->parse_log_f, app_dir, APPS_CONFIG_FILENAME "解析失败", PARSE_LOG_ERROR);
        return -1;
    }

    // 验证版本
    int version = json_get_int(json, "version", -1);
    if (version != APPS_CONFIG_VERSION) {
        parse_log_file(apps->parse_log_f, app_dir,  "版本不匹配", PARSE_LOG_ERROR);
        cJSON_Delete(json);
        return -1;
    }

    // 解析名称（没有则用文件夹名称）
    const char *name = json_get_string(json, "name");
    if (!name || name[0] == '\0') {
        // name 可选：没有就用文件夹名称
        name = path_basename(app_dir);
    }
    safe_strcpy(app->app_name, sizeof(app->app_name), name);
    const cJSON *release = cJSON_GetObjectItem(json, "app_ver");
    if (cJSON_IsString(release))
        safe_strcpy(app->app_version, sizeof(app->app_version), release->valuestring);
    else if (cJSON_IsNumber(release))
        snprintf(app->app_version, sizeof(app->app_version), "%.12g", release->valuedouble);

    // 解析 uuid

    const char *uuid_str = json_get_string(json, "uuid");
    if (!uuid_str || uuid_str[0] == '\0') {
        parse_log_file(apps->parse_log_f, app_dir, "缺少字段 uuid", PARSE_LOG_ERROR);
        cJSON_Delete(json);
        return -1;
    }
    if (uuid_parse(uuid_str, &app->uuid) != 0) {
        parse_log_file(apps->parse_log_f, app_dir, "uuid 解析失败", PARSE_LOG_ERROR);
        cJSON_Delete(json);
        return -1;
    }

    // 解析可执行文件（必需）
    cJSON* exec_obj = cJSON_GetObjectItem(json, "executable");
    const char* exec_file = NULL;

    if (exec_obj && cJSON_IsObject(exec_obj)) {
        exec_file = json_get_string(exec_obj, "file");
    } else {
        // 兼容简单格式
        exec_file = json_get_string(json, "executable");
    }

    if (!exec_file || exec_file[0] == '\0') {
        parse_log_file(apps->parse_log_f, app_dir, "缺少可执行文件", PARSE_LOG_ERROR);
        cJSON_Delete(json);
        return -1;
    }

    cJSON *mode = cJSON_GetObjectItem(json, "usb_mode");
    if (mode && !parse_usb_mode(app, mode, exec_file)) {
        parse_log_file(apps->parse_log_f, app_dir, "usb_mode 配置或入口不合法", PARSE_LOG_ERROR);
        cJSON_Delete(json);
        return -1;
    }

    // 构建可执行文件完整路径
    join_path(app->executable_path, sizeof(app->executable_path), app_dir, exec_file);

    // 验证可执行文件存在
    if (!file_exists_readable(app->executable_path) || (mode && !path_is_file(app->executable_path))) {
        parse_log_file(apps->parse_log_f, app_dir, "可执行文件不存在", PARSE_LOG_ERROR);
        cJSON_Delete(json);
        return -1;
    }

#if !EPASS_PLATFORM_F1C && !defined(EPASS_PC_TARGET)
    /* chmod on an unchanged lower file triggers OverlayFS copy-up. */
    if (access(app->executable_path, X_OK) != 0) {
#else
    if (mode ? !file_exists_executable(app->executable_path) : chmod(app->executable_path, 0755) != 0) {
#endif
        parse_log_file(apps->parse_log_f, app_dir, "应用入口不可执行", PARSE_LOG_ERROR);
        cJSON_Delete(json);
        return -1;
    }

    // 解析type
    const char* type = json_get_string(json, "type");
    if (type && type[0] != '\0') {
        if (strcmp(type, "bg") == 0) {
            app->type = APP_TYPE_BACKGROUND;
#if !EPASS_PLATFORM_F1C && !defined(EPASS_PC_TARGET)
            app->keep_running = source == APP_SOURCE_NAND &&
                cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(json, "keep_running"));
#endif
        }
        else if (strcmp(type, "fg") == 0) {
            app->type = APP_TYPE_FOREGROUND;
        }
        else if (strcmp(type, "fg_ext") == 0) {
            app->type = APP_TYPE_FOREGROUND_EXTENSION_ONLY;
        }
        else{
            parse_log_file(apps->parse_log_f, app_dir, "type 不合法", PARSE_LOG_ERROR);
            cJSON_Delete(json);
            return -1;
        }
    }
    else{
        parse_log_file(apps->parse_log_f, app_dir, "缺少字段 type", PARSE_LOG_ERROR);
        cJSON_Delete(json);
        return -1;
    }

    if (mode && app->type == APP_TYPE_FOREGROUND_EXTENSION_ONLY) {
        parse_log_file(apps->parse_log_f, app_dir, "USB 插件需要 fg 或 bg 类型", PARSE_LOG_ERROR);
        cJSON_Delete(json);
        return -1;
    }
    const char* desc = json_get_string(json, "description");
    safe_strcpy(app->description, sizeof(app->description),
                desc && *desc ? desc : "(无描述)");
    


    // 解析图标（可选）
    const char* icon = json_get_string(json, "icon");
    if (icon && icon[0] != '\0') {
        char abs_icon[256];
        join_path(abs_icon, sizeof(abs_icon), app_dir, icon);
        if (file_exists_readable(abs_icon)) {
            set_lvgl_path(app->icon_path, sizeof(app->icon_path), abs_icon);
        } else {
            parse_log_file(apps->parse_log_f, app_dir, "图标文件不存在, 使用默认图标", PARSE_LOG_WARN);
            safe_strcpy(app->icon_path, sizeof(app->icon_path), respath_lvfs(RES_DEFAULT_ICON_FILE));
        }
    } else {
        safe_strcpy(app->icon_path, sizeof(app->icon_path), respath_lvfs(RES_DEFAULT_ICON_FILE));
    }

    // 解析拓展名
    cJSON* extensions_obj = cJSON_GetObjectItem(json, "extensions");
    if (!app->usb_mode.hide_from_apps && extensions_obj && cJSON_IsArray(extensions_obj)) {
        for(int i = 0; i < cJSON_GetArraySize(extensions_obj); i++){
            cJSON* extension_obj = cJSON_GetArrayItem(extensions_obj, i);
            if (extension_obj && cJSON_IsString(extension_obj)) {
                apps_extmap_add(&apps->extmap, extension_obj->valuestring, app);
            }
        }
    }

    cJSON_Delete(json);

    return 0;
}

#if !EPASS_PLATFORM_F1C && !defined(EPASS_PC_TARGET)
static int scan_catalog(apps_t *apps, app_source_t source)
{
    size_t len = 0;
    char *buf = read_file_all("/run/epass-packages/catalog.json", &len);
    if (!buf) return -1;
    cJSON *catalog = cJSON_Parse(buf);
    free(buf);
    cJSON *items = cJSON_GetObjectItem(catalog, "items");
    if (!cJSON_IsArray(items)) { cJSON_Delete(catalog); return -1; }
    int errors = 0;
    cJSON *row;
    cJSON_ArrayForEach(row, items) {
        const char *kind = json_get_string(row, "kind");
        const char *store = json_get_string(row, "source");
        char *path = cJSON_GetStringValue(cJSON_GetObjectItem(row, "path"));
        if (!kind || strcmp(kind, "app") || !store || !path ||
            !cJSON_IsTrue(cJSON_GetObjectItem(row, "selected"))) continue;
        bool sd = !strcmp(store, "sd") || !strcmp(store, "manual-sd");
        if (sd != (source == APP_SOURCE_SD)) continue;
        if (apps->app_count >= APPS_MAX) { errors++; break; }
        app_entry_t *app = &apps->apps[apps->app_count];
        if (apps_cfg_try_load(apps, app, path, source, apps->app_count)) { errors++; continue; }
        const char *id = json_get_string(row, "id");
        if (id && *id && strlen(id) < sizeof(app->package_id) &&
            (!strcmp(store, "nand") || !strcmp(store, "sd")))
            strcpy(app->package_id, id);
        app->manual_install = !strcmp(store, "manual-nand") || !strcmp(store, "manual-sd");
        apps->app_count++;
    }
    cJSON_Delete(catalog);
    return errors;
}
#endif

int apps_cfg_scan(apps_t *apps,char* dirpath,app_source_t source){
#if !EPASS_PLATFORM_F1C && !defined(EPASS_PC_TARGET)
    int scanned = scan_catalog(apps, source);
    if (source == APP_SOURCE_NAND) apps->catalog_available = scanned >= 0;
    if (scanned >= 0) return scanned;
    if (source == APP_SOURCE_NAND) dirpath = "/rom/usr/lib/epass/apps/";
#endif
    int error_cnt = 0;
    char path[128];
    DIR *dir = opendir(dirpath);
    if (!dir) {
        parse_log_file(apps->parse_log_f, dirpath, "无法打开应用目录", PARSE_LOG_WARN);
        return 0;
    }

    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL){
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) {
            continue;
        }
        char sub[256];
        join_path(sub, sizeof(sub), dirpath, entry->d_name);
        if(!path_is_dir(sub)){
            continue;
        }
        if (apps->app_count >= APPS_MAX) {
            parse_log_file(apps->parse_log_f, dirpath, "应用数量超过最大值", PARSE_LOG_WARN);
            break;
        }

        join_path(path, sizeof(path), dirpath, entry->d_name);
        if (apps_cfg_try_load(apps, &apps->apps[apps->app_count], path, source, apps->app_count) == 0) {
            apps->app_count++;
        }
        else{
            error_cnt ++;
        }
    }
    closedir(dir);
    return error_cnt;
}

#ifndef APP_RELEASE
void apps_cfg_log_entry(app_entry_t* app){
    log_debug("name: %s", app->app_name);
    log_debug("uuid: ");
    uuid_print(&app->uuid);
    log_trace("description: %s", app->description);
    log_trace("icon_path: %s", app->icon_path);
    log_trace("executable_path: %s", app->executable_path);
    log_trace("app_dir: %s", app->app_dir);
    log_trace("type: %d", app->type);
    log_trace("pid: %d", app->pid);
    log_trace("source: %d", app->source);
    log_trace("index: %d", app->index);
}
#endif // APP_RELEASE
