#include "render/video_memory_budget.h"

#include <assert.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>

#define MIB (UINT64_C(1024) * 1024)

static void expect_capture(unsigned width, unsigned height, unsigned floor,
                           uint64_t budget, unsigned base, unsigned smooth,
                           unsigned expected_base, unsigned expected_smooth,
                           unsigned expected_limit)
{
    unsigned limit = 99;
    assert(video_limit_nv12_capture(width, height, floor, budget,
                                    &base, &smooth, &limit) == 0);
    assert(base == expected_base);
    assert(smooth == expected_smooth);
    assert(limit == expected_limit);
    assert(base >= floor);
    assert(base + smooth + (smooth != 0) <= limit);
    assert(limit <= 32);
}

static void expect_rejected(unsigned width, unsigned height, unsigned floor,
                            uint64_t budget)
{
    unsigned base = 8, smooth = 8, limit = 99;
    assert(video_limit_nv12_capture(width, height, floor, budget,
                                    &base, &smooth, &limit) == -1);
    assert(base == 8 && smooth == 8 && limit == 99);
}

static void test_capture(void)
{
    const uint64_t native_frame = UINT64_C(736) * 1280 * 3 / 2;
    unsigned base = 8, smooth = 8, limit = 99;

    expect_capture(384, 640, 7, 16 * MIB, 9, 8, 9, 8, 32);
    expect_capture(720, 1280, 7, 16 * MIB, 8, 8, 8, 2, 11);
    // 转场图驻留时，720p H.264 ref4/B2 仍保留 8 个基础槽；较深的参考集可占用储备。
    expect_capture(720, 1280, 8, 16 * MIB, 8, 8, 8, 2, 11);
    expect_capture(720, 1280, 10, 16 * MIB, 8, 8, 10, 0, 11);
    expect_capture(720, 1280, 11, 16 * MIB, 11, 8, 11, 0, 11);
    expect_rejected(720, 1280, 12, 16 * MIB);

    expect_capture(720, 1280, 7, 8 * native_frame, 8, 8, 8, 0, 8);
    expect_capture(720, 1280, 7, 9 * native_frame, 8, 8, 8, 0, 9);
    expect_capture(720, 1280, 7, 10 * native_frame, 8, 8, 8, 1, 10);
    expect_capture(720, 1280, 7, 11 * native_frame, 8, 1, 8, 1, 11);
    expect_capture(720, 1280, 7, 11 * native_frame, 8, 0, 8, 0, 11);
    expect_capture(720, 1280, 7, 7 * native_frame, 8, 8, 7, 0, 7);
    expect_rejected(720, 1280, 7, 7 * native_frame - 1);
    expect_capture(720, 1280, 7, 11 * native_frame, 13, 8, 11, 0, 11);
    expect_capture(720, 1280, 7, 11 * native_frame, 1, 8, 7, 3, 11);
    expect_capture(720, 1280, 7, 11 * native_frame, 0, 0, 7, 0, 11);

    expect_capture(1, 1, 1, 1536, 1, 0, 1, 0, 1);
    expect_rejected(1, 1, 1, 1535);
    expect_capture(33, 33, 1, 6144, 1, 0, 1, 0, 1);
    expect_rejected(33, 33, 1, 6143);
    expect_capture(721, 1281, 1, UINT64_C(736) * 1312 * 3 / 2,
                   1, 0, 1, 0, 1);
    expect_capture(4096, 2304, 1, UINT64_C(4096) * 2304 * 3 / 2,
                   1, 0, 1, 0, 1);
    expect_capture(4096, 2304, 32, UINT64_MAX, 32, 8, 32, 0, 32);
    expect_capture(720, 1280, 7, UINT64_MAX, 8, UINT_MAX, 8, 23, 32);
    expect_capture(720, 1280, 7, UINT64_MAX, UINT_MAX, UINT_MAX, 32, 0, 32);

    expect_rejected(0, 1280, 7, 16 * MIB);
    expect_rejected(720, 0, 7, 16 * MIB);
    expect_rejected(4097, 1280, 7, UINT64_MAX);
    expect_rejected(720, 2305, 7, UINT64_MAX);
    expect_rejected(UINT_MAX, UINT_MAX, 7, UINT64_MAX);
    expect_rejected(720, 1280, 0, 16 * MIB);
    expect_rejected(720, 1280, 33, UINT64_MAX);
    expect_rejected(720, 1280, UINT_MAX, UINT64_MAX);
    expect_rejected(720, 1280, 7, 0);

    assert(video_limit_nv12_capture(720, 1280, 7, 16 * MIB,
                                    NULL, &smooth, &limit) == -1);
    assert(video_limit_nv12_capture(720, 1280, 7, 16 * MIB,
                                    &base, NULL, &limit) == -1);
    assert(video_limit_nv12_capture(720, 1280, 7, 16 * MIB,
                                    &base, &smooth, NULL) == -1);
    assert(video_limit_nv12_capture(720, 1280, 7, 16 * MIB,
                                    &base, &base, &limit) == -1);
    assert(video_limit_nv12_capture(720, 1280, 7, 16 * MIB,
                                    &base, &smooth, &base) == -1);
    assert(video_limit_nv12_capture(720, 1280, 7, 16 * MIB,
                                    &base, &smooth, &smooth) == -1);
    assert(base == 8 && smooth == 8 && limit == 99);
}

static void test_output(void)
{
    const unsigned ceiling = 1024u * 1024u;
    assert(video_hevc_output_size(18871, ceiling) == 128u * 1024u);
    assert(video_hevc_output_size(0, ceiling) == 128u * 1024u);
    assert(video_hevc_output_size(65536, ceiling) == 128u * 1024u);
    assert(video_hevc_output_size(65537, ceiling) == 192u * 1024u);
    assert(video_hevc_output_size(ceiling - 65536, ceiling) == ceiling);
    assert(video_hevc_output_size(ceiling - 65535, ceiling) == ceiling);
    assert(video_hevc_output_size(ceiling, ceiling) == ceiling);
    assert(video_hevc_output_size(ceiling + 1, ceiling) == ceiling);
    assert(video_hevc_output_size(UINT_MAX, ceiling) == ceiling);
    assert(video_hevc_output_size(UINT_MAX - 65536, UINT_MAX) == UINT_MAX);
    assert(video_hevc_output_size(UINT_MAX - 65535, UINT_MAX) == UINT_MAX);
    assert(video_hevc_output_size(65537, 150000) == 150000);
    assert(video_hevc_output_size(0, 65536) == 65536);
    assert(video_hevc_output_size(0, 0) == 0);
}

int main(void)
{
    test_capture();
    test_output();
    puts("video memory budget tests passed");
    return 0;
}
