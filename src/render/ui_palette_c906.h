#pragma once

#ifndef EPASS_C8_USE_THEAD_VECTOR
#if defined(__riscv_xtheadvector) && defined(__has_include)
#if __has_include(<riscv_th_vector.h>)
#define EPASS_C8_USE_THEAD_VECTOR 1
#endif
#endif
#endif
#ifndef EPASS_C8_USE_THEAD_VECTOR
#define EPASS_C8_USE_THEAD_VECTOR 0
#endif

#if EPASS_C8_USE_THEAD_VECTOR
#include <riscv_th_vector.h>
#include <stdint.h>

static inline int c906_run_end(const uint32_t *src, int count, uint32_t pixel)
{
    /* 字形边缘常见 1–3 像素短段，这些段不需要设置向量长度。 */
    if (count < 2 || src[1] != pixel) return 1;
    if (count < 3 || src[2] != pixel) return 2;
    if (count < 4 || src[3] != pixel) return 3;
    int i = 4;
    while (i < count) {
        size_t vl = __riscv_vsetvl_e32m8(count - i);
        vuint32m8_t values = __riscv_vle32_v_u32m8(src + i, vl);
        vbool4_t different = __riscv_vmsne_vx_u32m8_b4(values, pixel, vl);
        long first = __riscv_vfirst_m_b4(different, vl);
        if (first >= 0) return i + (int)first;
        i += (int)vl;
    }
    return i;
}

static inline vuint32m4_t c906_channel_delta(vuint32m4_t colors, unsigned shift,
                                             unsigned component, size_t vl)
{
    colors = __riscv_vsrl_vx_u32m4(colors, shift, vl);
    colors = __riscv_vand_vx_u32m4(colors, 255, vl);
    return __riscv_vsub_vx_u32m4(colors, component, vl);
}

static inline unsigned c906_nearest(const uint32_t *palette, unsigned count,
                                    uint32_t pixel, unsigned candidate)
{
    vuint32m1_t best = __riscv_vmv_s_x_u32m1(candidate, 1);
    for (unsigned i = 1; i < count;) {
        size_t vl = __riscv_vsetvl_e32m4(count - i);
        vuint32m4_t colors = __riscv_vle32_v_u32m4(palette + i, vl);
        vuint32m4_t da = c906_channel_delta(colors, 24, pixel >> 24, vl);
        vuint32m4_t dr = c906_channel_delta(colors, 16, (pixel >> 16) & 255, vl);
        vuint32m4_t dg = c906_channel_delta(colors, 8, (pixel >> 8) & 255, vl);
        vuint32m4_t db = c906_channel_delta(colors, 0, pixel & 255, vl);
        da = __riscv_vsll_vx_u32m4(da, 1, vl);
        vuint32m4_t score = __riscv_vmul_vv_u32m4(da, da, vl);
        score = __riscv_vmacc_vv_u32m4(score, dr, dr, vl);
        score = __riscv_vmacc_vv_u32m4(score, dg, dg, vl);
        score = __riscv_vmacc_vv_u32m4(score, dg, dg, vl);
        score = __riscv_vmacc_vv_u32m4(score, db, db, vl);
        /* 距离相等时按调色板顺序取最小索引。 */
        vuint32m4_t idx = __riscv_vadd_vx_u32m4(__riscv_vid_v_u32m4(vl), i, vl);
        score = __riscv_vor_vv_u32m4(__riscv_vsll_vx_u32m4(score, 8, vl), idx, vl);
        best = __riscv_vredminu_vs_u32m4_u32m1(score, best, vl);
        i += (unsigned)vl;
    }
    return __riscv_vmv_x_s_u32m1_u32(best);
}
#endif
