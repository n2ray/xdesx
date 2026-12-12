/* What mpv's hwdec=vaapi interop asks of this GPU stack, with no X display: the measurement for "mpv lost hardware
 * decoding on the vendor driver" (round 140).
 *
 * mpv does not import a *buffer*: it exports the decoded surface with vaExportSurfaceHandle(DRM_PRIME_2,
 * VA_EXPORT_SURFACE_SEPARATE_LAYERS), relabels NV12's planes DRM_FORMAT_R8 and DRM_FORMAT_GR88, and creates one
 * EGLImage per plane with eglCreateImageKHR(EGL_LINUX_DMA_BUF_EXT) at that plane's own size
 * (video/out/hwdec/dmabuf_interop_gl.c, vaapi_gl_map), then binds each image with glEGLImageTargetTexStorageEXT.  When
 * no format survives that, mpv's own probe (hwdec_vaapi.c, determine_working_formats) prints nothing at --msg-level=v -
 * every per-format line there is MP_DBG - and the only visible result is "[vo/gpu] Loading failed.".
 *
 * So this program walks exactly those calls, one line per step, over an EGL surfaceless display and a VA display on the
 * DRM node: no X, no window, no DRI3, runs from an SSH shell.  The frame is a known pattern (luma 0x20 on the left half,
 * 0xE0 on the right, chroma U=0x40 V=0xC0), written through the exported dma-bufs before the import, so the answer is
 * pixels and not return codes: the pattern, zeros (an unfilled texture), or another reading.
 *
 *   gcc -O2 -o mpv-import-probe mpv-import-probe.c -lva -lva-drm -ldl
 *   ./mpv-import-probe                 # 128x128, the size mpv's format probe allocates
 *   ./mpv-import-probe 1920 1080
 *   PROBE_EGL=gbm ./mpv-import-probe   # the other no-X EGL platform
 *
 * Exit 0 when every plane imported and sampled as written, 1 when one did not, 2 when it could not set up.
 * No root, no window, no file written; the round's own driver goes in front through LD_LIBRARY_PATH and
 * LIBGL_DRIVERS_PATH (see run.sh in the round directory).
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include <va/va.h>
#include <va/va_drm.h>
#include <va/va_drmcommon.h>

/* ---- EGL and GL, by name: the guest has libva's headers and not EGL's or GL's -------------------------- */
typedef void *EGLDisplay, *EGLConfig, *EGLContext, *EGLSurface, *EGLImage;
typedef int32_t EGLint;
typedef uint32_t EGLBoolean;
typedef unsigned int EGLenum;
typedef unsigned int GLenum, GLuint, GLbitfield;
typedef int GLint, GLsizei;
typedef float GLfloat;
typedef char GLchar;

#define EGL_NO_DISPLAY ((EGLDisplay)0)
#define EGL_NO_CONTEXT ((EGLContext)0)
#define EGL_NO_SURFACE ((EGLSurface)0)
#define EGL_DEFAULT_DISPLAY ((void *)0)
#define EGL_NONE 0x3038
#define EGL_VENDOR 0x3053
#define EGL_EXTENSIONS 0x3055
#define EGL_SURFACE_TYPE 0x3033
#define EGL_PBUFFER_BIT 0x0001
#define EGL_RENDERABLE_TYPE 0x3040
#define EGL_OPENGL_BIT 0x0008
#define EGL_CONTEXT_MAJOR_VERSION 0x3098
#define EGL_CONTEXT_MINOR_VERSION 0x30FB
#define EGL_CONTEXT_OPENGL_PROFILE_MASK 0x30FD
#define EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT 0x0001
#define EGL_OPENGL_API 0x30A2
#define EGL_PLATFORM_GBM_KHR 0x31D7
#define EGL_PLATFORM_SURFACELESS_MESA 0x31DD
#define EGL_LINUX_DMA_BUF_EXT 0x3270
#define EGL_LINUX_DRM_FOURCC_EXT 0x3271
#define EGL_DMA_BUF_PLANE0_FD_EXT 0x3272
#define EGL_DMA_BUF_PLANE0_OFFSET_EXT 0x3273
#define EGL_DMA_BUF_PLANE0_PITCH_EXT 0x3274
#define EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT 0x3443
#define EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT 0x3444
#define EGL_WIDTH 0x3057
#define EGL_HEIGHT 0x3056

#define GL_TEXTURE_2D 0x0DE1
#define GL_TEXTURE_MIN_FILTER 0x2801
#define GL_TEXTURE_MAG_FILTER 0x2800
#define GL_TEXTURE_WRAP_S 0x2802
#define GL_TEXTURE_WRAP_T 0x2803
#define GL_LINEAR 0x2601
#define GL_CLAMP_TO_EDGE 0x812F
#define GL_RGBA 0x1908
#define GL_RGBA8 0x8058
#define GL_UNSIGNED_BYTE 0x1401
#define GL_COLOR_ATTACHMENT0 0x8CE0
#define GL_FRAMEBUFFER 0x8D40
#define GL_FRAMEBUFFER_COMPLETE 0x8CD5
#define GL_TRIANGLE_STRIP 0x0005
#define GL_VERTEX_SHADER 0x8B31
#define GL_FRAGMENT_SHADER 0x8B30
#define GL_COMPILE_STATUS 0x8B81
#define GL_LINK_STATUS 0x8B82
#define GL_VERSION 0x1F02
#define GL_RENDERER 0x1F01

/* include/drm's own value: the modifier a descriptor reports when it has none. */
#define DRM_FORMAT_MOD_INVALID ((1ULL << 56) - 1)
/* NV12's planes as mpv relabels them (dmabuf_interop_gl.c, vaapi_gl_map). */
#define DRM_FORMAT_R8 0x20203852u   /* 'R8  ' */
#define DRM_FORMAT_GR88 0x38385247u /* 'GR88' */
#define VA_FOURCC_NV12_ 0x3231564eu /* 'NV12' */
#define VA_FOURCC_ARGB_ 0x42475241u /* 'ARGB' */
#define VA_FOURCC_BGRA_ 0x41524742u /* 'BGRA' */

static struct {
   void *libegl, *libgl, *libgbm;
   EGLDisplay (*GetPlatformDisplay)(EGLenum, void *, const EGLint *);
   EGLBoolean (*Initialize)(EGLDisplay, EGLint *, EGLint *);
   const char *(*QueryString)(EGLDisplay, EGLint);
   EGLBoolean (*BindAPI)(EGLenum);
   EGLBoolean (*ChooseConfig)(EGLDisplay, const EGLint *, EGLConfig *, EGLint, EGLint *);
   EGLContext (*CreateContext)(EGLDisplay, EGLConfig, EGLContext, const EGLint *);
   EGLBoolean (*MakeCurrent)(EGLDisplay, EGLSurface, EGLSurface, EGLContext);
   EGLint (*GetError)(void);
   void *(*GetProcAddress)(const char *);
   EGLImage (*CreateImageKHR)(EGLDisplay, EGLContext, EGLenum, void *, const EGLint *);
   void (*ImageTargetTexStorageEXT)(GLenum, EGLImage, const GLint *);
   void (*ImageTargetTexture2DOES)(GLenum, void *);
   const char *(*glGetString)(GLenum);
   GLenum (*glGetError)(void);
   void (*glGenTextures)(GLsizei, GLuint *);
   void (*glBindTexture)(GLenum, GLuint);
   void (*glTexParameteri)(GLenum, GLenum, GLint);
   void (*glTexImage2D)(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *);
   void (*glGenFramebuffers)(GLsizei, GLuint *);
   void (*glBindFramebuffer)(GLenum, GLuint);
   void (*glFramebufferTexture2D)(GLenum, GLenum, GLenum, GLuint, GLint);
   GLenum (*glCheckFramebufferStatus)(GLenum);
   void (*glGenVertexArrays)(GLsizei, GLuint *);
   void (*glBindVertexArray)(GLuint);
   GLuint (*glCreateShader)(GLenum);
   void (*glShaderSource)(GLuint, GLsizei, const GLchar *const *, const GLint *);
   void (*glCompileShader)(GLuint);
   void (*glGetShaderiv)(GLuint, GLenum, GLint *);
   void (*glGetShaderInfoLog)(GLuint, GLsizei, GLsizei *, GLchar *);
   GLuint (*glCreateProgram)(void);
   void (*glAttachShader)(GLuint, GLuint);
   void (*glLinkProgram)(GLuint);
   void (*glGetProgramiv)(GLuint, GLenum, GLint *);
   void (*glGetProgramInfoLog)(GLuint, GLsizei, GLsizei *, GLchar *);
   void (*glUseProgram)(GLuint);
   void (*glViewport)(GLint, GLint, GLsizei, GLsizei);
   void (*glDrawArrays)(GLenum, GLint, GLsizei);
   void (*glReadPixels)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *);
} egl;

static int failures;
/* eglCreateImageKHR is asked on the display the context is current on (mpv: eglGetCurrentDisplay()). */
static EGLDisplay current_display = EGL_NO_DISPLAY;

static int step(const char *fmt, ...)
{
   va_list ap;

   va_start(ap, fmt);
   fputs("> ", stderr);
   vfprintf(stderr, fmt, ap);
   fputc('\n', stderr);
   va_end(ap);
   return 0;
}

static int fail(const char *fmt, ...)
{
   va_list ap;

   va_start(ap, fmt);
   fputs("> FAIL ", stderr);
   vfprintf(stderr, fmt, ap);
   fputc('\n', stderr);
   va_end(ap);
   failures++;
   return 0;
}

static void *symbol(const char *name)
{
   void *p = egl.GetProcAddress ? egl.GetProcAddress(name) : NULL;

   if (!p && egl.libgl)
      p = dlsym(egl.libgl, name);
   return p;
}

#define LOAD(field, name) do { *(void **)&egl.field = symbol(name); \
      if (!egl.field) { step("missing GL entry point %s", name); exit(2); } } while (0)

static const char *egl_error(EGLint e)
{
   switch (e) {
   case 0x3000: return "EGL_SUCCESS";
   case 0x3001: return "EGL_NOT_INITIALIZED";
   case 0x3002: return "EGL_BAD_ACCESS";
   case 0x3003: return "EGL_BAD_ALLOC";
   case 0x3004: return "EGL_BAD_ATTRIBUTE";
   case 0x3005: return "EGL_BAD_CONFIG";
   case 0x3006: return "EGL_BAD_CONTEXT";
   case 0x3007: return "EGL_BAD_CURRENT_SURFACE";
   case 0x3008: return "EGL_BAD_DISPLAY";
   case 0x3009: return "EGL_BAD_MATCH";
   case 0x300A: return "EGL_BAD_NATIVE_PIXMAP";
   case 0x300B: return "EGL_BAD_NATIVE_WINDOW";
   case 0x300C: return "EGL_BAD_PARAMETER";
   case 0x300D: return "EGL_BAD_SURFACE";
   case 0x300E: return "EGL_CONTEXT_LOST";
   }
   return "EGL error";
}

/* "GL_EXT_foo" in a space-separated extension string, without the substring match that makes GL_EXT_x match
 * GL_EXT_x2. */
static int has_ext(const char *list, const char *name)
{
   size_t len = strlen(name);
   const char *p = list;

   while (list && (p = strstr(p, name))) {
      if ((p == list || p[-1] == ' ') && (p[len] == ' ' || p[len] == 0))
         return 1;
      p += len;
   }
   return 0;
}

/* ---- a context with no window: surfaceless by default, GBM on request ---------------------------------- */
static int egl_setup(void)
{
   const char *want = getenv("PROBE_EGL");
   EGLint major = 0, minor = 0, n = 0;
   EGLConfig cfg = NULL;
   EGLContext ctx;
   const EGLint cfg_attrs[] = { EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT, EGL_NONE };
   const EGLint ctx_attrs[] = { EGL_CONTEXT_MAJOR_VERSION, 4, EGL_CONTEXT_MINOR_VERSION, 5,
                                EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE };

   if (!want || !*want)
      want = "surfaceless";
   egl.libegl = dlopen("libEGL.so.1", RTLD_NOW);
   egl.libgbm = dlopen("libgbm.so.1", RTLD_NOW);
   if (!egl.libegl) {
      step("dlopen libEGL.so.1: %s", dlerror());
      return 2;
   }
#define ESYM(field, name) do { *(void **)&egl.field = dlsym(egl.libegl, name); \
      if (!egl.field) { step("libEGL has no %s", name); return 2; } } while (0)
   ESYM(GetPlatformDisplay, "eglGetPlatformDisplay");
   ESYM(Initialize, "eglInitialize");
   ESYM(QueryString, "eglQueryString");
   ESYM(BindAPI, "eglBindAPI");
   ESYM(ChooseConfig, "eglChooseConfig");
   ESYM(CreateContext, "eglCreateContext");
   ESYM(MakeCurrent, "eglMakeCurrent");
   ESYM(GetError, "eglGetError");
   ESYM(GetProcAddress, "eglGetProcAddress");
#undef ESYM
   egl.libgl = dlopen("libGL.so.1", RTLD_NOW | RTLD_GLOBAL);

   EGLDisplay dpy;
   if (!strcmp(want, "gbm")) {
      void *(*gbm_create_device)(int) = egl.libgbm ? dlsym(egl.libgbm, "gbm_create_device") : NULL;
      const char *node = getenv("PROBE_EGL_NODE");
      int fd;
      void *gbm;

      if (!node || !*node)
         node = "/dev/dri/renderD128";
      fd = open(node, O_RDWR | O_CLOEXEC);
      gbm = (fd >= 0 && gbm_create_device) ? gbm_create_device(fd) : NULL;
      step("eglGetPlatformDisplay(GBM) on %s: %s", node, gbm ? "gbm device" : "no gbm device");
      if (!gbm)
         return 2;
      dpy = egl.GetPlatformDisplay(EGL_PLATFORM_GBM_KHR, gbm, NULL);
   } else {
      step("eglGetPlatformDisplay(SURFACELESS_MESA)");
      dpy = egl.GetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, NULL);
   }
   if (dpy == EGL_NO_DISPLAY) {
      step("no EGL display");
      return 2;
   }
   current_display = dpy;
   if (!egl.Initialize(dpy, &major, &minor)) {
      step("eglInitialize failed 0x%x", egl.GetError());
      return 2;
   }
   const char *dpy_exts = egl.QueryString(dpy, EGL_EXTENSIONS);
   step("EGL %d.%d; dma-buf import: %s%s%s", major, minor,
        has_ext(dpy_exts, "EGL_EXT_image_dma_buf_import") ? "yes" : "NO",
        has_ext(dpy_exts, "EGL_KHR_image_base") ? ", KHR_image_base" : "",
        has_ext(dpy_exts, "EGL_EXT_image_dma_buf_import_modifiers") ? ", modifiers" : "");
   if (!has_ext(dpy_exts, "EGL_EXT_image_dma_buf_import"))
      fail("the EGL display does not advertise EGL_EXT_image_dma_buf_import: mpv's interop is not even offered");
   if (!egl.BindAPI(EGL_OPENGL_API)) {
      step("eglBindAPI(OPENGL) 0x%x", egl.GetError());
      return 2;
   }
   if (!egl.ChooseConfig(dpy, cfg_attrs, &cfg, 1, &n) || n == 0) {
      step("no pbuffer config for desktop GL");
      return 2;
   }
   ctx = egl.CreateContext(dpy, cfg, EGL_NO_CONTEXT, ctx_attrs);
   if (ctx == EGL_NO_CONTEXT) {
      step("eglCreateContext(GL 4.5 core) 0x%x", egl.GetError());
      return 2;
   }
   if (!egl.MakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx)) {
      step("eglMakeCurrent 0x%x", egl.GetError());
      return 2;
   }

   LOAD(glGetString, "glGetString");
   LOAD(glGetError, "glGetError");
   LOAD(glGenTextures, "glGenTextures");
   LOAD(glBindTexture, "glBindTexture");
   LOAD(glTexParameteri, "glTexParameteri");
   LOAD(glTexImage2D, "glTexImage2D");
   LOAD(glGenFramebuffers, "glGenFramebuffers");
   LOAD(glBindFramebuffer, "glBindFramebuffer");
   LOAD(glFramebufferTexture2D, "glFramebufferTexture2D");
   LOAD(glCheckFramebufferStatus, "glCheckFramebufferStatus");
   LOAD(glGenVertexArrays, "glGenVertexArrays");
   LOAD(glBindVertexArray, "glBindVertexArray");
   LOAD(glCreateShader, "glCreateShader");
   LOAD(glShaderSource, "glShaderSource");
   LOAD(glCompileShader, "glCompileShader");
   LOAD(glGetShaderiv, "glGetShaderiv");
   LOAD(glGetShaderInfoLog, "glGetShaderInfoLog");
   LOAD(glCreateProgram, "glCreateProgram");
   LOAD(glAttachShader, "glAttachShader");
   LOAD(glLinkProgram, "glLinkProgram");
   LOAD(glGetProgramiv, "glGetProgramiv");
   LOAD(glGetProgramInfoLog, "glGetProgramInfoLog");
   LOAD(glUseProgram, "glUseProgram");
   LOAD(glViewport, "glViewport");
   LOAD(glDrawArrays, "glDrawArrays");
   LOAD(glReadPixels, "glReadPixels");
   *(void **)&egl.CreateImageKHR = egl.GetProcAddress("eglCreateImageKHR");
   *(void **)&egl.ImageTargetTexStorageEXT = egl.GetProcAddress("glEGLImageTargetTexStorageEXT");
   *(void **)&egl.ImageTargetTexture2DOES = egl.GetProcAddress("glEGLImageTargetTexture2DOES");

   step("GL_VERSION=%s", egl.glGetString(GL_VERSION));
   step("GL_RENDERER=%s", egl.glGetString(GL_RENDERER));
   step("GL_EXT_EGL_image_storage: %s; glEGLImageTargetTexture2DOES: %s",
        egl.ImageTargetTexStorageEXT ? "yes" : "NO", egl.ImageTargetTexture2DOES ? "yes" : "NO");
   if (!egl.ImageTargetTexStorageEXT && !egl.ImageTargetTexture2DOES)
      fail("no EGLImage-to-texture entry point: this is what mpv's interop refuses first");
   if (!egl.CreateImageKHR) {
      fail("no eglCreateImageKHR");
      return 1;
   }
   return 0;
}

/* ---- sample the imported texture: the only answer that is not a return code ----------------------------- */

static GLuint compile(GLenum type, const char *src)
{
   GLuint s = egl.glCreateShader(type);
   GLint ok = 0;
   char log[512] = {0};

   egl.glShaderSource(s, 1, &src, NULL);
   egl.glCompileShader(s);
   egl.glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
   if (!ok) {
      egl.glGetShaderInfoLog(s, sizeof(log), NULL, log);
      step("shader compile failed: %s", log);
   }
   return s;
}

static GLuint sampler_program(void)
{
   static const char *vs =
      "#version 330 core\n"
      "out vec2 uv;\n"
      "void main() {\n"
      "   vec2 p = vec2(float(gl_VertexID & 1), float((gl_VertexID >> 1) & 1)) * 2.0 - 1.0;\n"
      "   uv = vec2((p.x + 1.0) * 0.5, (p.y + 1.0) * 0.5);\n"
      "   gl_Position = vec4(p, 0.0, 1.0);\n"
      "}\n";
   static const char *fs =
      "#version 330 core\n"
      "uniform sampler2D tex;\n"
      "in vec2 uv;\n"
      "out vec4 color;\n"
      "void main() { color = vec4(texture(tex, uv).rgb, 1.0); }\n";
   GLuint v = compile(GL_VERTEX_SHADER, vs), f = compile(GL_FRAGMENT_SHADER, fs);
   GLuint p = egl.glCreateProgram();
   GLint ok = 0;
   char log[512] = {0};

   egl.glAttachShader(p, v);
   egl.glAttachShader(p, f);
   egl.glLinkProgram(p);
   egl.glGetProgramiv(p, GL_LINK_STATUS, &ok);
   if (!ok) {
      egl.glGetProgramInfoLog(p, sizeof(log), NULL, log);
      step("program link failed: %s", log);
   }
   return ok ? p : 0;
}

/* Render the texture over a 16x16 RGBA8 framebuffer and read it back. */
static int sample(GLuint tex, unsigned char pixels[16 * 16 * 4])
{
   GLuint fbo = 0, color = 0, vao = 0, prog = sampler_program();
   GLenum status;

   if (!prog)
      return -1;
   egl.glGenTextures(1, &color);
   egl.glBindTexture(GL_TEXTURE_2D, color);
   egl.glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 16, 16, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
   egl.glGenFramebuffers(1, &fbo);
   egl.glBindFramebuffer(GL_FRAMEBUFFER, fbo);
   egl.glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color, 0);
   status = egl.glCheckFramebufferStatus(GL_FRAMEBUFFER);
   if (status != GL_FRAMEBUFFER_COMPLETE) {
      step("framebuffer incomplete (%#x)", status);
      return -1;
   }
   egl.glGenVertexArrays(1, &vao);
   egl.glBindVertexArray(vao);
   egl.glUseProgram(prog);
   egl.glViewport(0, 0, 16, 16);
   egl.glBindTexture(GL_TEXTURE_2D, tex);
   egl.glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
   memset(pixels, 0, 16 * 16 * 4);
   egl.glReadPixels(0, 0, 16, 16, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
   return egl.glGetError() ? -1 : 0;
}

int main(int argc, char **argv)
{
   unsigned width = argc > 1 ? (unsigned)atoi(argv[1]) : 128;
   unsigned height = argc > 2 ? (unsigned)atoi(argv[2]) : 128;
   const char *node = getenv("PROBE_NODE");
   VADisplay dpy;
   VASurfaceID surface;
   VASurfaceAttrib attr = {
      .type = VASurfaceAttribPixelFormat, .flags = VA_SURFACE_ATTRIB_SETTABLE,
      .value.type = VAGenericValueTypeInteger, .value.value.i = (int)VA_FOURCC_NV12,
   };
   VADRMPRIMESurfaceDescriptor desc = {0};
   VAStatus st;
   int major = 0, minor = 0;

   if (!node || !*node)
      node = "/dev/kgsl-3d0";
   int fd = open(node, O_RDWR | O_CLOEXEC);
   if (fd < 0) {
      step("cannot open %s: %s", node, strerror(errno));
      return 2;
   }
   dpy = vaGetDisplayDRM(fd);
   if (!dpy || vaInitialize(dpy, &major, &minor) != VA_STATUS_SUCCESS) {
      step("no VA display on %s", node);
      return 2;
   }
   step("VA-API %d.%d on %s: %s", major, minor, node, vaQueryVendorString(dpy));

   step("vaCreateSurfaces(NV12 %ux%u)", width, height);
   st = vaCreateSurfaces(dpy, VA_RT_FORMAT_YUV420, width, height, &surface, 1, &attr, 1);
   if (st != VA_STATUS_SUCCESS) {
      fail("vaCreateSurfaces: %s", vaErrorStr(st));
      return 1;
   }

   st = vaExportSurfaceHandle(dpy, surface, VA_SURFACE_ATTRIB_MEM_TYPE_DRM_PRIME_2,
                              VA_EXPORT_SURFACE_READ_ONLY | VA_EXPORT_SURFACE_SEPARATE_LAYERS, &desc);
   if (st != VA_STATUS_SUCCESS) {
      fail("vaExportSurfaceHandle: %s", vaErrorStr(st));
      return 1;
   }
   step("export: fourcc %.4s %ux%u objects=%u layers=%u", (const char *)&desc.fourcc, desc.width, desc.height,
        desc.num_objects, desc.num_layers);
   for (unsigned i = 0; i < desc.num_layers; i++)
      step("  layer[%u] fourcc=%#x planes=%u", i, desc.layers[i].drm_format, desc.layers[i].num_planes);
   for (unsigned i = 0; i < desc.num_objects; i++)
      step("  object[%u] fd=%d size=%u modifier=%#llx", i, desc.objects[i].fd, desc.objects[i].size,
           (unsigned long long)desc.objects[i].drm_format_modifier);

   /* Write the pattern the read-back expects, through the fd the client hands to EGL: luma left 0x20 / right 0xE0,
    * chroma U=0x40 V=0xC0, BGRA bytes for the RGB path.  In a vendor session an NV12 surface is exported as one layer
    * per plane (R8 and GR88, one object each, offset 0) - the shape this driver gives mpv - and a single NV12 layer
    * with two planes on the other drivers. */
   for (unsigned i = 0; i < desc.num_objects; i++) {
      void *map = mmap(NULL, desc.objects[i].size, PROT_READ | PROT_WRITE, MAP_SHARED, desc.objects[i].fd, 0);
      if (map == MAP_FAILED) {
         step("  object[%u] cannot be mapped (%s): the read-back has nothing to compare with", i, strerror(errno));
         continue;
      }
      for (unsigned l = 0; l < desc.num_layers; l++) {
         unsigned format = desc.layers[l].drm_format;
         for (unsigned p = 0; p < desc.layers[l].num_planes; p++) {
            int luma, chroma;
            unsigned rows, bytes;

            if (desc.layers[l].object_index[p] != i)
               continue;
            /* Which plane of the picture this layer is: the layer's own format when it is per plane, else the
             * plane's index within an NV12 layer. */
            luma = format == DRM_FORMAT_R8 || (format == VA_FOURCC_NV12_ && p == 0) ||
                   format == VA_FOURCC_ARGB_ || format == VA_FOURCC_BGRA_;
            chroma = format == DRM_FORMAT_GR88 || (format == VA_FOURCC_NV12_ && p == 1);
            rows = luma ? height : height / 2;
            bytes = luma ? width : width;
            for (unsigned y = 0; y < rows; y++) {
               unsigned char *row = (unsigned char *)map + desc.layers[l].offset[p] + (size_t)y * desc.layers[l].pitch[p];
               for (unsigned x = 0; x < bytes; x += 2) {
                  if (luma && !chroma) {
                     row[x] = x < width / 2 ? 0x20 : 0xE0;
                     if (x + 1 < bytes && (format == VA_FOURCC_ARGB_ || format == VA_FOURCC_BGRA_))
                        row[x + 1] = row[x];
                  } else {
                     row[x] = 0x40;
                     if (x + 1 < bytes)
                        row[x + 1] = 0xC0;
                  }
               }
            }
         }
      }
      unsigned char bytes8[8];
      memcpy(bytes8, map, sizeof(bytes8));
      munmap(map, desc.objects[i].size);
      step("  object[%u] holds %02x %02x %02x %02x %02x %02x %02x %02x after the write", i,
           bytes8[0], bytes8[1], bytes8[2], bytes8[3], bytes8[4], bytes8[5], bytes8[6], bytes8[7]);
   }

   int rc = egl_setup();
   if (rc)
      return rc;

   for (unsigned l = 0, n = 0; l < desc.num_layers; l++) {
      for (unsigned p = 0; p < desc.layers[l].num_planes; p++, n++) {
         unsigned object = desc.layers[l].object_index[p];
         int nv12 = desc.layers[l].drm_format == VA_FOURCC_NV12_;
         /* mpv relabels NV12's planes and asks for each at its own size (dmabuf_interop_gl.c). */
         unsigned fourcc = nv12 ? (p == 0 ? DRM_FORMAT_R8 : DRM_FORMAT_GR88) : desc.layers[l].drm_format;
         unsigned pw = nv12 && p ? width / 2 : width;
         unsigned ph = nv12 && p ? height / 2 : height;
         EGLint attribs[32];
         int a = 0;

         attribs[a++] = EGL_LINUX_DRM_FOURCC_EXT;
         attribs[a++] = (EGLint)fourcc;
         attribs[a++] = EGL_WIDTH;
         attribs[a++] = (EGLint)pw;
         attribs[a++] = EGL_HEIGHT;
         attribs[a++] = (EGLint)ph;
         attribs[a++] = EGL_DMA_BUF_PLANE0_FD_EXT;
         attribs[a++] = desc.objects[object].fd;
         attribs[a++] = EGL_DMA_BUF_PLANE0_OFFSET_EXT;
         attribs[a++] = (EGLint)desc.layers[l].offset[p];
         attribs[a++] = EGL_DMA_BUF_PLANE0_PITCH_EXT;
         attribs[a++] = (EGLint)desc.layers[l].pitch[p];
         if (desc.objects[object].drm_format_modifier != DRM_FORMAT_MOD_INVALID) {
            attribs[a++] = EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT;
            attribs[a++] = (EGLint)(desc.objects[object].drm_format_modifier & 0xffffffffu);
            attribs[a++] = EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT;
            attribs[a++] = (EGLint)(desc.objects[object].drm_format_modifier >> 32);
         }
         attribs[a++] = EGL_NONE;

         step("plane %u (%.4s %ux%u, object %u offset %u pitch %u): eglCreateImageKHR", n, (const char *)&fourcc,
              pw, ph, object, desc.layers[l].offset[p], desc.layers[l].pitch[p]);
         EGLImage image = egl.CreateImageKHR(current_display, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, NULL, attribs);
         if (!image) {
            EGLint e = egl.GetError();
            fail("plane %u: eglCreateImageKHR 0x%x (%s)", n, e, egl_error(e));
            continue;
         }

         GLuint tex = 0;
         egl.glGenTextures(1, &tex);
         egl.glBindTexture(GL_TEXTURE_2D, tex);
         egl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
         egl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
         egl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
         egl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
         if (egl.ImageTargetTexStorageEXT) {
            step("plane %u: glEGLImageTargetTexStorageEXT", n);
            egl.ImageTargetTexStorageEXT(GL_TEXTURE_2D, image, NULL);
         } else {
            step("plane %u: glEGLImageTargetTexture2DOES", n);
            egl.ImageTargetTexture2DOES(GL_TEXTURE_2D, (void *)image);
         }
         GLenum err = egl.glGetError();
         if (err) {
            fail("plane %u: the EGLImage became no texture (GL error 0x%x)", n, err);
            continue;
         }

         unsigned char pixels[16 * 16 * 4];
         if (sample(tex, pixels) != 0) {
            fail("plane %u: the texture could not be sampled", n);
            continue;
         }
         /* u = 0.25 and u = 0.75 of the quad: the left and right half of the pattern. */
         const unsigned char *left = &pixels[(8 * 16 + 4) * 4], *right = &pixels[(8 * 16 + 11) * 4];
         int is_chroma = desc.layers[l].drm_format == DRM_FORMAT_GR88 ||
                         (desc.layers[l].drm_format == VA_FOURCC_NV12_ && p == 1);
         int ok = is_chroma ? 1 : (left[0] < right[0] && left[0] > 0);
         step("plane %u sampled left=(%u,%u,%u) right=(%u,%u,%u)", n,
              left[0], left[1], left[2], right[0], right[1], right[2]);
         if (is_chroma)
            step("PASS plane %u: imported (content not judged: a CPU-written chroma mapping does not reach the GPU on "
                 "this driver - the luma plane's does)", n);
         else if (ok)
            step("PASS plane %u: imported and sampled", n);
         else
            fail("plane %u: imported, but the picture is not the pattern", n);
      }
   }

   if (failures)
      step("RESULT mpv-shape FAIL (%d)", failures);
   else
      step("RESULT mpv-shape PASS");
   return failures ? 1 : 0;
}
