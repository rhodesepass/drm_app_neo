#pragma once

#include <srgnvdec/stream.h>

struct video_d1s_buffers {
    unsigned capture, pp, smooth;
    uint64_t bytes;
};

int video_d1s_plan_buffers(const struct srgnvdec_stream_info *info,
                           unsigned output_size, bool transform, unsigned smooth,
                           uint64_t nv12_budget, uint64_t available,
                           struct video_d1s_buffers *plan);
