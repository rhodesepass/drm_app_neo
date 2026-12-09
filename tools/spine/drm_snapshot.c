#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <unistd.h>
#include <xf86drm.h>
#include <xf86drmMode.h>
#include <drm_fourcc.h>

int main(int argc, char **argv) {
    if (argc != 3) { fprintf(stderr,"usage: drm_snapshot CARD OUTPUT_PREFIX\n"); return 1; }
    int fd = open(argv[1],O_RDWR|O_CLOEXEC);
    if (fd < 0) { perror(argv[1]); return 1; }
    drmSetClientCap(fd,DRM_CLIENT_CAP_UNIVERSAL_PLANES,1);
    drmSetClientCap(fd,DRM_CLIENT_CAP_ATOMIC,1);
    drmModePlaneRes *planes = drmModeGetPlaneResources(fd);
    if (!planes) { perror("planes"); close(fd); return 1; }
    printf("["); int first = 1, failed = 0;
    for (uint32_t i=0;i<planes->count_planes;i++) {
        drmModePlane *plane = drmModeGetPlane(fd,planes->planes[i]);
        if (!plane) continue;
        if (!plane->fb_id) { drmModeFreePlane(plane); continue; }
        drmModeFB2 *fb = drmModeGetFB2(fd,plane->fb_id);
        if (!fb) { perror("getfb2"); failed=1; drmModeFreePlane(plane); continue; }
        if (!fb->handles[0] || fb->offsets[0] != 0 ||
            ((fb->flags & DRM_MODE_FB_MODIFIERS) && fb->modifier != DRM_FORMAT_MOD_LINEAR) ||
            (fb->pixel_format == DRM_FORMAT_NV12 && fb->handles[0] != fb->handles[1])) {
            fprintf(stderr, "plane %u: framebuffer handle unavailable or unsupported buffer layout\n",
                    plane->plane_id);
            drmModeFreeFB2(fb);
            drmModeFreePlane(plane);
            failed = 1;
            break;
        }
        size_t size = (size_t)fb->pitches[0]*fb->height;
        if (fb->pixel_format == DRM_FORMAT_NV12)
            size = fb->offsets[1]+(size_t)fb->pitches[1]*((fb->height+1)/2);
        int dma = -1;
        void *pixels = MAP_FAILED;
        if (drmPrimeHandleToFD(fd,fb->handles[0],DRM_CLOEXEC|DRM_RDWR,&dma) == 0)
            pixels = mmap(NULL,size,PROT_READ,MAP_SHARED,dma,0);
        if (pixels == MAP_FAILED) {
            uint64_t offset;
            if (drmModeMapDumbBuffer(fd,fb->handles[0],&offset) == 0)
                pixels = mmap(NULL,size,PROT_READ,MAP_SHARED,fd,offset);
        }
        char path[512];
        snprintf(path,sizeof(path),"%s-%u.raw",argv[2],plane->plane_id);
        if (pixels == MAP_FAILED) { perror("map framebuffer"); failed=1; }
        else {
            FILE *f = fopen(path,"wb");
            if (!f || fwrite(pixels,1,size,f) != size) { perror(path); failed=1; }
            if (f) fclose(f);
            munmap(pixels,size);
        }
        if (dma >= 0) close(dma);
        if (!first) printf(",");
        first=0;
        printf("{\"plane\":%u,\"fb\":%u,\"width\":%u,\"height\":%u,\"format\":%u,\"pitch\":%u,\"uv_pitch\":%u,\"uv_offset\":%u,\"bytes\":%zu,\"properties\":{",
            plane->plane_id,plane->fb_id,fb->width,fb->height,fb->pixel_format,
            fb->pitches[0],fb->pitches[1],fb->offsets[1],size);
        drmModeObjectProperties *props = drmModeObjectGetProperties(fd,plane->plane_id,DRM_MODE_OBJECT_PLANE);
        int first_prop=1;
        if (props) {
            for (uint32_t j=0;j<props->count_props;j++) {
                drmModePropertyRes *p = drmModeGetProperty(fd,props->props[j]);
                if (!p) continue;
                if (!first_prop) printf(",");
                first_prop=0;
                printf("\"%s\":%" PRIu64,p->name,props->prop_values[j]);
                drmModeFreeProperty(p);
            }
            drmModeFreeObjectProperties(props);
        }
        printf("}}");
        for (int j=0;j<4;j++) {
            if (!fb->handles[j]) continue;
            int duplicate=0;
            for (int k=0;k<j;k++) if (fb->handles[k]==fb->handles[j]) duplicate=1;
            if (!duplicate) drmCloseBufferHandle(fd,fb->handles[j]);
        }
        drmModeFreeFB2(fb); drmModeFreePlane(plane);
    }
    puts("]"); drmModeFreePlaneResources(planes); close(fd); return failed;
}
