#include "render/video_d1s_buffers.h"
#include "config.h"

#include <assert.h>
#include <stdio.h>

static void check_plan(struct srgnvdec_stream_info info)
{
    struct video_d1s_buffers plan = {0};
    unsigned output = info.codec == SRGNVDEC_STREAM_CODEC_H264 ?
        VDEC_OUTPUT_BUF_SIZE : VDEC_OUTPUT_BUF_SIZE_H265;
    uint64_t minimum;
    assert(!srgnvdec_d1s_estimate_dma_bytes(&info, info.capture_floor, VDEC_OUTPUT_BUF_COUNT,
                                            output, 0, &minimum));
    assert(!video_d1s_plan_buffers(&info, output, false, 8, 0, UINT64_MAX, &plan));
    assert(plan.smooth == 8 && plan.pp == 0 && plan.capture == 17);

    uint64_t available = minimum + VDEC_RAM_RESERVE_D1S;
    assert(!video_d1s_plan_buffers(&info, output, false, 8, 0, available, &plan));
    assert(plan.smooth == 0 && plan.capture == info.capture_floor && plan.bytes == minimum);
    assert(video_d1s_plan_buffers(&info, output, false, 8, 0, available - 1, &plan)
           == SRGNVDEC_STREAM_LIMIT);
    assert(video_d1s_plan_buffers(&info, output, false, 0, 0, 0, &plan)
           == SRGNVDEC_STREAM_LIMIT);

    assert(!video_d1s_plan_buffers(&info, output, true, 8, VDEC_CAPTURE_NV12_BUDGET_OVERLAY_D1S,
                                   UINT64_MAX, &plan));
    assert(plan.capture >= info.capture_floor && plan.pp == MP_PP_HOLD + plan.smooth + (plan.smooth != 0));
    assert(plan.capture + plan.pp <= 11);
    info.max_au_size = output + 1;
    assert(video_d1s_plan_buffers(&info, output, false, 0, 0, UINT64_MAX, &plan)
           == SRGNVDEC_STREAM_LIMIT);
    info.max_au_size = output;
    info.coded_width = 1920;
    info.coded_height = 1088;
    assert(!video_d1s_plan_buffers(&info, output, false, 0, 0, UINT64_MAX, &plan));
    info.coded_width = 1088;
    info.coded_height = 1920;
    assert(!video_d1s_plan_buffers(&info, output, false, 0, 0, UINT64_MAX, &plan));
    info.coded_width = 1104;
    assert(video_d1s_plan_buffers(&info, output, false, 0, 0, UINT64_MAX, &plan)
           == SRGNVDEC_STREAM_UNSUPPORTED);
    info.coded_width = 1936;
    info.coded_height = 1088;
    assert(video_d1s_plan_buffers(&info, output, false, 0, 0, UINT64_MAX, &plan)
           == SRGNVDEC_STREAM_UNSUPPORTED);
}

int main(void)
{
    struct srgnvdec_stream_info info = {
        .codec = SRGNVDEC_STREAM_CODEC_H264, .coded_width = 720, .coded_height = 1280,
        .capture_buffers = 8, .capture_floor = 7, .mv_bytes_per_capture = 115200,
    };
    check_plan(info);
    info.codec = SRGNVDEC_STREAM_CODEC_H265;
    info.capture_buffers = 9;
    info.mv_bytes_per_capture = 39424;
    check_plan(info);
    puts("D1s playback admission tests passed");
}
