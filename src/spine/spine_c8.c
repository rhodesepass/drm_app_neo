#include "spine_c8.h"
#include <spine/extension.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <zlib.h>

struct spine_c8 {
    spAtlas *atlas;
    spSkeletonData *data;
    spSkeleton *skeleton;
    spAnimation *animation;
    spAnimation *last_animation, *mix_from;
    float last_seconds, mix_from_seconds, mix_seconds;
    int last_loop, mix_from_loop;
    spSkeletonClipping *clip;
    uint8_t *texture, *pixels, *maps;
    uint32_t *map_keys;
    uint8_t blend[65536], nearest[65536];
    uint32_t palette[256];
    uint8_t opaque[256];
    spine_c8_raster_t raster;
    int tw, th, width, height, capacity, use_rvv;
    float bounds[4], fit, ox, oy, *scratch;
    spine_c8_rect_t previous, dirty, current;
    spine_c8_stats_t *stats;
};

void _spAtlasPage_createTexture(spAtlasPage *page, const char *path) {
    (void)path;
    page->rendererObject = page;
}
void _spAtlasPage_disposeTexture(spAtlasPage *page) { (void)page; }
char *_spUtil_readFile(const char *path, int *length) { return _spReadFile(path, length); }

uint64_t spine_c8_now_us(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

int spine_c8_visit(spSkeleton *s, spSkeletonClipping *clip, float **scratch,
                  int *capacity, spine_c8_triangles_fn draw, void *ctx) {
    static const unsigned short quad[] = {0, 1, 2, 2, 3, 0};
    int result = 0;
    for (int i = 0; i < s->slotsCount; i++) {
        spSlot *slot = s->drawOrder[i];
        spAttachment *a = slot->attachment;
        if (!a || !slot->bone->active) goto next;
        if (a->type == SP_ATTACHMENT_CLIPPING) {
            spSkeletonClipping_clipStart(clip, slot, (spClippingAttachment *)a);
            continue;
        }
        const float *uv;
        const unsigned short *indices;
        spColor color, *ac;
        int length, count;
        if (a->type == SP_ATTACHMENT_REGION) {
            spRegionAttachment *r = (spRegionAttachment *)a;
            length = 8; count = 6; uv = r->uvs; indices = quad; ac = &r->color;
        } else if (a->type == SP_ATTACHMENT_MESH) {
            spMeshAttachment *m = (spMeshAttachment *)a;
            length = m->super.worldVerticesLength;
            count = m->trianglesCount; uv = m->uvs; indices = m->triangles; ac = &m->color;
        } else goto next;
        if (slot->data->blendMode != SP_BLEND_MODE_NORMAL || slot->darkColor) {
            result = -1; break;
        }
        color.r = s->color.r * slot->color.r * ac->r;
        color.g = s->color.g * slot->color.g * ac->g;
        color.b = s->color.b * slot->color.b * ac->b;
        color.a = s->color.a * slot->color.a * ac->a;
        if (color.a <= 0) goto next;
        if (length > *capacity) {
            float *p = realloc(*scratch, (size_t)length * sizeof(float));
            if (!p) { result = -1; break; }
            *scratch = p; *capacity = length;
        }
        if (a->type == SP_ATTACHMENT_REGION)
            spRegionAttachment_computeWorldVertices((spRegionAttachment *)a, slot->bone, *scratch, 0, 2);
        else
            spVertexAttachment_computeWorldVertices((spVertexAttachment *)a, slot, 0, length, *scratch, 0, 2);
        if (spSkeletonClipping_isClipping(clip)) {
            spSkeletonClipping_clipTriangles(clip, *scratch, length, (unsigned short *)indices,
                                             count, (float *)uv, 2);
            draw(ctx, clip->clippedVertices->items, clip->clippedUVs->items,
                 clip->clippedVertices->size / 2, clip->clippedTriangles->items,
                 clip->clippedTriangles->size, &color, slot->data->index);
        } else draw(ctx, *scratch, uv, length / 2, indices, count, &color, slot->data->index);
next:
        spSkeletonClipping_clipEnd(clip, slot);
    }
    spSkeletonClipping_clipEnd2(clip);
    return result;
}

static uint32_t le32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static int read_crc(FILE *f, void *p, size_t n, uLong *crc) {
    if (fread(p, 1, n, f) != n) return -1;
    *crc = crc32(*crc, p, (uInt)n);
    return 0;
}

static int valid_utf8(const char *text, size_t length) {
    const unsigned char *p = (const unsigned char *)text;
    for (size_t i = 0; i < length;) {
        unsigned c = p[i++], value, minimum;
        int continuation;
        if (c < 0x80) continue;
        if (c >= 0xc2 && c <= 0xdf) {
            value = c & 0x1f; minimum = 0x80; continuation = 1;
        } else if (c >= 0xe0 && c <= 0xef) {
            value = c & 0x0f; minimum = 0x800; continuation = 2;
        } else if (c >= 0xf0 && c <= 0xf4) {
            value = c & 0x07; minimum = 0x10000; continuation = 3;
        } else return 0;
        if (length - i < (size_t)continuation) return 0;
        while (continuation--) {
            c = p[i++];
            if ((c & 0xc0) != 0x80) return 0;
            value = (value << 6) | (c & 0x3f);
        }
        if (value < minimum || value > 0x10ffff || (value >= 0xd800 && value <= 0xdfff)) return 0;
    }
    return 1;
}

static int animation_names(char *text, size_t length, char **names) {
    if (memchr(text, '\0', length)) return -1;
    size_t start = 0;
    int count = 0;
    for (size_t i = 0; i <= length; i++) {
        if (i != length && text[i] != '\n') continue;
        size_t n = i - start;
        if (!n || n > 127 || count == 8 || !valid_utf8(text + start, n)) return -1;
        text[i] = '\0';
        for (int j = 0; j < count; j++)
            if (!strcmp(names[j], text + start)) return -1;
        names[count++] = text + start;
        start = i + 1;
    }
    return count;
}

spine_c8_t *spine_c8_open(const char *path, int width, int height, char *error, size_t es) {
    spine_c8_t *s = calloc(1, sizeof(*s));
    FILE *f = fopen(path, "rb");
    uint8_t h[144], pal[1024];
    char *skel = NULL, *atlas = NULL, *name = NULL;
    char *names[8];
    spAnimation *selected[8];
    spSkeletonBinary *reader = NULL;
    const char *why = "invalid or truncated SPC8 package";
    if (!s || !f || width < 1 || height < 1 || width > 4096 || height > 4096) goto fail;
    if (fread(h, 1, sizeof(h), f) != sizeof(h)) goto fail;
    int multiple = !memcmp(h, "SPC8PK02", 8);
    if (!multiple && memcmp(h, "SPC8PK01", 8)) goto fail;
    uint32_t sl = le32(h + 8), al = le32(h + 12), tw = le32(h + 16), th = le32(h + 20), nl = le32(h + 24);
    if (!sl || sl > 16*1024*1024 || !al || al > 1024*1024 || !nl || nl > (multiple ? 1024u : 255u) ||
        !tw || !th || tw > 4096 || th > 4096) goto fail;
    for (int i = 0; i < 4; i++) {
        uint32_t v = le32(h + 28 + i*4);
        memcpy(&s->bounds[i], &v, 4);
        if (!isfinite(s->bounds[i])) goto fail;
    }
    if (s->bounds[2] <= 0 || s->bounds[3] <= 0) goto fail;
    s->tw = tw; s->th = th; s->width = width; s->height = height;
    s->use_rvv=spine_c8_rvv_available();
    if (getenv("EPASS_SPINE_SCALAR")) s->use_rvv=0;
    s->texture = malloc((size_t)tw * th);
    s->pixels = calloc((size_t)width, height);
    skel = malloc(sl); atlas = calloc((size_t)al + 1, 1); name = calloc(nl + 1, 1);
    if (!s->texture || !s->pixels || !skel || !atlas || !name) { why = "out of memory"; goto fail; }
    uLong crc = crc32(0, h, 140);
    if (read_crc(f, pal, 1024, &crc) || read_crc(f, s->blend, 65536, &crc) ||
        read_crc(f, s->nearest, 65536, &crc) || read_crc(f, s->texture, (size_t)tw*th, &crc) ||
        read_crc(f, skel, sl, &crc) || read_crc(f, atlas, al, &crc) || read_crc(f, name, nl, &crc)) goto fail;
    if (crc != le32(h + 140) || fgetc(f) != EOF) { why = "package checksum/size mismatch"; goto fail; }
    names[0] = name;
    int animation_count = multiple ? animation_names(name, nl, names) : 1;
    if (animation_count < 1) { why = "invalid animation list"; goto fail; }
    for (int i = 0; i < 256; i++) {
        s->palette[i] = le32(pal + 4*i);
        s->opaque[i] = (s->palette[i]>>24)==255;
    }
    if (s->palette[0] != 0) goto fail;
    s->atlas = spAtlas_create(atlas, al, "", NULL);
    if (!s->atlas || !s->atlas->pages || s->atlas->pages->next ||
        s->atlas->pages->width != (int)tw || s->atlas->pages->height != (int)th) goto fail;
    reader = spSkeletonBinary_create(s->atlas);
    s->data = spSkeletonBinary_readSkeletonData(reader, (unsigned char *)skel, sl);
    if (!s->data) { why = reader->error ? reader->error : "skeleton parse failed"; goto fail; }
    if (!s->data->version || strncmp(s->data->version, "3.8.", 4)) { why = "requires Spine 3.8"; goto fail; }
    for (int i = 0; i < animation_count; i++) {
        selected[i] = spSkeletonData_findAnimation(s->data, names[i]);
        if (!selected[i]) { why = "animation not found"; goto fail; }
        if (!isfinite(selected[i]->duration) || selected[i]->duration < 0) {
            why = "invalid animation duration"; goto fail;
        }
    }
    // 仅保留包里声明的时间轴，限制 64 MiB 板上的常驻内存。
    for (int i = 0; i < s->data->animationsCount; i++) {
        int keep = 0;
        for (int j = 0; j < animation_count; j++)
            if (s->data->animations[i] == selected[j]) keep = 1;
        if (!keep) spAnimation_dispose(s->data->animations[i]);
    }
    memcpy(s->data->animations, selected, (size_t)animation_count * sizeof(*selected));
    s->data->animationsCount = animation_count;
    s->animation = selected[0];
    s->skeleton = spSkeleton_create(s->data);
    s->clip = spSkeletonClipping_create();
    s->maps = malloc((size_t)s->data->slotsCount * 256);
    s->map_keys = calloc((size_t)s->data->slotsCount, 4);
    if (!s->skeleton || !s->clip || !s->maps || !s->map_keys) { why = "out of memory"; goto fail; }
    spSkeletonBinary_dispose(reader);
    fclose(f); free(skel); free(atlas); free(name);
    return s;
fail:
    if (error && es) snprintf(error, es, "%s: %s", path, why);
    if (reader) spSkeletonBinary_dispose(reader);
    if (f) fclose(f);
    free(skel); free(atlas); free(name); spine_c8_close(s);
    return NULL;
}

void spine_c8_close(spine_c8_t *s) {
    if (!s) return;
    if (s->clip) spSkeletonClipping_dispose(s->clip);
    if (s->skeleton) spSkeleton_dispose(s->skeleton);
    if (s->data) spSkeletonData_dispose(s->data);
    if (s->atlas) spAtlas_dispose(s->atlas);
    free(s->texture); free(s->pixels); free(s->scratch); free(s->maps); free(s->map_keys); free(s);
}

static int byte(float x) { return x <= 0 ? 0 : x >= 1 ? 255 : (int)(x*255 + .5f); }
static uint8_t nearest(spine_c8_t *s, int r, int g, int b, int a) {
    if (!a) return 0;
    unsigned key = (unsigned)(a >> 4) << 12 | (unsigned)((r*a/255) >> 4) << 8 |
                   (unsigned)((g*a/255) >> 4) << 4 | (unsigned)((b*a/255) >> 4);
    return s->nearest[key];
}
static spine_c8_rect_t unite(spine_c8_rect_t a, spine_c8_rect_t b) {
    if (!a.w) return b;
    if (!b.w) return a;
    int right = a.x+a.w > b.x+b.w ? a.x+a.w : b.x+b.w;
    int bottom = a.y+a.h > b.y+b.h ? a.y+a.h : b.y+b.h;
    a.x = a.x < b.x ? a.x : b.x; a.y = a.y < b.y ? a.y : b.y;
    a.w = right-a.x; a.h = bottom-a.y;
    return a;
}

static void raster(void *ctx, const float *xy, const float *uv, int vertices,
                   const unsigned short *indices, int count, const spColor *color, int slot) {
    spine_c8_t *s = ctx;
    int cr = byte(color->r), cg = byte(color->g), cb = byte(color->b), ca = byte(color->a);
    if (!ca) return;
    uint32_t key = (uint32_t)ca << 24 | (uint32_t)cr << 16 | (uint32_t)cg << 8 | cb;
    uint8_t *map = s->maps + slot*256;
    if (key!=UINT32_MAX && s->map_keys[slot] != key) {
        for (int i = 0; i < 256; i++) {
            uint32_t p = s->palette[i];
            map[i] = nearest(s, ((p>>16)&255)*cr/255,
                    ((p>>8)&255)*cg/255, (p&255)*cb/255, (p>>24)*ca/255);
        }
        map[0] = 0; s->map_keys[slot] = key;
    }
    s->raster.map = key==UINT32_MAX ? NULL : map;
    for (int t = 0; t+2 < count; t += 3) {
        spine_c8_vertex_t triangle[3];
        int valid = 1;
        for (int k = 0; k < 3; k++) {
            int i = indices[t+k];
            if (i >= vertices) { valid = 0; break; }
            triangle[k] = (spine_c8_vertex_t){
                (xy[2*i]-s->bounds[0])*s->fit+s->ox,
                (s->bounds[1]+s->bounds[3]-xy[2*i+1])*s->fit+s->oy,
                uv[2*i]*s->tw,uv[2*i+1]*s->th};
        }
        if (!valid) continue;
        spine_c8_triangle(&s->raster,triangle);
    }
}

static void raster_profiled(void *ctx, const float *xy, const float *uv, int vertices,
                            const unsigned short *indices, int count, const spColor *color, int slot) {
    spine_c8_t *s = ctx;
    uint64_t start = spine_c8_now_us();
    raster(ctx, xy, uv, vertices, indices, count, color, slot);
    s->stats->raster_us += spine_c8_now_us()-start;
    s->stats->draw_calls++;
}

int spine_c8_render(spine_c8_t *s, float seconds, int loop, float scale,
                    float offset_x, float offset_y, spine_c8_stats_t *stats) {
    if (!s || !stats || !isfinite(seconds) || seconds < 0 || !isfinite(scale) || scale <= 0 ||
        !isfinite(offset_x) || !isfinite(offset_y)) return -1;
    memset(stats, 0, sizeof(*stats)); s->stats = stats;
    uint64_t start = spine_c8_now_us();
    spSkeleton_setToSetupPose(s->skeleton);
    float alpha = 1;
    if (s->mix_from && seconds < s->mix_seconds) {
        double old_seconds = (double)s->mix_from_seconds + seconds;
        if (s->mix_from_loop && s->mix_from->duration > 0)
            old_seconds = fmod(old_seconds, s->mix_from->duration);
        else if (old_seconds > s->mix_from->duration)
            old_seconds = s->mix_from->duration;
        spAnimation_apply(s->mix_from, s->skeleton, -1, (float)old_seconds, s->mix_from_loop,
                          NULL, NULL, 1, SP_MIX_BLEND_REPLACE, SP_MIX_DIRECTION_IN);
        alpha = seconds / s->mix_seconds;
    } else s->mix_from = NULL;
    spAnimation_apply(s->animation, s->skeleton, -1, seconds, loop, NULL, NULL, alpha,
                      SP_MIX_BLEND_REPLACE, SP_MIX_DIRECTION_IN);
    s->last_animation = s->animation;
    s->last_seconds = seconds;
    s->last_loop = !!loop;
    spSkeleton_updateWorldTransform(s->skeleton);
    stats->pose_us = spine_c8_now_us()-start; start = spine_c8_now_us();
    s->fit = fminf(s->width/s->bounds[2], s->height/s->bounds[3])*scale;
    s->ox = (s->width-s->bounds[2]*s->fit)*.5f+offset_x;
    s->oy = (s->height-s->bounds[3]*s->fit)*.5f+offset_y;
    for (int y = s->previous.y; y < s->previous.y+s->previous.h; y++)
        memset(s->pixels+(size_t)y*s->width+s->previous.x, 0, s->previous.w);
    s->current = (spine_c8_rect_t){0};
    s->raster = (spine_c8_raster_t){.pixels=s->pixels,.width=s->width,.height=s->height,.pitch=s->width,
        .texture=s->texture,.texture_width=s->tw,.texture_height=s->th,.blend=s->blend,.opaque=s->opaque,
        .use_rvv=s->use_rvv};
    uint64_t visit_start = spine_c8_now_us();
    stats->clear_us = visit_start-start;
    int result = spine_c8_visit(s->skeleton, s->clip, &s->scratch, &s->capacity, raster_profiled, s);
    uint64_t visit_us = spine_c8_now_us()-visit_start;
    stats->geometry_us = visit_us > stats->raster_us ? visit_us-stats->raster_us : 0;
    s->current=s->raster.dirty;
    stats->samples=s->raster.samples; stats->triangles=s->raster.triangles; stats->spans=s->raster.spans;
    stats->rvv_spans=s->raster.rvv_spans;
    s->dirty = unite(s->previous, s->current); s->previous = s->current;
    stats->draw_us = spine_c8_now_us()-start;
    return result;
}
const uint8_t *spine_c8_pixels(const spine_c8_t *s) { return s->pixels; }
const uint32_t *spine_c8_palette(const spine_c8_t *s) { return s->palette; }
spine_c8_rect_t spine_c8_dirty(const spine_c8_t *s) { return s->dirty; }
const char *spine_c8_animation(const spine_c8_t *s) { return s->animation->name; }
float spine_c8_duration(const spine_c8_t *s) { return s->animation->duration; }
int spine_c8_animation_count(const spine_c8_t *s) { return s ? s->data->animationsCount : 0; }
const char *spine_c8_animation_name(const spine_c8_t *s, int index) {
    if (!s || index < 0 || index >= s->data->animationsCount) return NULL;
    return s->data->animations[index]->name;
}
float spine_c8_animation_duration(const spine_c8_t *s, const char *name) {
    spAnimation *animation = s && name ? spSkeletonData_findAnimation(s->data, name) : NULL;
    return animation ? animation->duration : -1;
}
int spine_c8_select_animation(spine_c8_t *s, const char *name, float mix_seconds) {
    if (!s || !name || !isfinite(mix_seconds) || mix_seconds < 0) return -1;
    spAnimation *animation = spSkeletonData_findAnimation(s->data, name);
    if (!animation) return -1;
    s->mix_from = mix_seconds > 0 ? s->last_animation : NULL;
    s->mix_from_seconds = s->last_seconds;
    s->mix_from_loop = s->last_loop;
    s->mix_seconds = mix_seconds;
    s->animation = animation;
    return 0;
}
size_t spine_c8_buffer_bytes(const spine_c8_t *s) {
    return sizeof(*s)+(size_t)s->tw*s->th+(size_t)s->width*s->height+
           (size_t)s->data->slotsCount*260+(size_t)s->capacity*sizeof(float);
}
