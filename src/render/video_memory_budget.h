#ifndef VIDEO_MEMORY_BUDGET_H
#define VIDEO_MEMORY_BUDGET_H

#include <stdint.h>

uint64_t video_nv12_frame_bytes(unsigned width, unsigned height);

/* limit is the budget's slot capacity, capped at 32. Failure leaves outputs intact. */
int video_limit_nv12_capture(unsigned width, unsigned height, unsigned floor,
                             uint64_t budget_bytes, unsigned *base,
                             unsigned *smooth, unsigned *limit);

unsigned video_hevc_output_size(unsigned max_au, unsigned ceiling);

#endif
