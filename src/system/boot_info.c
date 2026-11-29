#include "boot_info.h"

#include <stdio.h>
#include <string.h>

static void read_value(const char *path, char *value, size_t capacity)
{
    FILE *file = fopen(path, "r");
    size_t length = 0;
    if (file != NULL) {
        length = fread(value, 1, capacity - 1, file);
        if (ferror(file)) length = 0;
        fclose(file);
    }
    value[length] = '\0';
    value[strcspn(value, "\r\n")] = '\0';
}

void boot_info_load(boot_info_t *info)
{
    read_value("/proc/device-tree/model", info->model, sizeof(info->model));
    read_value("/proc/cmdline", info->cmdline, sizeof(info->cmdline));
}
