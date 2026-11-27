#include "spine/spine_c8.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static long proc_kib(const char *key) {
    FILE *f = fopen("/proc/self/status", "r");
    char line[256]; long value = -1;
    if (!f) return value;
    while (fgets(line,sizeof(line),f))
        if (!strncmp(line,key,strlen(key))) { sscanf(line+strlen(key),"%ld",&value); break; }
    fclose(f); return value;
}

typedef struct {
    float minx, miny, maxx, maxy;
    unsigned triangles, vertices, draws, max_triangles, max_vertices, max_draws;
} metrics_t;

static void bounds(void *ctx, const float *xy, const float *uv, int vertices,
                   const unsigned short *indices, int count, const spColor *color, int slot) {
    (void)uv; (void)color; (void)slot;
    metrics_t *m = ctx;
    if (!count) return;
    m->draws++; m->triangles += count/3; m->vertices += vertices;
    for (int i = 0; i < count; i++) {
        unsigned k = indices[i];
        if (k >= (unsigned)vertices) continue;
        m->minx = fminf(m->minx, xy[2*k]); m->maxx = fmaxf(m->maxx, xy[2*k]);
        m->miny = fminf(m->miny, xy[2*k+1]); m->maxy = fmaxf(m->maxy, xy[2*k+1]);
    }
}

static void json_string(const char *s) {
    putchar('"');
    for (; *s; s++) {
        unsigned char c = *s;
        if (c == '"' || c == '\\') printf("\\%c", c);
        else if (c < 32) printf("\\u%04x", c);
        else putchar(c);
    }
    putchar('"');
}

static int inspect(const char *skel_path, const char *atlas_path, const char *requested) {
    spAtlas *atlas = spAtlas_createFromFile(atlas_path, NULL);
    if (!atlas || !atlas->pages || atlas->pages->next) { fprintf(stderr, "requires one atlas page\n"); return 1; }
    spSkeletonBinary *reader = spSkeletonBinary_create(atlas);
    spSkeletonData *data = spSkeletonBinary_readSkeletonDataFile(reader, skel_path);
    if (!data) { fprintf(stderr, "%s\n", reader->error); return 1; }
    if (!data->version || strncmp(data->version, "3.8.", 4) || !data->animationsCount) return 1;
    spAnimation *selected = requested ? spSkeletonData_findAnimation(data, requested) : spSkeletonData_findAnimation(data, "idle");
    if (requested && !selected) { fprintf(stderr, "animation not found: %s\n", requested); return 1; }
    if (!requested && !selected) for (int i = 0; i < data->animationsCount; i++)
        if (!strcasecmp(data->animations[i]->name, "idle")) { selected = data->animations[i]; break; }
    if (!selected) {
        selected = data->animations[0];
        for (int i = 1; i < data->animationsCount; i++)
            if (data->animations[i]->duration > selected->duration) selected = data->animations[i];
    }
    spSkeleton *s = spSkeleton_create(data);
    spSkeletonClipping *clip = spSkeletonClipping_create();
    float *scratch = NULL; int capacity = 0;
    printf("{\"version\":"); json_string(data->version);
    printf(",\"bones\":%d,\"slots\":%d,\"ik\":%d,\"animation\":", data->bonesCount, data->slotsCount, data->ikConstraintsCount);
    json_string(selected->name);
    printf(",\"animations\":[");
    for (int a = 0; a < data->animationsCount; a++) {
        spAnimation *anim = data->animations[a];
        metrics_t m = {.minx=INFINITY, .miny=INFINITY, .maxx=-INFINITY, .maxy=-INFINITY};
        int frames = (int)ceilf(anim->duration*60);
        if (frames > 36000) { fprintf(stderr, "animation exceeds 10 minute inspection limit\n"); return 1; }
        for (int frame = 0; frame <= frames; frame++) {
            spSkeleton_setToSetupPose(s);
            spAnimation_apply(anim, s, -1, frame/60.f, 0, NULL, NULL, 1, SP_MIX_BLEND_REPLACE, SP_MIX_DIRECTION_IN);
            spSkeleton_updateWorldTransform(s);
            m.draws = m.vertices = m.triangles = 0;
            if (spine_c8_visit(s, clip, &scratch, &capacity, bounds, &m)) {
                fprintf(stderr, "unsupported blend/two-color or allocation failure\n"); return 1;
            }
            if (m.draws > m.max_draws) m.max_draws = m.draws;
            if (m.vertices > m.max_vertices) m.max_vertices = m.vertices;
            if (m.triangles > m.max_triangles) m.max_triangles = m.triangles;
        }
        if (!isfinite(m.minx)) return 1;
        if (a) putchar(',');
        printf("{\"name\":"); json_string(anim->name);
        printf(",\"duration\":%.6f,\"timelines\":%d,\"max_draws\":%u,\"max_vertices\":%u,\"max_triangles\":%u,\"bounds\":[%.6f,%.6f,%.6f,%.6f]}",
            anim->duration, anim->timelinesCount, m.max_draws, m.max_vertices, m.max_triangles,
            m.minx, m.miny, m.maxx-m.minx, m.maxy-m.miny);
    }
    puts("]}");
    free(scratch); spSkeletonClipping_dispose(clip); spSkeleton_dispose(s);
    spSkeletonData_dispose(data); spSkeletonBinary_dispose(reader); spAtlas_dispose(atlas);
    return 0;
}

static void ppm(const char *path, spine_c8_t *s, int w, int h) {
    FILE *f = fopen(path, "wb");
    if (!f) { perror(path); exit(1); }
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    const uint8_t *px = spine_c8_pixels(s);
    const uint32_t *pal = spine_c8_palette(s);
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        uint32_t c = pal[px[(size_t)y*w+x]];
        unsigned a = c>>24, bg = ((x/24+y/24)&1) ? 72 : 112;
        uint8_t rgb[3];
        for (int k = 0; k < 3; k++) rgb[k] = (((c>>(16-k*8))&255)*a+bg*(255-a)+127)/255;
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
}
static int cmp64(const void *a, const void *b) {
    uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
    return (x>y)-(x<y);
}

static void geometry(void *ctx, const float *xy, const float *uv, int vertices,
                     const unsigned short *indices, int count, const spColor *color, int slot) {
    int *first = ctx;
    if (!*first) putchar(',');
    *first = 0;
    printf("{\"slot\":%d,\"color\":[%.9g,%.9g,%.9g,%.9g],\"xy\":[", slot, color->r,color->g,color->b,color->a);
    for (int i=0;i<vertices*2;i++) printf("%s%.9g",i?",":"",xy[i]);
    printf("],\"uv\":[");
    for (int i=0;i<vertices*2;i++) printf("%s%.9g",i?",":"",uv[i]);
    printf("],\"indices\":[");
    for (int i=0;i<count;i++) printf("%s%u",i?",":"",indices[i]);
    printf("]}");
}

static int scene(int argc, char **argv) {
    if (argc != 6) return 1;
    spAtlas *atlas = spAtlas_createFromFile(argv[3], NULL);
    if (!atlas) return 1;
    spSkeletonBinary *reader = spSkeletonBinary_create(atlas);
    spSkeletonData *data = spSkeletonBinary_readSkeletonDataFile(reader, argv[2]);
    if (!data) return 1;
    spAnimation *anim = spSkeletonData_findAnimation(data, argv[4]);
    if (!anim) return 1;
    spSkeleton *s = spSkeleton_create(data);
    spSkeletonClipping *clip = spSkeletonClipping_create();
    float *scratch = NULL; int capacity = 0, first = 1;
    spAnimation_apply(anim,s,-1,strtof(argv[5],NULL),1,NULL,NULL,1,SP_MIX_BLEND_REPLACE,SP_MIX_DIRECTION_IN);
    spSkeleton_updateWorldTransform(s);
    putchar('[');
    int result = spine_c8_visit(s,clip,&scratch,&capacity,geometry,&first);
    puts("]");
    free(scratch); spSkeletonClipping_dispose(clip); spSkeleton_dispose(s);
    spSkeletonData_dispose(data); spSkeletonBinary_dispose(reader); spAtlas_dispose(atlas);
    return result ? 1 : 0;
}

static int list_package(const char *path) {
    char error[512];
    spine_c8_t *s = spine_c8_open(path, 360, 640, error, sizeof(error));
    if (!s) { fprintf(stderr, "%s\n", error); return 1; }
    printf("{\"animation\":"); json_string(spine_c8_animation(s));
    printf(",\"animations\":[");
    int count = spine_c8_animation_count(s);
    for (int i = 0; i < count; i++) {
        const char *name = spine_c8_animation_name(s, i);
        if (i) putchar(',');
        printf("{\"name\":"); json_string(name);
        printf(",\"duration\":%.6f}", spine_c8_animation_duration(s, name));
    }
    printf("],\"buffer_bytes\":%zu,\"rss_kib\":%ld,\"hwm_kib\":%ld}\n",
           spine_c8_buffer_bytes(s), proc_kib("VmRSS:"), proc_kib("VmHWM:"));
    spine_c8_close(s);
    return 0;
}

static int switch_cycle(const char *path, int cycles, float scale) {
    char error[512];
    if (cycles < 1 || cycles > 1000) return 1;
    spine_c8_t *s = spine_c8_open(path, 720, 1280, error, sizeof(error));
    if (!s) { fprintf(stderr, "%s\n", error); return 1; }
    int result = 1, count = spine_c8_animation_count(s);
    const char *initial = spine_c8_animation(s);
    const uint8_t *pixels = spine_c8_pixels(s);
    const uint32_t *palette = spine_c8_palette(s);
    uint8_t *reference = malloc(720 * 1280);
    spine_c8_stats_t st;
    if (!reference || count < 1) goto out;
    for (int i = 0; i < count; i++) {
        const char *name = spine_c8_animation_name(s, i);
        float duration = spine_c8_animation_duration(s, name);
        if (spine_c8_select_animation(s, name, 0) || duration < 0) goto out;
        for (int j = 0; j < 3; j++)
            if (spine_c8_render(s, duration * j / 2, 0, scale, 0, 0, &st)) goto out;
    }
    if (spine_c8_select_animation(s, initial, 0) ||
        spine_c8_render(s, 0, 0, scale, 0, 0, &st)) goto out;
    memcpy(reference, pixels, 720 * 1280);
    size_t buffer_bytes = spine_c8_buffer_bytes(s);
    long rss_before = proc_kib("VmRSS:");
    for (int cycle = 0; cycle < cycles; cycle++) {
        for (int i = 0; i < count; i++) {
            const char *name = spine_c8_animation_name(s, i);
            float duration = spine_c8_animation_duration(s, name);
            if (spine_c8_select_animation(s, name, cycle & 1 ? .2f : 0) ||
                strcmp(spine_c8_animation(s), name) ||
                fabsf(spine_c8_duration(s) - duration) > .00001f) goto out;
            for (int j = 0; j < 3; j++)
                if (spine_c8_render(s, duration * j / 2, 0, scale, 0, 0, &st)) goto out;
            if (spine_c8_select_animation(s, "__probe_missing_animation__", 0) == 0 ||
                spine_c8_animation_duration(s, "__probe_missing_animation__") != -1 ||
                strcmp(spine_c8_animation(s), name)) goto out;
        }
        if (spine_c8_select_animation(s, initial, 0) ||
            spine_c8_render(s, 0, 0, scale, 0, 0, &st) ||
            memcmp(reference, spine_c8_pixels(s), 720 * 1280) ||
            pixels != spine_c8_pixels(s) || palette != spine_c8_palette(s) ||
            buffer_bytes != spine_c8_buffer_bytes(s) ||
            count != spine_c8_animation_count(s)) goto out;
    }
    printf("{\"cycles\":%d,\"animations\":%d,\"stable_buffers\":true,"
           "\"stable_default_frame\":true,\"missing_animation_rejected\":true,"
           "\"buffer_bytes\":%zu,\"rss_before_kib\":%ld,\"rss_after_kib\":%ld,\"hwm_kib\":%ld}\n",
           cycles, count, buffer_bytes, rss_before, proc_kib("VmRSS:"), proc_kib("VmHWM:"));
    result = 0;
out:
    if (result) fprintf(stderr, "animation switch regression failed\n");
    free(reference);
    spine_c8_close(s);
    return result;
}

int main(int argc, char **argv) {
    if (argc > 1 && !strcmp(argv[1], "scene")) return scene(argc, argv);
    if (argc >= 4 && !strcmp(argv[1], "inspect")) return inspect(argv[2], argv[3], argc>4 ? argv[4] : NULL);
    if (argc == 3 && !strcmp(argv[1], "list")) return list_package(argv[2]);
    if (argc >= 4 && !strcmp(argv[1], "switch-cycle"))
        return switch_cycle(argv[2], atoi(argv[3]), argc > 4 ? strtof(argv[4], NULL) : 1.8f);
    if (argc >= 4 && !strcmp(argv[1], "cycle")) {
        int cycles = atoi(argv[3]);
        if (cycles < 1 || cycles > 1000) return 1;
        for (int i=0;i<cycles;i++) {
            char error[512]; spine_c8_stats_t st;
            spine_c8_t *s = spine_c8_open(argv[2],720,1280,error,sizeof(error));
            if (!s) { fprintf(stderr,"%s\n",error); return 1; }
            if (argc > 4 && spine_c8_select_animation(s, argv[4], 0)) {
                fprintf(stderr,"animation not retained: %s\n",argv[4]); spine_c8_close(s); return 1;
            }
            for (int j=0;j<3;j++) if (spine_c8_render(s,j*2.1f,1,1.8f,0,0,&st)) return 1;
            spine_c8_close(s);
        }
        printf("{\"cycles\":%d,\"rss_kib\":%ld,\"hwm_kib\":%ld}\n",cycles,proc_kib("VmRSS:"),proc_kib("VmHWM:"));
        return 0;
    }
    if (argc < 6 || (strcmp(argv[1], "render") && strcmp(argv[1], "bench"))) {
        fprintf(stderr, "inspect SKEL ATLAS [ANIMATION]\nscene SKEL ATLAS ANIMATION SECONDS\n"
                "list PACKAGE\nrender PACKAGE WIDTH HEIGHT SECONDS [OUTPUT.ppm] [SCALE] [ANIMATION]\n"
                "bench PACKAGE WIDTH HEIGHT FRAMES [SCALE] [ANIMATION]\n"
                "cycle PACKAGE COUNT [ANIMATION]\nswitch-cycle PACKAGE COUNT [SCALE]\n");
        return 1;
    }
    int w = atoi(argv[3]), h = atoi(argv[4]); char error[512];
    uint64_t load = spine_c8_now_us();
    spine_c8_t *s = spine_c8_open(argv[2], w, h, error, sizeof(error));
    if (!s) { fprintf(stderr, "%s\n", error); return 1; }
    load = spine_c8_now_us()-load;
    int bench = !strcmp(argv[1], "bench"), n = bench ? atoi(argv[5]) : 1;
    int animation_arg = bench ? 7 : 8;
    if (argc > animation_arg && spine_c8_select_animation(s, argv[animation_arg], 0)) {
        fprintf(stderr, "animation not retained: %s\n", argv[animation_arg]); spine_c8_close(s); return 1;
    }
    if (n < 1 || n > 100000) { spine_c8_close(s); return 1; }
    uint64_t *poses = calloc(n, sizeof(uint64_t)), *draws = calloc(n, sizeof(uint64_t));
    if (!poses || !draws) return 1;
    uint64_t pose = 0, draw = 0, samples = 0, triangles = 0;
    uint64_t clear = 0, geometry = 0, raster = 0, spans = 0, rvv_spans = 0;
    for (int i = 0; i < n; i++) {
        spine_c8_stats_t st;
        float t = bench ? i/30.f : strtof(argv[5], NULL);
        float scale = bench ? (argc>6 ? strtof(argv[6],NULL) : 1) : (argc>7 ? strtof(argv[7],NULL) : 1);
        if (spine_c8_render(s, t, 1, scale, 0, 0, &st)) { fprintf(stderr, "render failed\n"); return 1; }
        poses[i] = st.pose_us; draws[i] = st.draw_us;
        pose += st.pose_us; draw += st.draw_us; samples += st.samples; triangles += st.triangles;
        clear += st.clear_us; geometry += st.geometry_us; raster += st.raster_us; spans += st.spans;
        rvv_spans += st.rvv_spans;
    }
    if (!bench && argc > 6) ppm(argv[6], s, w, h);
    qsort(poses,n,sizeof(*poses),cmp64); qsort(draws,n,sizeof(*draws),cmp64);
    printf("{\"frames\":%d,\"load_ms\":%.3f,\"pose_mean_ms\":%.3f,\"pose_p95_ms\":%.3f,\"draw_mean_ms\":%.3f,\"draw_p95_ms\":%.3f,\"clear_mean_ms\":%.3f,\"geometry_mean_ms\":%.3f,\"raster_mean_ms\":%.3f,\"spans_per_frame\":%llu,\"rvv_spans_per_frame\":%llu,\"samples_per_frame\":%llu,\"triangles_per_frame\":%llu,\"buffer_bytes\":%zu,\"rss_kib\":%ld,\"hwm_kib\":%ld}\n",
        n, load/1000.,pose/(1000.*n),poses[(n-1)*95/100]/1000.,draw/(1000.*n),draws[(n-1)*95/100]/1000.,
        clear/(1000.*n),geometry/(1000.*n),raster/(1000.*n),(unsigned long long)(spans/n),(unsigned long long)(rvv_spans/n),
        (unsigned long long)(samples/n),(unsigned long long)(triangles/n),spine_c8_buffer_bytes(s),proc_kib("VmRSS:"),proc_kib("VmHWM:"));
    free(poses); free(draws); spine_c8_close(s);
    return 0;
}
