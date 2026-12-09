#include <assert.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include "config.h"
#include "render/video_d1s_buffers.h"
#include "render/video_memory_budget.h"
#include <srgnvdec/vdec_v4l2.h>

static unsigned opens, submits;
static bool fail_third;

int __wrap_vdec_open(struct vdec_ctx *v, const struct vdec_codec *codec,
                     const char *video, const char *media, unsigned width,
                     unsigned height, unsigned capture, unsigned output, unsigned size)
{
    (void)codec; (void)video; (void)media; (void)size;
    ++opens;
    v->cap_width = v->cap_bytesperline = (width + 31) & ~31u;
    v->cap_height = (height + 31) & ~31u;
    v->cap_count = capture;
    v->out_count = output;
    return 0;
}

void __wrap_vdec_close(struct vdec_ctx *v)
{
    (void)v;
}

int __wrap_vdec_decode(struct vdec_ctx *v, int slot, uint64_t ts,
                       const uint8_t *nal, unsigned size, void *ctrls)
{
    assert(slot >= 0 && (unsigned)slot < v->cap_count && ts && nal && size && ctrls);
    ++submits;
    return fail_third && submits == 3 ? -1 : 0;
}

static void probe(const char *path)
{
    const struct srgnvdec_stream_info *info;
    struct srgnvdec_stream *stream;
    struct video_d1s_buffers plan = {0};
    opens = submits = 0;
    int rc = srgnvdec_stream_open(&stream, path, &info);
    unsigned refs = 0, floor = 0, sample = 0;
    if (rc)
        goto done;
    refs = info->max_ref_frames;
    floor = info->capture_floor;
    unsigned output_size = info->codec == SRGNVDEC_STREAM_CODEC_H264 ? VDEC_OUTPUT_BUF_SIZE :
        video_hevc_output_size(info->max_au_size, VDEC_OUTPUT_BUF_SIZE_H265);
    /* 解封装后按 32 MiB 可用、转场图驻留，关平滑以比较同一条件下的基础池。 */
    rc = video_d1s_plan_buffers(info, output_size, false, 0,
        VDEC_CAPTURE_NV12_BUDGET_OVERLAY_D1S, UINT64_C(32) << 20, &plan);
    if (rc)
        goto done;
    struct srgnvdec_stream_config config = {
        .video_path = "host-video", .media_path = "host-media",
        .output_buffer_size = output_size, .output_buffers = VDEC_OUTPUT_BUF_COUNT,
        .capture_buffers = plan.capture,
    };
    assert(srgnvdec_stream_start(stream, &config) == 0);
    struct vdec_transform transform = {0};
    assert(srgnvdec_stream_attach_pp(stream, &transform, 0) == 0);
    for (; sample < info->sample_count; ++sample) {
        rc = srgnvdec_stream_decode_sample(stream, sample, NULL, NULL);
        if (rc != SRGNVDEC_STREAM_OK)
            break;
        int slot;
        while ((slot = srgnvdec_stream_next_output(stream, false)) >= 0) {
            struct vdec_frame *f = srgnvdec_stream_frame_acquire(stream, slot);
            assert(f);
            srgnvdec_stream_frame_release(stream, f);
        }
    }
done:
    srgnvdec_stream_close(stream);
    printf("%d %u %u %u %u %u %" PRIu64 "\n", rc, opens, submits, sample,
           refs, floor, plan.bytes);
}

int main(int argc, char **argv)
{
    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--fail-third")) {
            fail_third = true;
            continue;
        }
        probe(argv[i]);
        fail_third = false;
    }
    return 0;
}
