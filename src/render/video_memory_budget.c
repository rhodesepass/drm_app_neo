#include "video_memory_budget.h"

#include <limits.h>

int video_limit_nv12_capture(unsigned width, unsigned height, unsigned floor,
                             uint64_t budget_bytes, unsigned *base,
                             unsigned *smooth, unsigned *limit)
{
    uint64_t frame_bytes, slots;
    unsigned aligned_width, aligned_height, new_base, new_smooth, room;

    if (!base || !smooth || !limit || base == smooth || base == limit ||
        smooth == limit || !width || !height || width > 4096 || height > 2304 ||
        !floor || floor > 32)
        return -1;

    aligned_width = (width + 31u) & ~31u;
    aligned_height = (height + 31u) & ~31u;
    frame_bytes = (uint64_t)aligned_width * aligned_height * 3u / 2u;
    slots = budget_bytes / frame_bytes;
    if (slots > 32)
        slots = 32;
    if (slots < floor)
        return -1;

    new_base = *base < floor ? floor : *base;
    if (new_base > slots)
        new_base = (unsigned)slots;
    room = (unsigned)slots - new_base;
    new_smooth = room < 2 ? 0 : (*smooth < room ? *smooth : room - 1);

    *base = new_base;
    *smooth = new_smooth;
    *limit = (unsigned)slots;
    return 0;
}

unsigned video_hevc_output_size(unsigned max_au, unsigned ceiling)
{
    const uint64_t quantum = 64u * 1024u;
    uint64_t size = (uint64_t)max_au + quantum;

    if (size > UINT_MAX || size > ceiling)
        return ceiling;
    size = (size + quantum - 1) / quantum * quantum;
    if (size < 2 * quantum)
        size = 2 * quantum;
    return size > UINT_MAX || size > ceiling ? ceiling : (unsigned)size;
}
