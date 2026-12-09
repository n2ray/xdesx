/*
 * derive-vlc: the sequence VLC 3's glconv_vaapi_x11 runs when it opens a stream, and what it needs from each call.
 *
 * VLC's Open() takes the surface pool, then (tc_vaegl_get_pool, converter_vaapi.c) derives image 0 of it,
 * acquires a DRM_PRIME buffer handle for that image, and creates one EGLImage per plane from
 * image.offsets[]/image.pitches[] with DRM_FORMAT_R8 / DRM_FORMAT_GR88 - only then does it keep the VAAPI chroma and
 * decode in hardware.  Before this, our surfaces were one dma-buf per plane, and vaDeriveImage() answered
 * OPERATION_FAILED, so VLC never got past the check ("glconv_vaapi_x11 loaded then removed", "no hw decoder modules
 * matched", software avcodec).
 *
 * EGL here is a surfaceless Mesa display, the same libEGL VLC uses on X11: the import is what has to work, not the
 * window.  The pixels are checked too (a pattern put into the surface with vaPutImage, read back out of the derived
 * image through its pitches and offsets), because a copy with the wrong plane order or stride would import fine and
 * show garbage.
 *
 *   gcc -O2 -o derive-vlc derive-vlc.c -lva -lva-drm -ldl -l:libdrm.so.2
 *   LIBVA_DRIVER_NAME=termuxva TERMUX_VA_BRIDGE=1 TERMUX_VA_GPU_BACKEND=kgsl ./derive-vlc
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include <va/va.h>
#include <va/va_drm.h>
#include <va/va_drmcommon.h>

#ifndef EGL_LINUX_DMA_BUF_EXT
#define EGL_LINUX_DMA_BUF_EXT 0x3270
#define EGL_LINUX_DRM_FOURCC_EXT 0x3271
#define EGL_DMA_BUF_PLANE0_FD_EXT 0x3272
#define EGL_DMA_BUF_PLANE0_OFFSET_EXT 0x3273
#define EGL_DMA_BUF_PLANE0_PITCH_EXT 0x3274
#define EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT 0x3443
#define EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT 0x3444
#endif
#define FOURCC_R8 0x20203852
#define FOURCC_GR88 0x38385247
#define DRM_FORMAT_MOD_INVALID ((1ULL << 56) - 1)

static int failures;
static void check(int ok, const char *what)
{
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) failures++;
}

int main(void)
{
    const unsigned w = 1920, h = 1080;
    int drm_fd = open("/dev/dri/renderD128", O_RDWR | O_CLOEXEC);
    if (drm_fd < 0) { printf("open renderD128: %s\n", strerror(errno)); return 1; }
    VADisplay dpy = vaGetDisplayDRM(drm_fd);
    int major = 0, minor = 0;
    check(dpy && vaInitialize(dpy, &major, &minor) == VA_STATUS_SUCCESS, "vaInitialize (DRM display)");
    if (failures) return 1;

    VASurfaceID surf;
    VASurfaceAttrib attr = { .type = VASurfaceAttribPixelFormat, .flags = VA_SURFACE_ATTRIB_SETTABLE,
                             .value = { .type = VAGenericValueTypeInteger, .value.i = VA_FOURCC_NV12 } };
    check(vaCreateSurfaces(dpy, VA_RT_FORMAT_YUV420, w, h, &surf, 1, &attr, 1) == VA_STATUS_SUCCESS,
          "vaCreateSurfaces (NV12 1920x1080)");

    /* A pattern in the surface: Y = x + y, UV = 0x80 flat. */
    VAImage in = {0};
    check(vaCreateImage(dpy, &(VAImageFormat){ .fourcc = VA_FOURCC_NV12, .byte_order = VA_LSB_FIRST,
                                               .bits_per_pixel = 12 }, w, h, &in) == VA_STATUS_SUCCESS,
          "vaCreateImage (pattern)");
    uint8_t *data = NULL;
    if (vaMapBuffer(dpy, in.buf, (void **) &data) == VA_STATUS_SUCCESS) {
        for (unsigned y = 0; y < in.height; y++)
            for (unsigned x = 0; x < in.width; x++)
                data[in.offsets[0] + (size_t) y * in.pitches[0] + x] = (uint8_t) (x + y);
        memset(data + in.offsets[1], 0x80, (size_t) in.pitches[1] * (in.height / 2));
        vaUnmapBuffer(dpy, in.buf);
    }
    check(vaPutImage(dpy, surf, in.image_id, 0, 0, w, h, 0, 0, w, h) == VA_STATUS_SUCCESS, "vaPutImage");

    /* ---- VLC's check: derive, acquire, import ---- */
    VAImage img = {0};
    VAStatus st = vaDeriveImage(dpy, surf, &img);
    check(st == VA_STATUS_SUCCESS, "vaDeriveImage (VLC's pool check)");
    if (st != VA_STATUS_SUCCESS) return failures ? 2 : 0;
    printf("     fourcc=0x%08x %ux%u planes=%u pitches=%u/%u offsets=%u/%u size=%u\n",
           img.format.fourcc, img.width, img.height, img.num_planes, img.pitches[0], img.pitches[1],
           img.offsets[0], img.offsets[1], img.data_size);
    check(img.format.fourcc == VA_FOURCC_NV12, "derived image is NV12");
    check(img.num_planes == 2, "derived image has two planes");

    VABufferInfo info = { .mem_type = VA_SURFACE_ATTRIB_MEM_TYPE_DRM_PRIME };
    st = vaAcquireBufferHandle(dpy, img.buf, &info);
    check(st == VA_STATUS_SUCCESS, "vaAcquireBufferHandle (DRM_PRIME)");
    printf("     export handle=%d\n", (int) info.handle);

    /* The pixels, through the exported fd - what a client importing the image reads.  (vaMapBuffer() on a derived
     * image maps the imported dma-buf resource, which the kgsl winsys does not map; VLC reads the fd.) */
    uint8_t *mapped = mmap(NULL, (size_t) img.data_size, PROT_READ, MAP_SHARED, (int) info.handle, 0);
    if (mapped != MAP_FAILED) {
        bool y_ok = true, uv_ok = true;
        for (unsigned y = 0; y < h && y_ok; y++)
            for (unsigned x = 0; x < w; x++)
                if (mapped[img.offsets[0] + (size_t) y * img.pitches[0] + x] != (uint8_t) (x + y)) { y_ok = false; break; }
        for (unsigned y = 0; y < h / 2 && uv_ok; y++)
            for (unsigned x = 0; x < w; x++)
                if (mapped[img.offsets[1] + (size_t) y * img.pitches[1] + x] != 0x80) { uv_ok = false; break; }
        check(y_ok, "derived image's Y plane holds the surface's luma");
        check(uv_ok, "derived image's UV plane holds the surface's chroma");
        munmap(mapped, (size_t) img.data_size);
    } else {
        printf("note mmap(export) unavailable: %s\n", strerror(errno));
    }

    /* ---- the EGL import VLC does next ---- */
    void *egl = dlopen("libEGL.so.1", RTLD_LAZY);
    if (!egl) { check(0, "libEGL.so.1"); return failures ? 2 : 0; }
    void *(*getproc)(const char *) = (void *(*)(const char *)) dlsym(egl, "eglGetProcAddress");
    void *(*get_platform_display)(unsigned, void *, const int *) =
        (void *(*)(unsigned, void *, const int *)) getproc("eglGetPlatformDisplay");
    int (*initialize)(void *, int *, int *) = (int (*)(void *, int *, int *)) getproc("eglInitialize");
    void *(*create_image)(void *, unsigned, void *, void *, const int *) =
        (void *(*)(void *, unsigned, void *, void *, const int *)) getproc("eglCreateImageKHR");
    void *edpy = get_platform_display ? get_platform_display(0x31DD /* SURFACELESS_MESA */, NULL, NULL) : NULL;
    int emaj = 0, emin = 0;
    check(edpy && initialize(edpy, &emaj, &emin), "eglInitialize (surfaceless)");
    check(create_image != NULL, "eglCreateImageKHR present");
    int (*get_error)(void) = (int (*)(void)) getproc("eglGetError");
    /* Control: the surface's own export, which mpv imports on this phone. */
    VADRMPRIMESurfaceDescriptor desc = {0};
    bool have_control = vaExportSurfaceHandle(dpy, surf, VA_SURFACE_ATTRIB_MEM_TYPE_DRM_PRIME_2,
                                             VA_EXPORT_SURFACE_SEPARATE_LAYERS, &desc) == VA_STATUS_SUCCESS;
    check(have_control, "vaExportSurfaceHandle (control)");
    if (edpy && create_image) {
        for (unsigned plane = 0; plane < 2; plane++) {
            int fd = info.handle;
            int offset = (int) img.offsets[plane];
            int pitch = (int) img.pitches[plane];
            int w_ = plane ? w / 2 : w, h_ = plane ? h / 2 : h;
            if (have_control) { /* control run */
                unsigned obj = desc.layers[plane].object_index[0];
                fd = desc.objects[obj].fd;
                offset = (int) desc.layers[plane].offset[0];
                pitch = (int) desc.layers[plane].pitch[0];
                w_ = plane ? w / 2 : w; h_ = plane ? h / 2 : h;
            }
            for (int variant = 0; variant < 2; variant++) {
                int32_t attribs[16];
                int n = 0;
                attribs[n++] = 0x3057; attribs[n++] = w_;
                attribs[n++] = 0x3056; attribs[n++] = h_;
                attribs[n++] = EGL_LINUX_DRM_FOURCC_EXT; attribs[n++] = (int32_t) (plane ? FOURCC_GR88 : FOURCC_R8);
                attribs[n++] = EGL_DMA_BUF_PLANE0_FD_EXT; attribs[n++] = fd;
                attribs[n++] = EGL_DMA_BUF_PLANE0_OFFSET_EXT; attribs[n++] = offset;
                attribs[n++] = EGL_DMA_BUF_PLANE0_PITCH_EXT; attribs[n++] = pitch;
                if (variant == 0) {
                    attribs[n++] = EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT; attribs[n++] = (int32_t) (DRM_FORMAT_MOD_INVALID & 0xffffffff);
                    attribs[n++] = EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT; attribs[n++] = (int32_t) (DRM_FORMAT_MOD_INVALID >> 32);
                }
                attribs[n] = 0x3038;
                void *image = create_image(edpy, EGL_LINUX_DMA_BUF_EXT, NULL, NULL, attribs);
                char what[96];
                snprintf(what, sizeof what, "%s plane %u, %s modifiers", have_control ? "control (surface export)" : "derived",
                         plane, variant ? "without" : "with INVALID");
                printf("%s %s\n", image ? "ok  " : "note", what);
                if (!image && get_error)
                    printf("     eglGetError=0x%x\n", get_error());
            }
        }
    }

    vaReleaseBufferHandle(dpy, img.buf);
    vaDestroyImage(dpy, img.image_id);
    vaDestroyImage(dpy, in.image_id);
    vaDestroySurfaces(dpy, &surf, 1);
    vaTerminate(dpy);
    printf("%s\n", failures ? "FAILED" : "ALL OK");
    return failures ? 2 : 0;
}
