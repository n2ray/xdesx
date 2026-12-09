/* What Firefox's glxtest asks EGL, printed as it answers: the display's EGLDevice, its DRM device strings,
 * the renderer, and whether libdrm sees a device at all.
 *
 *   gcc -O2 -o egldev egldev.c -ldl -l:libdrm.so.2
 *   ./egldev              (a display: DISPLAY=:19 ./egldev)
 *   EGL_PLATFORM=surfaceless ./egldev   (no display at all)
 *
 * Firefox gets the DRM node it hands to vaapitest from EGL_DRM_DEVICE_FILE_EXT / EGL_DRM_RENDER_NODE_FILE_EXT of the
 * EGL display's device (toolkit/xre/gfxtest/glxtest.cpp, get_egl_gl_status). When neither string is there, its VA-API
 * test runs `gfxtest vaapi -d ""` and fails with "failed to open renderDeviceFD".
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef void *EGLDisplay, *EGLDeviceEXT, *EGLConfig, *EGLContext, *EGLSurface;
typedef int EGLint, EGLBoolean;
typedef intptr_t EGLAttrib;
typedef unsigned int EGLenum;
typedef void *(*PFNEGLGETPROCADDRESS)(const char *);

#define EGL_SUCCESS 0x3000
#define EGL_EXTENSIONS 0x3055
#define EGL_VENDOR 0x3053
#define EGL_VERSION 0x3054
#define EGL_CLIENT_APIS 0x308D
#define EGL_TRUE 1
#define EGL_DEVICE_EXT 0x322C
#define EGL_DRM_DEVICE_FILE_EXT 0x3233
#define EGL_DRM_RENDER_NODE_FILE_EXT 0x3377
#define EGL_PLATFORM_SURFACELESS_MESA 0x31DD
#define EGL_PLATFORM_X11_KHR 0x31D5
#define EGL_PLATFORM_DEVICE_EXT 0x313F

struct drmdev_partial { char **nodes; int available_nodes; int bustype; };
extern int drmGetDevices2(unsigned int flags, struct drmdev_partial **devices, int count);
extern void drmFreeDevice(struct drmdev_partial **device);

static const char *egl_str(const char *s) { return s ? s : "(null)"; }

int main(void)
{
    void *lib = dlopen("libEGL.so.1", RTLD_LAZY);
    if (!lib) { printf("libEGL.so.1: %s\n", dlerror()); return 1; }
    PFNEGLGETPROCADDRESS getproc = (PFNEGLGETPROCADDRESS) dlsym(lib, "eglGetProcAddress");
    EGLDisplay (*get_platform_display)(EGLenum, void *, const EGLint *) =
        (EGLDisplay (*)(EGLenum, void *, const EGLint *)) getproc("eglGetPlatformDisplay");
    EGLDisplay (*get_display)(void *) = (EGLDisplay (*)(void *)) getproc("eglGetDisplay");
    EGLBoolean (*initialize)(EGLDisplay, EGLint *, EGLint *) =
        (EGLBoolean (*)(EGLDisplay, EGLint *, EGLint *)) getproc("eglInitialize");
    const char *(*query_string)(EGLDisplay, EGLint) =
        (const char *(*)(EGLDisplay, EGLint)) getproc("eglQueryString");
    EGLBoolean (*query_attrib)(EGLDisplay, EGLint, EGLAttrib *) =
        (EGLBoolean (*)(EGLDisplay, EGLint, EGLAttrib *)) getproc("eglQueryDisplayAttribEXT");
    const char *(*device_string)(EGLDeviceEXT, EGLint) =
        (const char *(*)(EGLDeviceEXT, EGLint)) getproc("eglQueryDeviceStringEXT");

    if (!initialize || !query_string) { printf("libEGL misses eglInitialize/eglQueryString\n"); return 1; }

    const char *platform = getenv("EGL_PLATFORM");
    int surfaceless = platform && !strcmp(platform, "surfaceless");

    EGLDisplay dpy = NULL;
    if (surfaceless && get_platform_display) {
        dpy = get_platform_display(EGL_PLATFORM_SURFACELESS_MESA, NULL, NULL);
        printf("eglGetPlatformDisplay(surfaceless): %p\n", dpy);
    } else {
        dpy = get_display(NULL); /* what glxtest calls: eglGetDisplay(native_dpy) */
        printf("eglGetDisplay(DISPLAY=%s): %p\n", egl_str(getenv("DISPLAY")), dpy);
    }
    if (!dpy) { printf("no display\n"); return 1; }

    EGLint major = 0, minor = 0;
    if (!initialize(dpy, &major, &minor)) { printf("eglInitialize FAILED\n"); return 1; }
    printf("EGL %d.%d vendor=%s version=%s\n", major, minor, egl_str(query_string(dpy, EGL_VENDOR)),
           egl_str(query_string(dpy, EGL_VERSION)));
    printf("display extensions: %s\n", egl_str(query_string(dpy, EGL_EXTENSIONS)));

    EGLDeviceEXT dev = NULL;
    EGLAttrib value = 0;
    EGLBoolean got = query_attrib ? query_attrib(dpy, EGL_DEVICE_EXT, &value) : 0;
    dev = (EGLDeviceEXT) value;
    printf("eglQueryDisplayAttribEXT(EGL_DEVICE_EXT): ret=%d device=%p\n", got, dev);
    if (dev && device_string) {
        printf("  device extensions: %s\n", egl_str(device_string(dev, EGL_EXTENSIONS)));
        printf("  EGL_DRM_DEVICE_FILE_EXT: %s\n", egl_str(device_string(dev, EGL_DRM_DEVICE_FILE_EXT)));
        printf("  EGL_DRM_RENDER_NODE_FILE_EXT: %s\n", egl_str(device_string(dev, EGL_DRM_RENDER_NODE_FILE_EXT)));
    } else {
        printf("  (no EGLDevice: glxtest records no DRM device for vaapitest)\n");
    }

    int nd = drmGetDevices2(0, NULL, 0);
    printf("drmGetDevices2: %d device(s)\n", nd);
    if (nd > 0) {
        struct drmdev_partial **d = calloc(nd, sizeof(*d));
        nd = drmGetDevices2(0, d, nd);
        for (int i = 0; i < nd; i++) {
            printf("  %d bus=%d render=%s primary=%s\n", i, d[i]->bustype,
                   (d[i]->available_nodes & (1 << 2)) ? d[i]->nodes[2] : "-",
                   (d[i]->available_nodes & (1 << 0)) ? d[i]->nodes[0] : "-");
            drmFreeDevice(&d[i]);
        }
        free(d);
    }
    return 0;
}
