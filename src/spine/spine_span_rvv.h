#pragma once

#include "spine_raster.h"

/* 调用方已证明整行 UV 在图集内且可用 int32 表示。 */
void spine_c8_span_rvv(const spine_c8_raster_t *r, uint8_t *dst, int count,
                       int32_t u, int32_t v, int32_t du, int32_t dv);
