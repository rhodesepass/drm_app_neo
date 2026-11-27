#include "spine_raster.h"
#include <math.h>
#include <stddef.h>
#if EPASS_SPINE_USE_RVV
#include "spine_span_rvv.h"
#include <asm/hwprobe.h>
#include <asm/vendor/thead.h>
#include <linux/prctl.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

int spine_c8_rvv_available(void) {
#if EPASS_SPINE_USE_RVV
    struct riscv_hwprobe p={.key=RISCV_HWPROBE_KEY_VENDOR_EXT_THEAD_0};
    if (syscall(__NR_riscv_hwprobe,&p,1,0,NULL,0) || p.key<0 ||
        !(p.value & RISCV_HWPROBE_VENDOR_EXT_XTHEADVECTOR)) return 0;
    long policy=syscall(__NR_prctl,PR_RISCV_V_GET_CONTROL,0,0,0,0);
    return policy>=0 && (policy & PR_RISCV_V_VSTATE_CTRL_CUR_MASK)==PR_RISCV_V_VSTATE_CTRL_ON;
#else
    return 0;
#endif
}

static int ceil_clip(double x, int limit) {
    if (x <= 0) return 0;
    if (x >= limit) return limit;
    int value = (int)x;
    return value+(x>value);
}

typedef struct {
    double x0, y0, dx, dy, step, x;
} edge_t;

static edge_t edge_start(const spine_c8_vertex_t *a, const spine_c8_vertex_t *b, int row) {
    edge_t e={.x0=a->x,.y0=a->y,.dx=(double)b->x-a->x,.dy=(double)b->y-a->y};
    e.step=e.dx/e.dy;
    e.x=e.x0+(row+.5-e.y0)*e.step;
    return e;
}

static int edge_pixel(const edge_t *e, int row, int width) {
    int x=ceil_clip(e->x-.5,width);
    // 步进可能跨过恰好落在像素中心的共享边；用原边方程校正，避免透明接缝重复混合。
    double value=e->dy*(x+.5-e->x0)-e->dx*(row+.5-e->y0);
    while (x>0 && value>=e->dy) { x--; value-=e->dy; }
    while (x<width && value<0) { x++; value+=e->dy; }
    return x;
}

static int fixed16(double x, int64_t *out) {
    x *= 65536.0;
    // 给最长 4096 像素跨度的乘加留余量，异常 UV 走浮点钳制路径。
    if (!isfinite(x) || fabs(x) >= 0x1p48) return 0;
    *out = (int64_t)(x+(x<0 ? -.5 : .5));
    return 1;
}

static inline void blend_pixel(const spine_c8_raster_t *r, uint8_t *dst, uint8_t src) {
    if (!src) return;
    if (r->opaque[src] || !*dst) *dst = src;
    else *dst = r->blend[(unsigned)src*256+*dst];
}

static void span_in_bounds(const spine_c8_raster_t *r, uint8_t *dst, int count,
                           int32_t u, int32_t v, int32_t du, int32_t dv) {
    const uint8_t *tex = r->texture, *map = r->map;
    int width = r->texture_width;
    if (!map) {
        for (int i=0;i<count;i++,u+=du,v+=dv)
            blend_pixel(r,dst+i,tex[(v>>16)*width+(u>>16)]);
    } else {
        for (int i=0;i<count;i++,u+=du,v+=dv)
            blend_pixel(r,dst+i,map[tex[(v>>16)*width+(u>>16)]]);
    }
}

static void span_clamped(const spine_c8_raster_t *r, uint8_t *dst, int count,
                         int64_t u, int64_t v, int64_t du, int64_t dv) {
    for (int i=0;i<count;i++,u+=du,v+=dv) {
        int x = u <= 0 ? 0 : u >= ((int64_t)r->texture_width<<16) ? r->texture_width-1 : (int)(u>>16);
        int y = v <= 0 ? 0 : v >= ((int64_t)r->texture_height<<16) ? r->texture_height-1 : (int)(v>>16);
        uint8_t src = r->texture[y*r->texture_width+x];
        if (r->map) src = r->map[src];
        blend_pixel(r,dst+i,src);
    }
}

static void span_wide(const spine_c8_raster_t *r, uint8_t *dst, int count,
                      double u, double v, double du, double dv) {
    for (int i=0;i<count;i++,u+=du,v+=dv) {
        int x = u <= 0 ? 0 : u >= r->texture_width ? r->texture_width-1 : (int)u;
        int y = v <= 0 ? 0 : v >= r->texture_height ? r->texture_height-1 : (int)v;
        uint8_t src = r->texture[y*r->texture_width+x];
        if (r->map) src = r->map[src];
        blend_pixel(r,dst+i,src);
    }
}

static void draw_half(spine_c8_raster_t *r, const spine_c8_vertex_t *origin,
                      const spine_c8_vertex_t *long_end,
                      const spine_c8_vertex_t *short_start, const spine_c8_vertex_t *short_end,
                      int top, int bottom, double ux, double uy, double vx, double vy,
                      int fixed_steps, int64_t du, int64_t dv) {
    double y = top+.5;
    edge_t le=edge_start(origin,long_end,top), se=edge_start(short_start,short_end,top);
    double row_u = origin->u+ux*(.5-origin->x)+uy*(y-origin->y);
    double row_v = origin->v+vx*(.5-origin->x)+vy*(y-origin->y);
    for (int row=top;row<bottom;row++,le.x+=le.step,se.x+=se.step,row_u+=uy,row_v+=vy) {
        int left=edge_pixel(&le,row,r->width), right=edge_pixel(&se,row,r->width);
        if (left>right) { int tmp=left; left=right; right=tmp; }
        if (left >= right) continue;
        int count = right-left;
        uint8_t *dst = r->pixels+(size_t)row*r->pitch+left;
        double start_u = row_u+ux*left, start_v = row_v+vx*left;
        int64_t u,v;
        r->spans++; r->samples += count;
        if (!fixed_steps || !fixed16(start_u,&u) || !fixed16(start_v,&v)) {
            span_wide(r,dst,count,start_u,start_v,ux,vx);
            continue;
        }
        int64_t end_u = u+(count-1)*du, end_v = v+(count-1)*dv;
        int64_t max_u = (int64_t)r->texture_width<<16, max_v = (int64_t)r->texture_height<<16;
        if (u>=0 && u<max_u && v>=0 && v<max_v &&
            end_u>=0 && end_u<max_u && end_v>=0 && end_v<max_v) {
#if EPASS_SPINE_USE_RVV
            if (r->use_rvv && count>=16) {
                spine_c8_span_rvv(r,dst,count,(int32_t)u,(int32_t)v,(int32_t)du,(int32_t)dv);
                r->rvv_spans++;
                continue;
            }
#endif
            // 首尾合法且 UV 线性，整行无需像素级钳制；单像素行不用步进。
            span_in_bounds(r,dst,count,(int32_t)u,(int32_t)v,
                           count>1 ? (int32_t)du : 0,count>1 ? (int32_t)dv : 0);
        } else span_clamped(r,dst,count,u,v,du,dv);
    }
}

void spine_c8_triangle(spine_c8_raster_t *r, const spine_c8_vertex_t vertices[3]) {
    spine_c8_vertex_t v[3] = {vertices[0],vertices[1],vertices[2]};
    for (int i=0;i<3;i++) {
        if (!isfinite(v[i].x) || !isfinite(v[i].y) || !isfinite(v[i].u) || !isfinite(v[i].v) ||
            fabsf(v[i].x)>1e7f || fabsf(v[i].y)>1e7f) return;
        for (int j=i;j>0 && v[j].y<v[j-1].y;j--) {
            spine_c8_vertex_t t=v[j]; v[j]=v[j-1]; v[j-1]=t;
        }
    }
    int top=ceil_clip((double)v[0].y-.5,r->height);
    int middle=ceil_clip((double)v[1].y-.5,r->height);
    int bottom=ceil_clip((double)v[2].y-.5,r->height);
    if (top>=bottom) return;
    double ax=(double)v[1].x-v[0].x, ay=(double)v[1].y-v[0].y;
    double bx=(double)v[2].x-v[0].x, by=(double)v[2].y-v[0].y;
    double det=ax*by-bx*ay;
    if (det==0 || by==0) return;
    double au=(double)v[1].u-v[0].u, av=(double)v[1].v-v[0].v;
    double bu=(double)v[2].u-v[0].u, bv=(double)v[2].v-v[0].v;
    double ux=(au*by-bu*ay)/det, uy=(ax*bu-bx*au)/det;
    double vx=(av*by-bv*ay)/det, vy=(ax*bv-bx*av)/det;
    if (!isfinite(ux) || !isfinite(uy) || !isfinite(vx) || !isfinite(vy)) return;
    int64_t du=0,dv=0;
    int fixed_steps=fixed16(ux,&du) && fixed16(vx,&dv);
    uint64_t before=r->spans;
    if (top<middle && ay!=0)
        draw_half(r,&v[0],&v[2],&v[0],&v[1],top,middle,ux,uy,vx,vy,fixed_steps,du,dv);
    if (middle<bottom && v[2].y!=v[1].y)
        draw_half(r,&v[0],&v[2],&v[1],&v[2],
                  middle,bottom,ux,uy,vx,vy,fixed_steps,du,dv);
    r->triangles++;
    if (r->spans==before) return;
    int left=ceil_clip(fmin(v[0].x,fmin(v[1].x,v[2].x))-.5,r->width);
    int right=ceil_clip(fmax(v[0].x,fmax(v[1].x,v[2].x))-.5,r->width);
    if (r->dirty.w) {
        int old_right=r->dirty.x+r->dirty.w, old_bottom=r->dirty.y+r->dirty.h;
        if (r->dirty.x<left) left=r->dirty.x;
        if (r->dirty.y<top) top=r->dirty.y;
        if (old_right>right) right=old_right;
        if (old_bottom>bottom) bottom=old_bottom;
    }
    r->dirty=(spine_c8_rect_t){left,top,right-left,bottom-top};
}
