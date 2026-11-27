#include "spine_span_rvv.h"
#include <riscv_th_vector.h>

void spine_c8_span_rvv(const spine_c8_raster_t *r, uint8_t *dst, int count,
                       int32_t u, int32_t v, int32_t du, int32_t dv) {
    const uint8_t *texture = r->texture, *map = r->map;
    const uint8_t *opaque = r->opaque, *blend_table = r->blend;
    uint32_t width = r->texture_width;
    uint32_t tu = (uint32_t)u, tv = (uint32_t)v;
    while (count > 0) {
        size_t vl = __riscv_vsetvl_e32m2((size_t)count);
        vuint32m2_t lane = __riscv_vid_v_u32m2(vl);
        vuint32m2_t uv = __riscv_vadd_vx_u32m2(
            __riscv_vmul_vx_u32m2(lane, (uint32_t)du, vl), tu, vl);
        vuint32m2_t vv = __riscv_vadd_vx_u32m2(
            __riscv_vmul_vx_u32m2(lane, (uint32_t)dv, vl), tv, vl);
        vuint32m2_t tx = __riscv_vsrl_vx_u32m2(uv, 16, vl);
        vuint32m2_t ty = __riscv_vsrl_vx_u32m2(vv, 16, vl);
        vuint32m2_t address = __riscv_vadd_vv_u32m2(
            __riscv_vmul_vx_u32m2(ty, width, vl), tx, vl);
        /* intrinsic 的指针类型按 SEW 定义，vlxbu/vlbu/vsb 实际仍读写字节。 */
        vuint32m2_t src = __riscv_th_vlxbu_v_u32m2((const void *)texture, address, vl);
        if (map) src = __riscv_th_vlxbu_v_u32m2((const void *)map, src, vl);
        vuint32m2_t solid = __riscv_th_vlxbu_v_u32m2((const void *)opaque, src, vl);
        vbool16_t paint = __riscv_vmsne_vx_u32m2_b16(src, 0, vl);
        vbool16_t translucent = __riscv_vmand_mm_b16(
            __riscv_vmseq_vx_u32m2_b16(solid, 0, vl), paint, vl);
        vuint32m2_t result = src;
        if (__riscv_vcpop_m_b16(translucent, vl)) {
            vuint32m2_t old = __riscv_th_vlbu_v_u32m2((const void *)dst, vl);
            vbool16_t blend = __riscv_vmand_mm_b16(
                translucent, __riscv_vmsne_vx_u32m2_b16(old, 0, vl), vl);
            vuint32m2_t bi = __riscv_vor_vv_u32m2(__riscv_vsll_vx_u32m2(src, 8, vl), old, vl);
            result = __riscv_th_vlxbu_v_u32m2_tumu(
                blend, src, (const void *)blend_table, bi, vl);
        }
        __riscv_th_vsb_v_u32m2_m(paint, (void *)dst, result, vl);
        count -= (int)vl;
        dst += vl;
        tu += (uint32_t)du*(uint32_t)vl;
        tv += (uint32_t)dv*(uint32_t)vl;
    }
}
