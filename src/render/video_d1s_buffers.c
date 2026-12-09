#include "video_d1s_buffers.h"
#include "video_memory_budget.h"
#include "config.h"

int video_d1s_plan_buffers(const struct srgnvdec_stream_info *info,
                           unsigned output_size, bool transform, unsigned smooth,
                           uint64_t nv12_budget, uint64_t available,
                           struct video_d1s_buffers *plan)
{
    uint64_t frame_bytes = video_nv12_frame_bytes(info->coded_width, info->coded_height);
    unsigned minimum = info->capture_floor;
    unsigned base = info->capture_buffers;
    unsigned preferred_max = (uint64_t)info->coded_width * info->coded_height >=
        VDEC_CAPTURE_LARGE_AREA ? VDEC_CAPTURE_BUF_MAX_LARGE : VDEC_CAPTURE_BUF_MAX_SMALL;

    // D1s 公布的两种编码上限均为 1080p。H.264 的 1080 行可编码为 1088 行。
    if (!frame_bytes || info->coded_width > 1920 || info->coded_height > 1920 ||
        (info->coded_width > 1088 && info->coded_height > 1088))
        return SRGNVDEC_STREAM_UNSUPPORTED;
    if (info->max_au_size > output_size)
        return SRGNVDEC_STREAM_LIMIT;
    if (!minimum || minimum > VDEC_PP_MAX_FRAMES)
        return SRGNVDEC_STREAM_LIMIT;
    if (base > preferred_max)
        base = preferred_max;
    if (base < minimum)
        base = minimum;
    if (smooth > MP_SMOOTH_BUFS_MAX)
        smooth = MP_SMOOTH_BUFS_MAX;
    unsigned slots;
    if (video_limit_nv12_capture(info->coded_width, info->coded_height, minimum, UINT64_MAX,
                                 &base, &smooth, &slots) < 0)
        return SRGNVDEC_STREAM_LIMIT;
    if (nv12_budget && nv12_budget / frame_bytes < slots)
        slots = (unsigned)(nv12_budget / frame_bytes);

    for (;;) {
        unsigned queued = smooth + (smooth != 0);
        unsigned capture = base + queued, pp = 0;
        if (transform) {
            // PP 持有正在显示和待翻页的两帧，解码端仍需满足库的硬下限。
            capture = base > MP_PP_HOLD ? base - MP_PP_HOLD : 0;
            if (capture < info->capture_floor)
                capture = info->capture_floor;
            pp = MP_PP_HOLD + queued;
        }
        if (capture <= VDEC_PP_MAX_FRAMES && pp <= VDEC_PP_MAX_FRAMES) {
            uint64_t bytes;
            int rc = srgnvdec_d1s_estimate_dma_bytes(info, capture, VDEC_OUTPUT_BUF_COUNT,
                                                     output_size, pp, &bytes);
            if (rc < 0)
                return rc;
            *plan = (struct video_d1s_buffers){capture, pp, smooth, bytes};
            if (capture + pp <= slots &&
                available >= VDEC_RAM_RESERVE_D1S &&
                bytes <= available - VDEC_RAM_RESERVE_D1S)
                return 0;
        }
        if (smooth)
            --smooth;
        else if (base > minimum)
            --base;
        else
            return SRGNVDEC_STREAM_LIMIT;
    }
}
