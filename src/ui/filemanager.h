#pragma once
#include "apps/apps_types.h"

void filemanager_init(apps_t *apps);
void filemanager_enter(void);
void filemanager_leave(void);
bool filemanager_poll(void);
const char *filemanager_path(void);
const char *filemanager_status(void);
int filemanager_count(void);
int filemanager_index(void);
void filemanager_move(int step);
const char *filemanager_name(int index, bool *directory);
bool filemanager_open(void);
bool filemanager_back(void);
