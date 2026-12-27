#include "apps.h"
#include "app_leave.h"
#include "utils/log.h"
#include "utils/timer.h"
#include "utils/compat.h"
#include <apps/apps_cfg_parse.h>
#include <apps/extmap.h>
#include <config.h>
#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <ui_screens/ui_services.h>
#include <utils/misc.h>
#include "apps/ipc_common.h"
// 进程启动/IPC 是纯 POSIX 子系统；Windows(PC 交叉编译)下整体 stub，见下方
// #ifdef _WIN32 分支。这两块只在设备侧重要。
#ifndef _WIN32
#ifndef APPSTART_PATH
#define APPSTART_PATH "/tmp/appstart"
#endif
#ifndef APP_BMC_HCI_PATH
#define APP_BMC_HCI_PATH "/dev/epass-bmc-hci"
#endif
#include <signal.h>
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>
#include "apps/ipc_server.h"
#endif

#if !EPASS_PLATFORM_F1C && !defined(EPASS_PC_TARGET) && !defined(_WIN32)
#include "bg_handoff.h"
#include <linux/close_range.h>
#include <sys/syscall.h>
#endif

static void apps_bg_app_check_timer_cb(void *userdata, bool is_last) {
    apps_t *apps = (apps_t *)userdata;
#ifndef _WIN32
    if (pthread_mutex_trylock(&apps->scan_lock)) return;
    for (int i = 0; i < apps->app_count; i++) {
        app_entry_t *app = &apps->apps[i];
        int pid = atomic_load(&app->pid);
        if (app->type != APP_TYPE_BACKGROUND || pid < 1) continue;
        waitpid(pid, NULL, WNOHANG);
        if (kill(-pid, 0) < 0 && errno == ESRCH)
            atomic_compare_exchange_strong(&app->pid, &pid, -1);
    }
    pthread_mutex_unlock(&apps->scan_lock);
#else
    (void)apps; // Windows 无后台进程，pid 恒 -1
#endif
}

int apps_init(apps_t *apps, prts_t *prts) {
    log_info("==> Apps Initializing...");
    apps_extmap_init(&apps->extmap);
    apps->app_count = 0;
    apps->order_changed = false;
    apps->catalog_available = true;
    apps->prts = prts;
    pthread_mutex_init(&apps->scan_lock, NULL);

    apps->parse_log_f = fopen(APPS_PARSE_LOG, "w");
    if (apps->parse_log_f == NULL) {
        log_error("failed to open parse log file: %s", APPS_PARSE_LOG);
    }

    // SD 热插拔:无条件两边都扫,目录打不开时 apps_cfg_scan 返回 0 是安全空操作。
    int errcnt = apps_cfg_scan(apps, APPS_DIR, APP_SOURCE_NAND);
    errcnt += apps_cfg_scan(apps, APPS_DIR_SD, APP_SOURCE_SD);
#if !EPASS_PLATFORM_F1C && !defined(EPASS_PC_TARGET) && !defined(_WIN32)
    for (int i = 0; i < apps->app_count; ++i) {
        app_entry_t *app = &apps->apps[i];
        if (app->type == APP_TYPE_BACKGROUND && app->keep_running) {
            char uuid[37];
            uuid_format(&app->uuid, uuid);
            app->pid = bg_restore(uuid, app->executable_path);
        }
    }
#endif
    apps_order_load(apps);
    apps_sort_extension_only_last(apps);

    if (errcnt != 0) {
        log_warn("failed to load apps, error count: %d", errcnt);
        ui_warning(UI_WARNING_APP_LOAD_ERROR);
    }

#ifndef APP_RELEASE
    for (int i = 0; i < apps->app_count; i++) {
        apps_cfg_log_entry(&apps->apps[i]);
    }
    apps_extmap_log_entry(&apps->extmap);
#endif // APP_RELEASE

    prts_timer_create(&apps->bg_app_check_timer, 0, APPS_BG_APP_CHECK_PERIOD, -1,
                        apps_bg_app_check_timer_cb, apps);

    atomic_init(&apps->ipc_running, 0);
#if !EPASS_PLATFORM_F1C && !defined(EPASS_PC_TARGET) && !defined(_WIN32)
    atomic_init(&apps->catalog_requested, false);
#endif
    atomic_init(&apps->reload_pending, false);
    log_info("==> Apps Initalized! %d apps loaded", apps->app_count);
    return 0;
}

int apps_start_ipc(apps_t *apps) {
#ifndef _WIN32
    atomic_store(&apps->ipc_running, 1);
    if (pthread_create(&apps->ipc_thread, NULL, apps_ipc_server_thread, apps) != 0) {
        atomic_store(&apps->ipc_running, 0);
        log_error("failed to create apps IPC thread");
        return -1;
    }
#endif

    return 0;
}

static int kill_app_background(int pgid);

int apps_reload(apps_t *apps) {
    pthread_mutex_lock(&apps->scan_lock);
    if (!apps_order_save(apps))
        log_warn("apps_reload: failed to save app order");
    // 重扫会重建整个 apps[] 数组,运行中的后台应用 pid 会被清掉,导致
    // bg_app_check_timer 追踪不到、退出时无法 kill。先按 uuid 快照旧 pid,重扫后回填。
    struct { uuid_t uuid; int pid; char mode[sizeof(apps->apps[0].usb_mode.id)]; } bg_snapshot[APPS_MAX];
    int bg_count = 0;
    for (int i = 0; i < apps->app_count; i++) {
        if (apps->apps[i].type == APP_TYPE_BACKGROUND && apps->apps[i].pid != -1) {
            bg_snapshot[bg_count].uuid = apps->apps[i].uuid;
            bg_snapshot[bg_count].pid = apps->apps[i].pid;
            strcpy(bg_snapshot[bg_count].mode, apps->apps[i].usb_mode.id);
            bg_count++;
        }
    }

    // extmap 存的是指向 apps[] 的裸指针,重扫前必须先清掉,否则悬空。
    apps_extmap_init(&apps->extmap);
    apps->app_count = 0;

    // SD 是热插拔的,启动时的 use_sd 快照会过期,重扫时无条件两边都找。
    // 目录打不开(SD 未插/已拔)时 apps_cfg_scan 返回 0,是安全的空操作。
    int errcnt = apps_cfg_scan(apps, APPS_DIR, APP_SOURCE_NAND);
    errcnt += apps_cfg_scan(apps, APPS_DIR_SD, APP_SOURCE_SD);
    apps_order_load(apps);
    apps_sort_extension_only_last(apps);

    for (int i = 0; i < apps->app_count; i++) {
        if (apps->apps[i].type != APP_TYPE_BACKGROUND)
            continue;
        for (int j = 0; j < bg_count; j++) {
            if (uuid_compare(&apps->apps[i].uuid, &bg_snapshot[j].uuid) &&
                !strcmp(apps->apps[i].usb_mode.id, bg_snapshot[j].mode)) {
                apps->apps[i].pid = bg_snapshot[j].pid;
                bg_snapshot[j].pid = -1;
                break;
            }
        }
    }

    // 拔卡或卸载后，旧进程已不再受 apps[] 的后台定时器管理。
    for (int i = 0; i < bg_count; ++i)
        if (*bg_snapshot[i].mode && bg_snapshot[i].pid > 0)
            kill_app_background(bg_snapshot[i].pid);

    if (errcnt != 0) {
        log_warn("apps_reload: failed to load apps, error count: %d", errcnt);
        ui_warning(UI_WARNING_APP_LOAD_ERROR);
    }

#ifndef APP_RELEASE
    for (int i = 0; i < apps->app_count; i++) {
        apps_cfg_log_entry(&apps->apps[i]);
    }
    apps_extmap_log_entry(&apps->extmap);
#endif

    log_info("==> Apps reloaded! %d apps loaded", apps->app_count);
    pthread_mutex_unlock(&apps->scan_lock);
    return errcnt;
}

void apps_stop_ipc(apps_t *apps) {
#ifndef _WIN32
    if (atomic_exchange(&apps->ipc_running, 0))
        pthread_join(apps->ipc_thread, NULL);
#endif
}

int apps_destroy(apps_t *apps, bool handoff) {
    (void)handoff;
    prts_timer_cancel(apps->bg_app_check_timer);

#ifndef _WIN32
    for (int i = 0; i < apps->app_count; i++) {
        if (apps->apps[i].type == APP_TYPE_BACKGROUND && apps->apps[i].pid != -1) {
#if !EPASS_PLATFORM_F1C && !defined(EPASS_PC_TARGET)
            app_entry_t *app = &apps->apps[i];
            if (handoff && app->keep_running) {
                char uuid[37];
                uuid_format(&app->uuid, uuid);
                if (bg_save(uuid, app->executable_path, app->pid)) continue;
            }
#endif
            kill_app_background(apps->apps[i].pid);
        }
    }
    pid_t pid;
    int status;
    usleep(1 * 1000 * 1000);

    while ((pid = waitpid(-1, &status, WNOHANG)) > 0) {
        if (WIFEXITED(status)) {
            log_info("destory:child process %d exited with status %d", pid, WEXITSTATUS(status));
        }
    }
#endif
    if (apps->parse_log_f)
        fclose(apps->parse_log_f);
    pthread_mutex_destroy(&apps->scan_lock);
    return 0;
}

#ifndef _WIN32
static void write_shell_arg(FILE *file, const char *value)
{
    fputc('\'', file);
    for (; *value; value++) {
        if (*value == '\'') fputs("'\\''", file);
        else fputc(*value, file);
    }
    fputc('\'', file);
}

static int launch_app_foreground(const char *basename, const char *working_dir,
                                 const char *args) {
    if (!basename || !working_dir)
        return -1;

    char exec[PATH_MAX], resolved[PATH_MAX];
    if (snprintf(exec, sizeof(exec), "%s/%s", working_dir, basename) >= (int)sizeof(exec) ||
        !realpath(exec, resolved) || access(resolved, X_OK) != 0) {
        log_error("executable file unavailable: %s", exec);
        return -1;
    }

    FILE *fp = fopen(APPSTART_PATH, "w");
    if (!fp) {
        log_error("unable to write to /tmp/appstart???: %s", strerror(errno));
        return -1;
    }

    fputs("#!/bin/sh\ncd ", fp);
    write_shell_arg(fp, working_dir);
    fputs(" || exit 1\nexec ", fp);
    write_shell_arg(fp, resolved);
    if (args && *args) {
        fputc(' ', fp);
        write_shell_arg(fp, args);
    }
    fputc('\n', fp);
    int failed = ferror(fp) || fflush(fp) != 0 || fsync(fileno(fp)) != 0;
    if (fclose(fp) != 0 || failed) return -1;

    log_info("/tmp/appstart written: %s %s %s", exec, working_dir, args ? args : "");
    app_leave(0, EXITCODE_APPSTART);
    return 0;
}

// return pid/pgid if success, -1 if failed
static int launch_app_background(const char *basename, const char *working_dir,
                                 const char *arg_path) // 单个参数：文件路径
{
    if (!basename || !working_dir)
        return -1;

    char exec_path[PATH_MAX], resolved[PATH_MAX];
    if (snprintf(exec_path, sizeof(exec_path), "%s/%s", working_dir, basename) >= (int)sizeof(exec_path) ||
        !realpath(exec_path, resolved) || access(resolved, X_OK) != 0)
        return -1;

    int report[2];
    if (pipe(report) < 0) return -1;
    if (fcntl(report[1], F_SETFD, FD_CLOEXEC) < 0) {
        close(report[0]);
        close(report[1]);
        return -1;
    }
    pid_t pid = fork();
    if (pid < 0) {
        close(report[0]);
        close(report[1]);
        return -1;
    }

    if (pid == 0) {
        close(report[0]);
#if !EPASS_PLATFORM_F1C && !defined(EPASS_PC_TARGET) && defined(SYS_close_range)
        /* 长驻进程不能继承主界面的文件、设备和锁，错误管道保留到 exec。 */
        syscall(SYS_close_range, 3u, ~0u, CLOSE_RANGE_CLOEXEC);
#endif
        if (setpgid(0, 0) == 0 && chdir(working_dir) == 0)
            execl(resolved, basename, arg_path, (char *)NULL);
        int error = errno;
        while (write(report[1], &error, sizeof(error)) < 0 && errno == EINTR) {}
        _exit(127);
    }

    close(report[1]);
    (void)setpgid(pid, pid);
    int error = 0;
    ssize_t n;
    do n = read(report[0], &error, sizeof(error)); while (n < 0 && errno == EINTR);
    close(report[0]);
    if (n != 0) {
        if (n < 0) kill(pid, SIGKILL);
        while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) {}
        log_error("failed to start %s: %s", resolved, strerror(error ? error : EIO));
        return -1;
    }
    log_info("launched app background: %s,pid: %d", exec_path, pid);
    return pid; // 这个 pid，同时它也是 pgid
}

static int kill_app_background(int pgid) {
    if (pgid <= 0)
        return -1;

    // 先温和退出
    kill(-pgid, SIGTERM);

    const int step_us = 50000;
    for (int waited = 0; waited < APPS_BG_KILL_TIMEOUT_US; waited += step_us) {
        waitpid(pgid, NULL, WNOHANG);
        if (kill(-pgid, 0) == -1 && errno == ESRCH)
            return 0; // 组里已无人
        usleep(step_us);
    }

    log_warn("app background %d did not exit, killing it forcefully", pgid);
    // 还没退出就强杀
    kill(-pgid, SIGKILL);
    return 0;
}
#else // _WIN32：fork/exec/kill 无等价，进程启动整套 stub（仅设备侧需要）
static int launch_app_foreground(const char *basename, const char *working_dir,
                                 const char *args) {
    (void)basename; (void)working_dir; (void)args;
    log_warn("app launch not supported on this platform (Windows)");
    return -1;
}
static int launch_app_background(const char *basename, const char *working_dir,
                                 const char *arg_path) {
    (void)basename; (void)working_dir; (void)arg_path;
    log_warn("app launch not supported on this platform (Windows)");
    return -1;
}
static int kill_app_background(int pgid) {
    (void)pgid;
    return -1;
}
#endif // _WIN32

static bool usb_plugin_available(const apps_t *apps, const app_entry_t *app)
{
#ifdef _WIN32
    return false;
#else
    const usb_plugin_t *mode = &app->usb_mode;
    if (!mode->id[0] || (mode->requires_bmc_hci && access(APP_BMC_HCI_PATH, R_OK | W_OK)))
        return false;
    // 同 ID 的不同包无法通过 status 区分。拒绝冲突，以免目录顺序改变后启动另一应用。
    for (int i = 0; i < apps->app_count; ++i)
        if (app != &apps->apps[i] && !strcmp(mode->id, apps->apps[i].usb_mode.id)) return false;
    char dir[PATH_MAX], executable[PATH_MAX];
    if (!realpath(app->app_dir, dir) || !realpath(app->executable_path, executable)) return false;
    size_t n = strlen(dir);
    return !strncmp(dir, executable, n) && executable[n] == '/' &&
           path_is_file(executable) && file_exists_executable(executable);
#endif
}

int apps_usb_plugins(apps_t *apps, usb_plugin_t *out, int capacity)
{
    int count = 0;
    if (!apps || !out) return 0;
    for (int i = 0; i < apps->app_count && count < capacity; ++i)
        if (usb_plugin_available(apps, &apps->apps[i]))
            out[count++] = apps->apps[i].usb_mode;
    return count;
}

int apps_launch_usb_plugin(apps_t *apps, const usb_plugin_t *plugin)
{
    if (!apps || !plugin) return -1;
    for (int i = 0; i < apps->app_count; ++i) {
        app_entry_t *app = &apps->apps[i];
        if (!uuid_compare(&app->uuid, &plugin->uuid) || strcmp(app->usb_mode.id, plugin->id) ||
            !usb_plugin_available(apps, app)) continue;
        // 保留包内子目录；不能像普通应用一样只取最后一个路径分量。
        const char *entry = app->executable_path + strlen(app->app_dir);
        if (*entry == '/') ++entry;
        if (app->type == APP_TYPE_FOREGROUND)
            return launch_app_foreground(entry, app->app_dir, "--usb");
        if (app->type != APP_TYPE_BACKGROUND) return -1;
        apps_bg_app_check_timer_cb(apps, false);
        if (app->pid > 0) return -1;
        int pid = launch_app_background(entry, app->app_dir, "--usb");
        if (pid <= 0) return -1;
        app->pid = pid;
        return 0;
    }
    return -1;
}

int apps_try_launch_by_file(apps_t *apps, const char *working_dir,
                            const char *basename) {
    if (!working_dir || !basename)
        return -1;

    char ext[10];
    // 提取文件扩展名
    const char *dot = strrchr(basename, '.');
    if (dot && *(dot + 1) != '\0') {
        strncpy(ext, dot, sizeof(ext) - 1);
        ext[sizeof(ext) - 1] = '\0';
    } else {
        ext[0] = '\0';
    }

    if (ext[0] == '\0') {
        log_info("no extension found, launch app foreground: %s", basename);
        return launch_app_foreground(basename, working_dir, NULL);
    }

    app_entry_t *app = NULL;
    apps_extmap_get(&apps->extmap, ext, &app);
    if (!app) {
        log_info("no extension found, launch app foreground: %s", basename);
        return launch_app_foreground(basename, working_dir, NULL);
    }

    const char *app_basename = path_basename(app->executable_path);
    if (!app_basename) {
        log_error("unable to get basename of %s", app->executable_path);
        return -1;
    }
    char joined[PATH_MAX], file_full_path[PATH_MAX];
    if (snprintf(joined, sizeof(joined), "%s/%s", working_dir, basename) >= (int)sizeof(joined) ||
        !realpath(joined, file_full_path) || !file_exists_readable(file_full_path)) {
        log_error("file not found: %s", joined);
        return -1;
    }

    if (app->type == APP_TYPE_BACKGROUND) {
        log_info("launch app foreground: %s,file: %s", app->executable_path,
                file_full_path);

        if(app->pid != -1){
            ui_warning(UI_WARNING_APP_ALREADY_RUNNING);
            return -1;
        }
        
        int pid = launch_app_background(app_basename, app->app_dir, file_full_path);
        if (pid > 0) {
            app->pid = pid;
            return 0;
        } 
        else {
            log_error("failed to launch app background: %s", app->executable_path);
            return -1;
        }
    }
    log_info("launch app foreground: %s,file: %s", app->executable_path,
            file_full_path);
    return launch_app_foreground(app_basename, app->app_dir, file_full_path);
}

int apps_try_launch_by_index(apps_t *apps, int index) {
    if (index < 0 || index >= apps->app_count)
        return -1;
    app_entry_t *app = &apps->apps[index];
    if (app->usb_mode.hide_from_apps || app->type == APP_TYPE_FOREGROUND_EXTENSION_ONLY) {
        return -1;
    } else if (app->type == APP_TYPE_FOREGROUND) {
        return launch_app_foreground(path_basename(app->executable_path), app->app_dir, NULL);
    }
    return -1;
}

bool apps_start_background(app_entry_t *app)
{
    if (app->usb_mode.hide_from_apps || app->type != APP_TYPE_BACKGROUND) return false;
    if (app->pid > 0) return true;
    int pid = launch_app_background(path_basename(app->executable_path), app->app_dir, NULL);
    if (pid <= 0) {
        log_error("failed to launch app background: %s", app->executable_path);
        return false;
    }
    app->pid = pid;
    return true;
}

int apps_toggle_bg_app_by_index(apps_t *apps, int index) {
    if (index < 0 || index >= apps->app_count)
        return -1;
    app_entry_t *app = &apps->apps[index];
    if (app->usb_mode.hide_from_apps || app->type != APP_TYPE_BACKGROUND)
        return -1;
    if (app->pid <= 0) return apps_start_background(app) ? 0 : -1;
    return kill_app_background(app->pid);
}
