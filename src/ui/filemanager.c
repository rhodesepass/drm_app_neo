#include "ui/filemanager.h"
#include "apps/apps.h"
#include "apps/extmap.h"
#include "utils/compat.h"
#include "utils/log.h"
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include <lvgl/lvgl.h>

#ifndef NAME_MAX
#define NAME_MAX 255
#endif

typedef struct {
    char *name;
    bool directory;
} file_entry_t;

typedef struct {
    file_entry_t *entries;
    int count, capacity, error;
} directory_t;

static apps_t *applications;
static char root[PATH_MAX], current[PATH_MAX], restore_name[NAME_MAX + 1], message[96];
static int selected;
static directory_t listing;
static bool loading;
static uint32_t last_check;

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static atomic_uint generation;
static char *pending;
static bool worker_running, result_ready;
static directory_t result;

static void release(directory_t *dir)
{
    for (int i = 0; i < dir->count; i++) free(dir->entries[i].name);
    free(dir->entries);
    *dir = (directory_t){0};
}

static int compare(const void *left, const void *right)
{
    const file_entry_t *a = left, *b = right;
    if (a->directory != b->directory) return a->directory ? -1 : 1;
    int folded = strcasecmp(a->name, b->name);
    return folded ? folded : strcmp(a->name, b->name);
}

static int join(char *out, size_t size, const char *path, const char *name)
{
    return snprintf(out, size, "%s%s%s", path, !strcmp(path, "/") ? "" : "/", name) < (int)size;
}

static directory_t scan(const char *path, unsigned serial)
{
    directory_t dir = {0};
    DIR *stream = opendir(path);
    if (!stream) { dir.error = errno; return dir; }
    while (serial == atomic_load(&generation)) {
        errno = 0;
        struct dirent *ent = readdir(stream);
        if (!ent) { dir.error = errno; break; }
        if (!strcmp(ent->d_name, ".") || !strcmp(ent->d_name, "..")) continue;
        if (dir.count == dir.capacity) {
            if (dir.capacity > INT_MAX / 2) { dir.error = ENOMEM; break; }
            int capacity = dir.capacity ? dir.capacity * 2 : 32;
            file_entry_t *entries = realloc(dir.entries, (size_t)capacity * sizeof(*entries));
            if (!entries) { dir.error = ENOMEM; break; }
            dir.entries = entries;
            dir.capacity = capacity;
        }
        file_entry_t *entry = &dir.entries[dir.count];
        entry->name = strdup(ent->d_name);
        if (!entry->name) { dir.error = ENOMEM; break; }
#if defined(_DIRENT_HAVE_D_TYPE) || defined(DT_DIR)
        if (ent->d_type != DT_UNKNOWN && ent->d_type != DT_LNK) {
            entry->directory = ent->d_type == DT_DIR;
        } else
#endif
        {
            struct stat st;
            char full[PATH_MAX];
            entry->directory = join(full, sizeof(full), path, ent->d_name) &&
                               stat(full, &st) == 0 && S_ISDIR(st.st_mode);
        }
        dir.count++;
    }
    closedir(stream);
    if (!dir.error && dir.count > 1 && serial == atomic_load(&generation))
        qsort(dir.entries, dir.count, sizeof(*dir.entries), compare);
    return dir;
}

static void *scan_worker(void *unused)
{
    (void)unused;
    pthread_mutex_lock(&lock);
    while (pending) {
        char *path = pending;
        pending = NULL;
        unsigned serial = atomic_load(&generation);
        pthread_mutex_unlock(&lock);
        directory_t found = scan(path, serial);
        free(path);
        pthread_mutex_lock(&lock);
        if (serial == atomic_load(&generation)) {
            result = found;
            result_ready = true;
        } else release(&found);
    }
    worker_running = false;
    pthread_mutex_unlock(&lock);
    return NULL;
}

static void request_scan(void)
{
    release(&listing);
    loading = true;
    message[0] = 0;
    pthread_mutex_lock(&lock);
    atomic_fetch_add(&generation, 1);
    free(pending);
    pending = strdup(current);
    release(&result);
    result_ready = false;
    if (!pending) {
        result.error = ENOMEM;
        result_ready = true;
    } else if (!worker_running) {
        pthread_t thread;
        int error = pthread_create(&thread, NULL, scan_worker, NULL);
        if (!error) {
            pthread_detach(thread);
            worker_running = true;
        } else {
            free(pending);
            pending = NULL;
            result.error = error;
            result_ready = true;
        }
    }
    pthread_mutex_unlock(&lock);
}

void filemanager_init(apps_t *apps)
{
    applications = apps;
#ifdef EPASS_PC_TARGET
    if (!realpath(EPASS_PC_DATA_DIR, root)) snprintf(root, sizeof(root), "%s", EPASS_PC_DATA_DIR);
    strcpy(current, root);
#else
    strcpy(root, "/");
    strcpy(current, "/root");
#endif
    FILE *saved = fopen(FILEMANAGER_LAST_DIR_FILE, "r");
    if (!saved) return;
    char path[PATH_MAX];
    if (fgets(path, sizeof(path), saved)) {
        path[strcspn(path, "\r\n")] = '\0';
        const char *name = !strncmp(path, "A:", 2) ? path + 2 : path;
        char resolved[PATH_MAX];
        size_t n = strlen(root);
        if (realpath(name, resolved) && !strncmp(resolved, root, n) &&
            (n == 1 || !resolved[n] || resolved[n] == '/'))
            strcpy(current, resolved);
    }
    fclose(saved);
}

void filemanager_enter(void)
{
    selected = 0;
    request_scan();
}

void filemanager_leave(void)
{
    if (!current[0]) return;
    if (selected > 0 && selected <= listing.count)
        snprintf(restore_name, sizeof(restore_name), "%s", listing.entries[selected - 1].name);
    pthread_mutex_lock(&lock);
    atomic_fetch_add(&generation, 1);
    free(pending);
    pending = NULL;
    release(&result);
    result_ready = false;
    pthread_mutex_unlock(&lock);
    release(&listing);
    loading = false;
    FILE *saved = fopen(FILEMANAGER_LAST_DIR_FILE, "w");
    if (saved) { fputs(current, saved); fclose(saved); }
}

bool filemanager_poll(void)
{
    if (!loading) {
        if (strcmp(current, root) && lv_tick_elaps(last_check) >= 1500) {
            last_check = lv_tick_get();
            if (!listing.error && access(current, R_OK) != 0) {
                request_scan();
                return true;
            }
        }
        return false;
    }
    pthread_mutex_lock(&lock);
    if (!result_ready) { pthread_mutex_unlock(&lock); return false; }
    listing = result;
    result = (directory_t){0};
    result_ready = false;
    pthread_mutex_unlock(&lock);
    loading = false;
    if (listing.error) {
        int error = listing.error;
        release(&listing);
        listing.error = error;
        snprintf(message, sizeof(message), "%s", error == EACCES ? "没有读取权限" : "无法读取目录");
    }
    selected = 0;
    for (int i = 0; *restore_name && i < listing.count; i++)
        if (!strcmp(restore_name, listing.entries[i].name)) { selected = i + 1; break; }
    restore_name[0] = 0;
    return true;
}

int filemanager_count(void) { return listing.count + 1; }
int filemanager_index(void) { return selected; }
const char *filemanager_path(void)
{
    if (!strcmp(root, "/")) return current;
    return current[strlen(root)] ? current + strlen(root) : "/";
}
const char *filemanager_status(void) { return loading ? "正在读取…" : message; }
const char *filemanager_name(int index, bool *directory)
{
    if (index <= 0 || index > listing.count) {
        *directory = false;
        return index == 0 ? "返回" : "";
    }
    *directory = listing.entries[index - 1].directory;
    return listing.entries[index - 1].name;
}
void filemanager_move(int step)
{
    int next = selected + step;
    if (next >= 0 && next <= listing.count && next != selected) {
        selected = next;
        message[0] = 0;
    }
}

bool filemanager_back(void)
{
    if (!strcmp(current, root)) return false;
    char *slash = strrchr(current, '/');
    if (!slash) return false;
    snprintf(restore_name, sizeof(restore_name), "%s", slash + 1);
    if (slash == current) slash[1] = 0;
    else *slash = 0;
    selected = 0;
    request_scan();
    return true;
}

bool filemanager_open(void)
{
    if (selected == 0 || selected > listing.count) return filemanager_back();
    file_entry_t entry = listing.entries[selected - 1];
    char path[PATH_MAX];
    if (!join(path, sizeof(path), current, entry.name)) {
        snprintf(message, sizeof(message), "路径过长");
        return true;
    }
    if (entry.directory) {
        strcpy(current, path);
        restore_name[0] = 0;
        selected = 0;
        request_scan();
        return true;
    }
    char *ext = strrchr(entry.name, '.');
    app_entry_t *app = NULL;
    if (access(path, R_OK) != 0)
        snprintf(message, sizeof(message), "文件无法读取");
    else if (!ext || !applications || apps_extmap_get(&applications->extmap, ext, &app) || !app) {
        if (ext && ext != entry.name && ext[1] && strlen(ext) < sizeof(applications->extmap.extmap[0].ext))
            snprintf(message, sizeof(message), "没有关联“%s”文件的查看器", ext);
        else
            snprintf(message, sizeof(message), "没有关联的查看器");
    } else if (apps_try_launch_by_file(applications, current, entry.name))
        snprintf(message, sizeof(message), "查看器启动失败");
    else {
        message[0] = 0;
        FILE *saved = fopen(FILEMANAGER_LAST_DIR_FILE, "w");
        if (saved) { fputs(current, saved); fclose(saved); }
    }
    return true;
}
