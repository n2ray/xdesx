/* Which GL a client gets on the phone's render node, without X: the surfaceless display and the GBM display.
 *
 * It is the two displays a plain GL client (and Chrome's GPU process) makes before it draws, and the answer zink's
 * device choice gives for each - the round-26 regression was visible only here and in Chrome's log:
 *
 *   MESA: error: ZINK: failed to choose pdev        (Turnip on KGSL does not advertise VK_EXT_physical_device_drm,
 *   surfaceless  renderer=llvmpipe (LLVM 22.1.2)     so the render node's major/minor matched no device, and with
 *   gbm          EGL 1.5 vendor=Mesa Project        more than one physical device enumerated the screen fell back
 *                                                    to llvmpipe - and gbm_bo_import with it)
 *
 * Build and run on the phone (the image has libEGL/libgbm, no EGL or GBM development headers: both are dlopened, the
 * types here are opaque):
 *
 *   gcc -O2 -o pdev-probe pdev-probe.c -ldl
 *   MESA_LOADER_DRIVER_OVERRIDE=zink ./pdev-probe             # a session's ICD list
 *   xdesx-gpu-run turnip ./pdev-probe                          # ...and with one ICD named
 *   ./pdev-probe                                               # in a vendor session, the vendor ICD
 *
 * Expected: `renderer=zink Vulkan 1.4(Adreno (TM) 830v1 (MESA_TURNIP))` for both displays in a Turnip session and
 * `zink Vulkan 1.3(Adreno (TM) 830 (QUALCOMM_PROPRIETARY))` in a vendor one; llvmpipe or llvmpipe plus the "failed to
 * choose pdev" line is the regression (linux/hwvideo/README.md, round 26).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <dlfcn.h>

typedef void *EGLDisplay, *EGLConfig, *EGLContext, *EGLSurface;
typedef int EGLint;
typedef unsigned int EGLBoolean;
typedef unsigned int EGLenum;

#define EGL_NO_DISPLAY ((EGLDisplay)0)
#define EGL_NO_CONTEXT ((EGLContext)0)
#define EGL_NO_SURFACE ((EGLSurface)0)
#define EGL_DEFAULT_DISPLAY ((void *)0)
#define EGL_VENDOR 0x3053
#define EGL_OPENGL_API 0x30A2
#define EGL_SURFACE_TYPE 0x3033
#define EGL_PBUFFER_BIT 0x0001
#define EGL_RENDERABLE_TYPE 0x3040
#define EGL_OPENGL_BIT 0x0008
#define EGL_NONE 0x3038
#define EGL_CONTEXT_MAJOR_VERSION 0x3098
#define EGL_CONTEXT_MINOR_VERSION 0x30FB
#define EGL_CONTEXT_OPENGL_PROFILE_MASK 0x30FD
#define EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT 0x0001
#define EGL_PLATFORM_GBM_KHR 0x31D7
#define EGL_PLATFORM_SURFACELESS_MESA 0x31DD

static EGLDisplay (*p_eglGetPlatformDisplay)(EGLenum, void *, const EGLint *);
static EGLBoolean (*p_eglInitialize)(EGLDisplay, EGLint *, EGLint *);
static const char *(*p_eglQueryString)(EGLDisplay, EGLint);
static EGLBoolean (*p_eglBindAPI)(EGLenum);
static EGLBoolean (*p_eglChooseConfig)(EGLDisplay, const EGLint *, EGLConfig *, EGLint, EGLint *);
static EGLContext (*p_eglCreateContext)(EGLDisplay, EGLConfig, EGLContext, const EGLint *);
static EGLBoolean (*p_eglMakeCurrent)(EGLDisplay, EGLSurface, EGLSurface, EGLContext);
static EGLint (*p_eglGetError)(void);
static void *(*p_eglGetProcAddress)(const char *);

static void renderer(EGLDisplay dpy, const char *what)
{
   if (dpy == EGL_NO_DISPLAY) {
      printf("%-12s eglGetPlatformDisplay -> EGL_NO_DISPLAY\n", what);
      return;
   }
   EGLint major = 0, minor = 0;
   if (!p_eglInitialize(dpy, &major, &minor)) {
      printf("%-12s eglInitialize failed 0x%x\n", what, p_eglGetError());
      return;
   }
   printf("%-12s EGL %d.%d vendor=%s\n", what, major, minor, p_eglQueryString(dpy, EGL_VENDOR));
   if (!p_eglBindAPI(EGL_OPENGL_API)) {
      printf("%-12s eglBindAPI(OPENGL) failed 0x%x\n", what, p_eglGetError());
      return;
   }
   /* A pbuffer config is the only one a display without a window has, and it is enough to ask for a renderer. */
   EGLint cfg_attrs[] = { EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE,
                          EGL_OPENGL_BIT, EGL_NONE };
   EGLConfig cfg = NULL;
   EGLint n = 0;
   if (!p_eglChooseConfig(dpy, cfg_attrs, &cfg, 1, &n) || n == 0) {
      printf("%-12s no pbuffer config (a GBM display has none: its own GL is the one EGL would draw with)\n", what);
      return;
   }
   EGLint ctx_attrs[] = { EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 3,
                          EGL_CONTEXT_OPENGL_PROFILE_MASK,
                          EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE };
   EGLContext ctx = p_eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, ctx_attrs);
   if (ctx == EGL_NO_CONTEXT) {
      printf("%-12s eglCreateContext failed 0x%x\n", what, p_eglGetError());
      return;
   }
   if (!p_eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx)) {
      printf("%-12s eglMakeCurrent failed 0x%x\n", what, p_eglGetError());
      return;
   }
   const char *(*get_string)(unsigned) = (const char *(*)(unsigned))p_eglGetProcAddress("glGetString");
   printf("%-12s renderer=%s\n", what, get_string ? get_string(0x1F01) : "?");
}

int main(int argc, char **argv)
{
   const char *path = argc > 1 ? argv[1] : "/dev/dri/renderD128";

   void *egl = dlopen("libEGL.so.1", RTLD_NOW);
   void *gbmlib = dlopen("libgbm.so.1", RTLD_NOW);
   if (!egl || !gbmlib) {
      printf("dlopen: egl=%s gbm=%s\n", egl ? "ok" : "failed", gbmlib ? "ok" : "failed");
      return 1;
   }
#define L(v, n) do { *(void **)&v = dlsym(egl, n); if (!v) { printf("missing %s\n", n); return 1; } } while (0)
   L(p_eglGetPlatformDisplay, "eglGetPlatformDisplay");
   L(p_eglInitialize, "eglInitialize");
   L(p_eglQueryString, "eglQueryString");
   L(p_eglBindAPI, "eglBindAPI");
   L(p_eglChooseConfig, "eglChooseConfig");
   L(p_eglCreateContext, "eglCreateContext");
   L(p_eglMakeCurrent, "eglMakeCurrent");
   L(p_eglGetError, "eglGetError");
   L(p_eglGetProcAddress, "eglGetProcAddress");
#undef L
   void *(*gbm_create_device)(int) = dlsym(gbmlib, "gbm_create_device");
   const char *(*gbm_device_get_backend_name)(void *) = dlsym(gbmlib, "gbm_device_get_backend_name");

   printf("MESA_LOADER_DRIVER_OVERRIDE=%s VK_DRIVER_FILES=%s\n",
          getenv("MESA_LOADER_DRIVER_OVERRIDE") ? getenv("MESA_LOADER_DRIVER_OVERRIDE") : "-",
          getenv("VK_DRIVER_FILES") ? getenv("VK_DRIVER_FILES") : "-");

   renderer(p_eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, NULL),
            "surfaceless");

   int fd = open(path, O_RDWR | O_CLOEXEC);
   if (fd < 0) {
      printf("%-12s open %s: %s\n", "gbm", path, strerror(errno));
      return 1;
   }
   void *gbm = gbm_create_device(fd);
   if (!gbm) {
      printf("%-12s gbm_create_device(%s) failed: %s\n", "gbm", path, strerror(errno));
      return 1;
   }
   printf("%-12s gbm_create_device ok, backend=%s\n", "gbm",
          gbm_device_get_backend_name ? gbm_device_get_backend_name(gbm) : "?");
   renderer(p_eglGetPlatformDisplay(EGL_PLATFORM_GBM_KHR, gbm, NULL), "gbm");
   return 0;
}
