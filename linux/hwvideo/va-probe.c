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
 * It ends with the frame Chrome on X11 is actually handed: an NV12 surface converted to VA_RT_FORMAT_RGB32 by the
 * driver's VideoProc pipeline and exported (media/mojo/services/gpu_mojo_media_client_linux.cc asks for AR24 because
 * ANGLE's GLX backend has no EGL_EXT_image_dma_buf_import). That frame has to be one plane, BGRA, LINEAR, mmap-able
 * and large enough for stride*height, because this X server copies a pixmap from its fd. VA_PROBE_PPM=out.ppm writes
 * the converted frame out, which is how a conversion that ran can be told from one that produced nothing.
 *
 *   gcc -O1 -g -o va-probe va-probe.c -lva -lva-drm
 *   LIBVA_DRIVER_NAME=termuxva TERMUX_VA_BRIDGE=1 TERMUX_VA_GPU_BACKEND=kgsl ./va-probe
 *   LIBVA_DRIVER_NAME=termuxva ... VA_PROBE_PPM=frame.ppm ./va-probe
 *   LIBVA_DRIVER_NAME=termuxva ... LD_PRELOAD=./segv-backtrace.so ./va-probe
 *
 * Exit status is 0 when the whole sequence ran, 2 when a VA call returned an error (named) or the ARGB frame would
 * not survive the steps the X server and ANGLE take with it, 139 on a crash.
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

#include <sys/mman.h>
#include <sys/types.h>

#include <va/va.h>
#include <va/va_drm.h>
#include <va/va_drmcommon.h>
#include <va/va_vpp.h>

/* drm_fourcc.h defines this; the export reports it for a buffer that came in with no modifier (row order). */
#ifndef DRM_FORMAT_MOD_INVALID
#define DRM_FORMAT_MOD_INVALID ((1ULL << 56) - 1)
#endif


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

/* A gradient in the NV12 source's luma plane, so the converted frame has something to look at: the driver's VPP is
 * what turns the decode buffers into the ARGB frames Chrome's X11 path samples, and a conversion of zeros cannot be
 * told from a conversion that never ran. Best effort: a surface that cannot be mapped keeps its zeros. */
static void fill_gradient(VADisplay dpy, VASurfaceID surface) {
    VAImage image;
    memset(&image, 0, sizeof(image));
    step("vaDeriveImage(source) to give it a gradient");
    VAStatus st = vaDeriveImage(dpy, surface, &image);
    if (st != VA_STATUS_SUCCESS) {
        step("   no mapping (%s): the source stays zeroed", vaErrorStr(st));
        return;
    }
    void *map = NULL;
    st = vaMapBuffer(dpy, image.buf, &map);
    if (st == VA_STATUS_SUCCESS && map) {
        unsigned char *base = map;
        for (unsigned y = 0; y < image.height; y++) {
            unsigned char *row = base + (size_t) image.offsets[0] + (size_t) y * image.pitches[0];
            for (unsigned x = 0; x < image.width; x++) row[x] = (unsigned char) (x * 255 / (image.width ? image.width : 1));
        }
        if (image.num_planes > 1) {
            unsigned char *uv = base + (size_t) image.offsets[1];
            for (unsigned y = 0; y < image.height / 2; y++)
                memset(uv + (size_t) y * image.pitches[1], 128, image.pitches[1]);
        }
        step("   %ux%u, pitches %u/%u: luma is a left-to-right ramp", image.width, image.height,
             image.pitches[0], image.num_planes > 1 ? image.pitches[1] : 0);
        vaUnmapBuffer(dpy, image.buf);
    } else {
        step("   vaMapBuffer failed (%s)", vaErrorStr(st));
    }
    vaDestroyImage(dpy, image.image_id);
}

/* The frame Chrome actually samples on X11: NV12 -> ARGB through the driver's VideoProc pipeline, exported as a
 * dma-buf and handed to DRI3 like any other frame. What matters about it:
 *   - the VA surface is VA_RT_FORMAT_RGB32 and its fourcc is one Chrome knows (ARGB -> kBGRA_8888),
 *   - the exported layer is one plane, BGRA bytes, LINEAR (modifier 0 or invalid) and CPU-mappable, because this X
 *     server copies a pixmap from its fd (lorie/tod-glamor.c: mmap, bpp 32, stride >= width*4),
 *   - the object is big enough for stride*height (the server refuses a pixmap it would read past).
 * Exit 2 names the first one that is not. */
static int vpp_export(VADisplay dpy, unsigned width, unsigned height) {
    int entries = 0;
    VAEntrypoint eps[8];
    step("== vpp: NV12 -> ARGB, the frame Chrome's X11 path gets");
    step("vaQueryConfigEntrypoints(VAProfileNone)");
    VAStatus st = vaQueryConfigEntrypoints(dpy, VAProfileNone, eps, &entries);
    if (st != VA_STATUS_SUCCESS || entries < 1) {
        step("FAIL no VideoProc entrypoint (%s): Chrome's AR24 path cannot run at all", vaErrorStr(st));
        return 2;
    }
    for (int i = 0; i < entries && i < 8; i++)
        step("   entrypoint %d%s", eps[i], eps[i] == VAEntrypointVideoProc ? " (VideoProc)" : "");
    if (eps[0] != VAEntrypointVideoProc) {
        step("FAIL VideoProc is not the entrypoint offered for VAProfileNone");
        return 2;
    }

    VAConfigAttrib rt = {.type = VAConfigAttribRTFormat, .value = 0};
    step("vaGetConfigAttributes(VideoProc, RTFormat)");
    st = vaGetConfigAttributes(dpy, VAProfileNone, VAEntrypointVideoProc, &rt, 1);
    if (st != VA_STATUS_SUCCESS) {
        step("FAIL vaGetConfigAttributes: %s", vaErrorStr(st));
        return 2;
    }
    step("   RT formats %#x%s%s", rt.value,
         (rt.value & VA_RT_FORMAT_YUV420) ? " YUV420" : "", (rt.value & VA_RT_FORMAT_RGB32) ? " RGB32" : "");
    if (!(rt.value & VA_RT_FORMAT_RGB32)) {
        step("FAIL RGB32 is not offered as a VideoProc output: Chrome's AR24 frames have no path");
        return 2;
    }

    VAConfigID config = VA_INVALID_ID;
    step("vaCreateConfig(VAProfileNone, VideoProc)");
    check(dpy, vaCreateConfig(dpy, VAProfileNone, VAEntrypointVideoProc, NULL, 0, &config), "vaCreateConfig(VideoProc)");
    VAContextID ctx = VA_INVALID_ID;
    step("vaCreateContext(%ux%u)", width, height);
    check(dpy, vaCreateContext(dpy, config, (int) width, (int) height, VA_PROGRESSIVE, NULL, 0, &ctx),
          "vaCreateContext(VideoProc)");

    VASurfaceID src = VA_INVALID_ID, dst = VA_INVALID_ID;
    VASurfaceAttrib nv12_attr = {
        .type = VASurfaceAttribPixelFormat, .flags = VA_SURFACE_ATTRIB_SETTABLE,
        .value.type = VAGenericValueTypeInteger, .value.value.i = (int) VA_FOURCC_NV12,
    };
    step("vaCreateSurfaces(source: NV12 %ux%u)", width, height);
    check(dpy, vaCreateSurfaces(dpy, VA_RT_FORMAT_YUV420, width, height, &src, 1, &nv12_attr, 1), "vaCreateSurfaces(src)");
    fill_gradient(dpy, src);

    VASurfaceAttrib argb_attr = {
        .type = VASurfaceAttribPixelFormat, .flags = VA_SURFACE_ATTRIB_SETTABLE,
        .value.type = VAGenericValueTypeInteger, .value.value.i = (int) VA_FOURCC_ARGB,
    };
    step("vaCreateSurfaces(destination: VA_RT_FORMAT_RGB32 %ux%u, ARGB)", width, height);
    check(dpy, vaCreateSurfaces(dpy, VA_RT_FORMAT_RGB32, width, height, &dst, 1, &argb_attr, 1), "vaCreateSurfaces(dst)");

    VARectangle region = {.x = 0, .y = 0, .width = (short) width, .height = (short) height};
    VABufferID buf = VA_INVALID_ID;
    step("vaCreateBuffer(VAProcPipelineParameterBuffer)");
    check(dpy, vaCreateBuffer(dpy, ctx, VAProcPipelineParameterBufferType, sizeof(VAProcPipelineParameterBuffer), 1,
                              NULL, &buf), "vaCreateBuffer(vpp)");
    VAProcPipelineParameterBuffer *param = NULL;
    check(dpy, vaMapBuffer(dpy, buf, (void **) &param), "vaMapBuffer(vpp)");
    memset(param, 0, sizeof(*param));
    /* The same fields Chrome's VaapiWrapper::BlitSurface fills (media/gpu/vaapi/vaapi_wrapper.cc). */
    param->surface = src;
    param->surface_region = &region;
    param->surface_color_standard = VAProcColorStandardNone;
    param->output_region = &region;
    param->output_background_color = 0xff000000;
    param->output_color_standard = VAProcColorStandardNone;
    param->filter_flags = VA_FILTER_SCALING_DEFAULT;
    param->rotation_state = VA_ROTATION_NONE;
    vaUnmapBuffer(dpy, buf);

    step("vaBeginPicture/vaRenderPicture/vaEndPicture onto the ARGB surface");
    check(dpy, vaBeginPicture(dpy, ctx, dst), "vaBeginPicture(vpp)");
    check(dpy, vaRenderPicture(dpy, ctx, &buf, 1), "vaRenderPicture(vpp)");
    check(dpy, vaEndPicture(dpy, ctx), "vaEndPicture(vpp)");
    step("vaSyncSurface(destination)");
    check(dpy, vaSyncSurface(dpy, dst), "vaSyncSurface(vpp)");

    VADRMPRIMESurfaceDescriptor desc;
    memset(&desc, 0, sizeof(desc));
    step("vaExportSurfaceHandle(DRM_PRIME_2, separate layers) of the ARGB frame");
    st = vaExportSurfaceHandle(dpy, dst, VA_SURFACE_ATTRIB_MEM_TYPE_DRM_PRIME_2,
                               VA_EXPORT_SURFACE_READ_ONLY | VA_EXPORT_SURFACE_SEPARATE_LAYERS, &desc);
    if (st != VA_STATUS_SUCCESS) {
        step("FAIL vaExportSurfaceHandle: %s - Chrome's AR24 frame cannot reach the X server", vaErrorStr(st));
        return 2;
    }
    fprintf(stderr, "   fourcc %.4s %ux%u objects=%u layers=%u\n", (const char *) &desc.fourcc, desc.width,
            desc.height, desc.num_objects, desc.num_layers);
    int failures = 0;
    if (desc.fourcc != VA_FOURCC_ARGB) {
        step("FAIL fourcc %.4s: Chrome maps only ARGB (to kBGRA_8888) and refuses the rest",
             (const char *) &desc.fourcc);
        failures++;
    }
    if (desc.num_layers != 1 || desc.layers[0].num_planes != 1) {
        step("FAIL %u layer(s), %u plane(s) in the first: an X pixmap is one plane", desc.num_layers,
             desc.layers[0].num_planes);
        failures++;
    }
    for (unsigned o = 0; o < desc.num_objects && o < 4; o++) {
        char where[64] = "?";
        char path[64];
        snprintf(path, sizeof(path), "/proc/self/fd/%d", desc.objects[o].fd);
        ssize_t n = readlink(path, where, sizeof(where) - 1);
        if (n > 0) where[n] = 0;
        fprintf(stderr, "   object[%u] fd=%d size=%u mod=%#llx -> %s\n", o, desc.objects[o].fd,
                desc.objects[o].size, (unsigned long long) desc.objects[o].drm_format_modifier, where);
        if (desc.objects[o].drm_format_modifier != 0 &&
            desc.objects[o].drm_format_modifier != DRM_FORMAT_MOD_INVALID) {
            step("FAIL object[%u] is tiled (modifier %#llx): the X server reads it row by row", o,
                 (unsigned long long) desc.objects[o].drm_format_modifier);
            failures++;
        }
    }
    if (desc.num_layers >= 1) {
        unsigned object_index = desc.layers[0].object_index[0], pitch = desc.layers[0].pitch[0];
        unsigned offset = desc.layers[0].offset[0];
        fprintf(stderr, "   layer[0] fourcc=%#x plane[0] obj=%u pitch=%u offset=%u\n", desc.layers[0].drm_format,
                object_index, pitch, offset);
        if (pitch < width * 4) {
            step("FAIL pitch %u < width*4 %u: this X server refuses such a pixmap", pitch, width * 4);
            failures++;
        }
        if (desc.num_objects > object_index &&
            (uint64_t) offset + (uint64_t) pitch * height > desc.objects[object_index].size) {
            step("FAIL %u bytes is short of offset %u + stride*height %llu", desc.objects[object_index].size, offset,
                 (unsigned long long) pitch * height);
            failures++;
        }
        /* The server mmaps the fd: a buffer that cannot be mapped is refused before any of the above is reached. */
        void *map = mmap(NULL, (size_t) pitch * height, PROT_READ, MAP_SHARED, desc.objects[object_index].fd, offset);
        if (map == MAP_FAILED) {
            step("FAIL mmap of the frame failed (%s): this X server copies a pixmap from its fd", strerror(errno));
            failures++;
        } else {
            const unsigned char *px = map;
            step("   mmap ok, first pixel BGRA %u %u %u %u, middle %u %u %u %u", px[0], px[1], px[2], px[3],
                 px[(size_t) (height / 2) * pitch + (width / 2) * 4 + 0],
                 px[(size_t) (height / 2) * pitch + (width / 2) * 4 + 1],
                 px[(size_t) (height / 2) * pitch + (width / 2) * 4 + 2],
                 px[(size_t) (height / 2) * pitch + (width / 2) * 4 + 3]);
            const char *ppm = getenv("VA_PROBE_PPM");
            if (ppm && *ppm) {
                FILE *out = fopen(ppm, "wb");
                if (out) {
                    fprintf(out, "P6\n%u %u\n255\n", width, height);
                    for (unsigned y = 0; y < height; y++)
                        for (unsigned x = 0; x < width; x++) {
                            const unsigned char *p = px + (size_t) y * pitch + (size_t) x * 4;
                            fputc(p[2], out); fputc(p[1], out); fputc(p[0], out);
                        }
                    fclose(out);
                    step("   wrote %s (the converted frame, as Chrome would sample it)", ppm);
                }
            }
            munmap(map, (size_t) pitch * height);
        }
    }
    for (unsigned o = 0; o < desc.num_objects && o < 4; o++)
        if (desc.objects[o].fd >= 0) close(desc.objects[o].fd);

    step("vaDestroyBuffer/vaDestroySurfaces/vaDestroyContext/vaDestroyConfig");
    vaDestroyBuffer(dpy, buf);
    vaDestroySurfaces(dpy, &src, 1);
    vaDestroySurfaces(dpy, &dst, 1);
    vaDestroyContext(dpy, ctx);
    vaDestroyConfig(dpy, config);
    if (failures)
        step("FAIL %d thing(s) would stop Chrome's AR24 frame before it reaches ANGLE", failures);
    else
        step("ok   the ARGB frame is a single-plane, linear, mappable dma-buf Chrome's X11 binding can take");
    return failures ? 2 : 0;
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

    /* Chrome's AR24 route, end to end: the frame its X11 binding is handed. 1920x1080, the size its ARGB surfaces
     * were created at in the Chrome run this was written for. */
    int vpp = vpp_export(dpy, 1920, 1080);

    step("all steps done");
    vaTerminate(dpy);
    close(fd);
    return vpp;
}
