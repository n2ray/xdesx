/*
 * va-probe: the smallest program that does what mpv's VA-API probe does, one step per line.
 *
 * mpv (and every VA-API client that exports a frame for another API) runs this sequence on the first frame:
 * vaCreateSurfaces, then vaExportSurfaceHandle(DRM_PRIME_2) for a handful of fourccs to see which of them can be
 * imported elsewhere. Under Turnip it segfaults inside that sequence, before any EGL import. This program walks the
 * same calls and prints each one before making it, so the last line printed names the call that dies; with
 * segv-backtrace.so preloaded the crash prints its own stack.
 *
 * It uses a DRM display (/dev/kgsl-3d0 through libdrm-compat) so it runs without an X display: no EGL, no DRI3.
 *
 *   gcc -O1 -g -o va-probe va-probe.c -lva -lva-drm
 *   LIBVA_DRIVER_NAME=termuxva TERMUX_VA_BRIDGE=1 TERMUX_VA_GPU_BACKEND=kgsl ./va-probe
 *   LIBVA_DRIVER_NAME=termuxva ... LD_PRELOAD=./segv-backtrace.so ./va-probe
 *
 * Exit status is 0 when the whole sequence ran, 2 when a VA call returned an error (named), 139 on a crash.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <memory.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <va/va.h>
#include <va/va_drm.h>
#include <va/va_drmcommon.h>

static const char *names[][2] = {
    {"NV12", "NV12"}, {"P010", "P010"}, {"I420", "I420"}, {"YV12", "YV12"}, {"BGRA", "RGBA"},
};

static void step(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    fputc('>', stderr);
    fputc(' ', stderr);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    fflush(stderr);
    va_end(ap);
}

static void check(VADisplay dpy, VAStatus st, const char *what) {
    if (st != VA_STATUS_SUCCESS) {
        step("FAIL %s: %s (0x%x)", what, vaErrorStr(st), st);
        exit(2);
    }
    step("ok   %s", what);
}

static unsigned fourcc_of(const char *name) {
    if (strcmp(name, "NV12") == 0) return VA_FOURCC_NV12;
    if (strcmp(name, "P010") == 0) return VA_FOURCC_P010;
    if (strcmp(name, "I420") == 0) return VA_FOURCC_I420;
    if (strcmp(name, "YV12") == 0) return VA_FOURCC_YV12;
    if (strcmp(name, "BGRA") == 0) return VA_FOURCC_BGRA;
    return VA_FOURCC_NV12;
}

int main(int argc, char **argv) {
    /* A VA display on the DRM node. mpv/chrome use an X11 display; the surface allocation and export below are the
     * same calls either way, and this way the probe runs over SSH with no desktop. */
    const char *node = getenv("VA_PROBE_NODE");
    if (!node || !*node) node = "/dev/kgsl-3d0";
    int fd = open(node, O_RDWR | O_CLOEXEC);
    if (fd < 0) {
        fprintf(stderr, "cannot open %s: %s\n", node, strerror(errno));
        return 1;
    }
    VADisplay dpy = vaGetDisplayDRM(fd);
    if (!dpy) {
        fprintf(stderr, "vaGetDisplayDRM failed\n");
        return 1;
    }
    int major = 0, minor = 0;
    step("vaInitialize on %s", node);
    check(dpy, vaInitialize(dpy, &major, &minor), "vaInitialize");
    fprintf(stderr, "   VA-API %d.%d, %s\n", major, minor, vaQueryVendorString(dpy));

    int n = vaMaxNumProfiles(dpy), profiles = 0;
    VAProfile *list = calloc((size_t) (n > 0 ? n : 1), sizeof(*list));
    step("vaQueryConfigProfiles");
    check(dpy, vaQueryConfigProfiles(dpy, list, &profiles), "vaQueryConfigProfiles");

    VAProfile profile = VAProfileNone;
    for (int i = 0; i < profiles; i++)
        if (list[i] == VAProfileH264High) profile = list[i];
    free(list);
    if (profile == VAProfileNone) {
        step("FAIL no H264High profile");
        return 2;
    }

    int entries = 0;
    n = vaMaxNumEntrypoints(dpy);
    VAEntrypoint *eps = calloc((size_t) (n > 0 ? n : 1), sizeof(*eps));
    step("vaQueryConfigEntrypoints(H264High)");
    check(dpy, vaQueryConfigEntrypoints(dpy, profile, eps, &entries), "vaQueryConfigEntrypoints");
    VAEntrypoint ep = VAEntrypointVLD;
    for (int i = 0; i < entries; i++)
        if (eps[i] == VAEntrypointVLD) ep = eps[i];
    free(eps);

    VAConfigID config = VA_INVALID_ID;
    step("vaCreateConfig(H264High, VLD)");
    check(dpy, vaCreateConfig(dpy, profile, ep, NULL, 0, &config), "vaCreateConfig");

    /* mpv probes at the clip's size; 1088 rows because the decoder wants macroblock-aligned heights. */
    const int sizes[][2] = {{1920, 1088}, {128, 128}};
    const char *formats[] = {"NV12", "P010"};

    for (unsigned s = 0; s < sizeof(sizes) / sizeof(sizes[0]); s++) {
        for (unsigned f = 0; f < sizeof(formats) / sizeof(formats[0]); f++) {
            unsigned fourcc = fourcc_of(formats[f]);
            VASurfaceID surf[1] = {VA_INVALID_ID};
            step("== %s %dx%d: vaCreateSurfaces(VA_RT_FORMAT_YUV420)", formats[f], sizes[s][0], sizes[s][1]);
            VASurfaceAttrib attr = {
                .type = VASurfaceAttribPixelFormat,
                .flags = VA_SURFACE_ATTRIB_SETTABLE,
                .value.type = VAGenericValueTypeInteger,
                .value.value.i = (int) fourcc,
            };
            check(dpy, vaCreateSurfaces(dpy, VA_RT_FORMAT_YUV420, (unsigned) sizes[s][0],
                                        (unsigned) sizes[s][1], surf, 1, &attr, 1), "vaCreateSurfaces");

            /* What every importer does first: the frame as a dma-buf. */
            for (int composed = 0; composed < 2; composed++) {
                VADRMPRIMESurfaceDescriptor desc;
                unsigned flags = VA_EXPORT_SURFACE_READ_ONLY |
                                 (composed ? VA_EXPORT_SURFACE_COMPOSED_LAYERS : VA_EXPORT_SURFACE_SEPARATE_LAYERS);
                memset(&desc, 0, sizeof(desc));
                step("vaExportSurfaceHandle(DRM_PRIME_2, %s)", composed ? "composed" : "separate");
                VASurfaceID id = surf[0];
                check(dpy, vaExportSurfaceHandle(dpy, id, VA_SURFACE_ATTRIB_MEM_TYPE_DRM_PRIME_2, flags, &desc),
                      "vaExportSurfaceHandle");
                fprintf(stderr, "   fourcc %.4s %ux%u objects=%u layers=%u\n",
                        (const char *) &desc.fourcc, desc.width, desc.height, desc.num_objects, desc.num_layers);
                for (unsigned o = 0; o < desc.num_objects && o < 4; o++)
                    fprintf(stderr, "   object[%u] fd=%d size=%u mod=%#llx\n", o, desc.objects[o].fd,
                            desc.objects[o].size, (unsigned long long) desc.objects[o].drm_format_modifier);
                for (unsigned l = 0; l < desc.num_layers && l < 4; l++) {
                    fprintf(stderr, "   layer[%u] fourcc=%#x planes=%u", l, desc.layers[l].drm_format,
                            desc.layers[l].num_planes);
                    for (unsigned p = 0; p < desc.layers[l].num_planes && p < 4; p++)
                        fprintf(stderr, " [%u] obj=%u pitch=%u off=%u", p, desc.layers[l].object_index[p],
                                desc.layers[l].pitch[p], desc.layers[l].offset[p]);
                    fputc('\n', stderr);
                }
                for (unsigned o = 0; o < desc.num_objects && o < 4; o++)
                    if (desc.objects[o].fd >= 0) close(desc.objects[o].fd);
            }

            /* mpv's vaapi-copy / ffmpeg's map path: derive an image and map it, no import at all. This is the part
             * that has to work when the VO cannot import. */
            step("vaDeriveImage");
            VAImage image;
            memset(&image, 0, sizeof(image));
            VASurfaceID id = surf[0];
            VADisplay d = dpy;
            check(d, vaDeriveImage(d, id, &image), "vaDeriveImage");
            void *map = NULL;
            step("vaMapBuffer(image)");
            check(d, vaMapBuffer(d, image.buf, &map), "vaMapBuffer");
            fprintf(stderr, "   image fourcc %.4s %ux%u pitches %u/%u\n", (const char *) &image.format.fourcc,
                    image.width, image.height, image.pitches[0], image.pitches[1]);
            step("vaUnmapBuffer");
            check(d, vaUnmapBuffer(d, image.buf), "vaUnmapBuffer");
            step("vaDestroyImage");
            check(d, vaDestroyImage(d, image.image_id), "vaDestroyImage");

            step("vaDestroySurfaces");
            check(d, vaDestroySurfaces(d, surf, 1), "vaDestroySurfaces");
        }
    }

    step("vaDestroyConfig");
    check(dpy, vaDestroyConfig(dpy, config), "vaDestroyConfig");
    step("all steps done");
    vaTerminate(dpy);
    close(fd);
    return 0;
}
