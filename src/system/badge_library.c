#include "badge_library.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

_Static_assert(sizeof(local_badge_t) == 304, "badge records must not contain padding");

bool badge_library_load(badge_library_t *lib)
{
    lib->count = 0;
    lib->ready = false;
    FILE *file = fopen(BADGE_LIBRARY_FILE, "rb");
    if (!file) {
        lib->ready = errno == ENOENT;
        return lib->ready;
    }
    size_t bytes = fread(lib->items, 1, sizeof(lib->items), file);
    bool valid = fgetc(file) == EOF && !ferror(file) && bytes % sizeof(local_badge_t) == 0;
    fclose(file);
    if (!valid) return false;
    int count = bytes / sizeof(local_badge_t);
    for (int i = 0; i < count; ++i) {
        if (!lib->items[i].name[0] || !memchr(lib->items[i].name, 0, sizeof(lib->items[i].name)))
            return false;
    }
    lib->count = count;
    lib->ready = true;
    return true;
}

static bool save(badge_library_t *lib)
{
    if (!lib->ready) return false;
#ifndef EPASS_PC_TARGET
    mkdir("/root/.epass", 0700);
#endif
    mkdir(SP_STORE_DIR, 0700);
    FILE *file = fopen(BADGE_LIBRARY_FILE ".tmp", "wb");
    if (file) {
        size_t n = lib->count;
        bool ok = fwrite(lib->items, sizeof(local_badge_t), n, file) == n &&
                  fflush(file) == 0 && fsync(fileno(file)) == 0;
        if (fclose(file) == 0 && ok && !rename(BADGE_LIBRARY_FILE ".tmp", BADGE_LIBRARY_FILE))
            return true;
        unlink(BADGE_LIBRARY_FILE ".tmp");
    }
    badge_library_load(lib);
    return false;
}

static void copy_art(local_badge_t *item, const streetpass_card_t *card)
{
    streetpass_card_t expanded;
    if (!card->icon_kind) {
        streetpass_set_badge(&expanded, card->preset_id);
        card = &expanded;
    }
    memcpy(item->palette, card->palette, sizeof(item->palette));
    memcpy(item->pixels, card->pixels, sizeof(item->pixels));
}

int badge_library_find(const badge_library_t *lib, const streetpass_card_t *card)
{
    local_badge_t art;
    copy_art(&art, card);
    for (int i = 0; i < lib->count; ++i) {
        if (!memcmp(art.palette, lib->items[i].palette, sizeof(art.palette)) &&
            !memcmp(art.pixels, lib->items[i].pixels, sizeof(art.pixels))) return i;
    }
    return -1;
}

static bool name_used(const badge_library_t *lib, const char *name)
{
    for (int i = 0; i < lib->count; ++i)
        if (!strcmp(lib->items[i].name, name)) return true;
    return false;
}

const char *badge_library_add(badge_library_t *lib, const streetpass_card_t *card, const char *prefix)
{
    if (!lib->ready) return "徽章库读取失败，请重新进入";
    if (badge_library_find(lib, card) >= 0) return NULL;
    if (lib->count == BADGE_CAPACITY) return "徽章库已满，请先删除一枚";
    local_badge_t *item = &lib->items[lib->count];
    memset(item, 0, sizeof(*item));
    copy_art(item, card);
    int number = 1;
    do {
        snprintf(item->name, sizeof(item->name), "%.24s %02d", prefix, number++);
    } while (name_used(lib, item->name));
    ++lib->count;
    return save(lib) ? NULL : "保存失败，请检查存储空间";
}

static bool has(const badge_library_t *lib, int index)
{
    return lib->ready && index >= 0 && index < lib->count;
}

bool badge_library_rename(badge_library_t *lib, int index, const char *name)
{
    if (!has(lib, index) || !name[strspn(name, " ")] || strlen(name) > BADGE_NAME_BYTES) return false;
    if (!strcmp(lib->items[index].name, name)) return true;
    if (name_used(lib, name)) return false;
    memset(lib->items[index].name, 0, sizeof(lib->items[index].name));
    strcpy(lib->items[index].name, name);
    return save(lib);
}

bool badge_library_delete(badge_library_t *lib, int index)
{
    if (!has(lib, index)) return false;
    --lib->count;
    memmove(lib->items + index, lib->items + index + 1, (lib->count - index) * sizeof(local_badge_t));
    return save(lib);
}

bool badge_library_move(badge_library_t *lib, int from, int to)
{
    if (!has(lib, from) || !has(lib, to)) return false;
    if (from == to) return true;
    local_badge_t item = lib->items[from];
    if (from < to)
        memmove(lib->items + from, lib->items + from + 1, (to - from) * sizeof(item));
    else
        memmove(lib->items + to + 1, lib->items + to, (from - to) * sizeof(item));
    lib->items[to] = item;
    return save(lib);
}

int badge_picker_index(const badge_library_t *lib, const streetpass_card_t *card)
{
    int local = badge_library_find(lib, card);
    if (local >= 0) return local;
    return lib->count + 1 + streetpass_badge_index(card);
}

void badge_picker_apply(const badge_library_t *lib, int index, streetpass_card_t *card)
{
    if (index < 0 || index > lib->count + streetpass_preset_count()) return;
    if (index == lib->count) {
        streetpass_set_badge(card, 0);
        memset(card->pixels, 0, sizeof(card->pixels));
    } else if (index < lib->count) {
        card->icon_kind = 1;
        memcpy(card->palette, lib->items[index].palette, sizeof(card->palette));
        memcpy(card->pixels, lib->items[index].pixels, sizeof(card->pixels));
    } else {
        card->preset_id = index - lib->count - 1;
        streetpass_set_badge(card, card->preset_id);
        card->icon_kind = 0;
    }
}
