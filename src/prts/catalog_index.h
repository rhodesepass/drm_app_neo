#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "utils/cJSON.h"

typedef struct {
    int fd;
    int wd;
#ifdef _WIN32
    uint64_t file_id;
    uint64_t modified;
#endif
} prts_index_watch_t;

void prts_index_watch_init(prts_index_watch_t *watch, const char *directory);
bool prts_index_watch_changed(prts_index_watch_t *watch, const char *directory);
void prts_index_watch_close(prts_index_watch_t *watch);
cJSON *prts_index_read(const char *filename);
