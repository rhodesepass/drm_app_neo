#include "screen_applist.h"
#include "screen_catalog.h"

lv_obj_t *screen_applist_create(void) { return catalog_create(true); }
void screen_applist_tick(void) { catalog_tick(true); }
bool screen_applist_key(uint32_t key) { return catalog_key(true, key); }
