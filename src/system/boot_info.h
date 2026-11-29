#ifndef BOOT_INFO_H
#define BOOT_INFO_H

typedef struct {
    char model[128];
    char cmdline[4096];
} boot_info_t;

void boot_info_load(boot_info_t *info);

#endif
