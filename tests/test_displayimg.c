#include "ui_screens/ui_backend.h"
#include "ui_screens/ui_services.h"
#include <lvgl/lvgl.h>
#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

// Fail a partially populated scan, after the first allocations have succeeded.
static int grow, copy, read_entry, stat_entry;
void *__real_realloc(void *, size_t);
char *__real_strdup(const char *);
struct dirent *__real_readdir(DIR *);
int __real_stat(const char *, struct stat *);

int __wrap_stat(const char *path, struct stat *st)
{
    if (stat_entry && !--stat_entry) {
        errno = ESTALE;
        return -1;
    }
    return __real_stat(path, st);
}

void *__wrap_realloc(void *p, size_t n)
{
    if (grow && !--grow) return NULL;
    return __real_realloc(p, n);
}

char *__wrap_strdup(const char *s)
{
    if (copy && !--copy) return NULL;
    return __real_strdup(s);
}

struct dirent *__wrap_readdir(DIR *dir)
{
    if (read_entry && !--read_entry) {
        errno = EIO;
        return NULL;
    }
    return __real_readdir(dir);
}

static void check_pages(int count)
{
    bool seen[258] = {0};
    char last[32];
    snprintf(last, sizeof(last), "%d/%d", count, count);
    for (int i = 0; i < count; ++i) {
        const char *path = ui_backend_dispimg_path();
        const char *name = strrchr(path, '/');
        int n = 0;
        assert(name && sscanf(name, "/D%d.jpg", &n) == 1);
        assert(n >= 1 && n <= count && !seen[n]);
        seen[n] = true;
        ui_backend_displayimg_key(LV_KEY_RIGHT);
    }
    assert(!strcmp(ui_backend_dispimg_size(), last));
    printf("verified %s unique entries\n", last);
}

int main(void)
{
    char tmp[] = "/tmp/dispimg-XXXXXX", path[256];
    assert(mkdtemp(tmp) && !chdir(tmp) && !mkdir("dispimg", 0700));
    ui_backend_init(NULL, NULL);
    assert(ui_backend_dispimg_has_warning());
    assert(!mkdir("dispimg/ignore.jpg", 0700));
    for (int i = 1; i <= 257; ++i) {
        snprintf(path, sizeof(path), "dispimg/D%03d.jpg", i);
        FILE *file = fopen(path, "w");
        assert(file && !fclose(file));
        if (i == 127 || i == 128 || i == 129 || i == 257) {
            ui_displayimg_rescan();
            check_pages(i);
        }
    }
    unsigned revision = ui_backend_dispimg_revision();
    const char *last = ui_backend_dispimg_path();
    int *faults[] = {&grow, &copy, &read_entry, &stat_entry};
    for (size_t i = 0; i < sizeof(faults) / sizeof(faults[0]); ++i) {
        *faults[i] = 3;
        ui_displayimg_rescan();
        assert(!*faults[i] && ui_backend_dispimg_revision() == revision);
        assert(ui_backend_dispimg_path() == last);
        assert(!strcmp(ui_backend_dispimg_size(), "257/257"));
        ui_backend_displayimg_key(LV_KEY_LEFT);
        assert(!strcmp(ui_backend_dispimg_size(), "256/257"));
        ui_backend_displayimg_key(LV_KEY_RIGHT);
        assert(ui_backend_dispimg_path() == last);
    }
    assert(!rename("dispimg", "away"));
    ui_displayimg_rescan();
    assert(ui_backend_dispimg_revision() == revision);
    assert(!rename("away", "dispimg"));
    for (int i = 257; i >= 1; --i) {
        snprintf(path, sizeof(path), "dispimg/D%03d.jpg", i);
        assert(!unlink(path));
        if (i == 129) {
            ui_displayimg_rescan();
            check_pages(128);
        }
    }
    snprintf(path, sizeof(path), "dispimg/%0200d.GIF", 1);
    FILE *gif = fopen(path, "w");
    assert(gif && !fclose(gif));
    ui_displayimg_rescan();
    assert(ui_backend_dispimg_is_gif() && strstr(ui_backend_dispimg_path(), path));
    ui_displayimg_force_dispimg("temp.png");
    assert(!ui_backend_dispimg_is_gif());
    ui_backend_displayimg_key(LV_KEY_LEFT);
    assert(ui_backend_dispimg_is_gif());
    assert(!unlink(path) && !rmdir("dispimg/ignore.jpg"));
    ui_displayimg_rescan();
    assert(ui_backend_dispimg_has_warning() && !*ui_backend_dispimg_path());
    assert(!rmdir("dispimg") && !chdir("/") && !rmdir(tmp));
    puts("rescan errors, deletion, GIF, forced image and empty list OK");
    return 0;
}
