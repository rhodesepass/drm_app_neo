#include "prts/catalog_index.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static void put(const char *path, const char *data)
{
    FILE *f = fopen(path, "w"); assert(f);
    assert(fputs(data, f) >= 0 && !fclose(f));
}

int main(void)
{
    char dir[] = "/tmp/epass-index-test-XXXXXX";
    assert(mkdtemp(dir) && !chdir(dir));
    prts_index_watch_t watch;
    prts_index_watch_init(&watch, ".");
    put(".index.tmp", "{\"items\":[]}");
    assert(!rename(".index.tmp", "other.json"));
    assert(!prts_index_watch_changed(&watch, "."));
    assert(!rename("other.json", "catalog.json"));
    assert(prts_index_watch_changed(&watch, "."));
    cJSON *index = prts_index_read("catalog.json"); assert(index); cJSON_Delete(index);
    put(".index.tmp", "{\"items\":{}}");
    assert(!rename(".index.tmp", "catalog.json"));
    assert(prts_index_watch_changed(&watch, ".") && !prts_index_read("catalog.json"));
    assert(!prts_index_watch_changed(&watch, "."));
    prts_index_watch_close(&watch);
    unlink("catalog.json"); chdir("/"); rmdir(dir);
}
