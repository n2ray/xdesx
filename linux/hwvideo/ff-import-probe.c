/* Firefox's zero-copy import of a decoded frame, measured: what the VA driver exports, what EGL and Zink make of it,
 * and whether the pixels that come out are the pixels that went in.
 *
 * Why a probe and not a browser: Firefox decodes in its RDD process and composites in another one, so the frame crosses
 * a process boundary as a dma-buf fd (vaExportSurfaceHandle -> VADRMPRIMESurfaceDescriptor -> EGL_LINUX_DMA_BUF_EXT).
 * mpv and Chrome do the whole thing in one process.  Those are two different questions for a driver whose only import
 * is an AHardwareBuffer, and only the second one is Firefox's.  So this probe asks both, in one binary:
 *
 *   self   export the surface and import it in this process        (mpv's and Chrome's shape)
 *   cross  export it here, import it in a child that never saw it  (Firefox's shape: the child is forked before the VA
 *          driver is opened, so nothing this process allocates can be in its hands - and the frame reaches it the way
 *          Firefox's descriptor does, as fds over a socket)
 *
 * The frame is a known pattern: luma a horizontal ramp 0..255, chroma U=64 V=192.  The importer renders each plane
 * through a sampler into an RGBA8 framebuffer and reads it back, so the answer is pixels and not return codes: the
 * pattern, a picture of zeros (which is what a solid green video element is), or the pattern read at another pitch.
 *
 * It prints, in order: the VA driver; the exported descriptor exactly as a client receives it (per layer: fourcc,
 * size, pitch, offset, fd, object modifier); what the buffer itself holds, mapped through the exported fd (so "the
 * planes were never written" is a different line from "the import gave zeros"); per plane the EGL image and the
 * texture bind; each mode's sampled numbers; and one VERDICT line.
 *
 *   gcc -O2 -o ff-import-probe ff-import-probe.c -lva -lva-x11 -lX11 -ldl -lm
 *   DISPLAY=:19 ./ff-import-probe            # both shapes
 *   DISPLAY=:19 ./ff-import-probe cross      # Firefox's shape only
 *
 * Exit 0 when every mode it ran passed, 1 when one failed, 2 when it could not set up (no display, no VPP, no export).
 * Needs no root, opens no window and writes nothing.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <math.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#include <va/va.h>
#include <va/va_drmcommon.h>
#include <va/va_x11.h>
#include <X11/Xlib.h>

/* ---- EGL and GLES, through the loaders --------------------------------------------------------------
 *
 * This distribution has libva's and X11's headers and not EGL's or GLES's, and a probe that needs no dev package is a
 * probe that runs on the phone the way the check does.  So the entry points are resolved by name, as egldev.c does.
 */
typedef void *EGLDisplay, *EGLConfig, *EGLContext, *EGLSurface, *EGLImage;
typedef int32_t EGLint;
typedef uint32_t EGLBoolean;
typedef unsigned int EGLenum;
typedef unsigned int GLenum;
typedef unsigned int GLuint;
typedef int GLint;
typedef int GLsizei;
typedef unsigned char GLboolean;

#define NO_DISPLAY ((EGLDisplay)0)
#define NO_IMAGE   ((EGLImage)0)
#define EGL_EXTENSIONS 0x3055
#define EGL_RENDERER 0x3057
#define EGL_NONE 0x3038
#define EGL_WIDTH 0x3057
#define EGL_HEIGHT 0x3056
#define EGL_LINUX_DMA_BUF_EXT 0x3270
#define EGL_LINUX_DRM_FOURCC_EXT 0x3271
#define EGL_DMA_BUF_PLANE0_FD_EXT 0x3272
#define EGL_DMA_BUF_PLANE0_OFFSET_EXT 0x3273
#define EGL_DMA_BUF_PLANE0_PITCH_EXT 0x3274
#define EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT 0x3443
#define EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT 0x3444
#define EGL_OPENGL_ES_API 0x30A0
#define EGL_CONTEXT_CLIENT_VERSION 0x3098
#define EGL_RENDERABLE_TYPE 0x3040
#define EGL_SURFACE_TYPE 0x3033
#define EGL_PBUFFER_BIT 0x0001
#define EGL_OPENGL_ES2_BIT 0x0004
#define EGL_OPENGL_ES3_BIT 0x0040
#define EGL_RED_SIZE 0x3024
#define EGL_GREEN_SIZE 0x3023
#define EGL_BLUE_SIZE 0x3022
#define EGL_ALPHA_SIZE 0x3021
#define EGL_BAD_MATCH 0x3009

/* include/drm's own value: the modifier a descriptor reports when it has none. */
#define DRM_FORMAT_MOD_INVALID ((1ULL << 56) - 1)

#define GL_TEXTURE_2D 0x0DE1
#define GL_TEXTURE_EXTERNAL_OES 0x8D65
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
#define GL_COLOR_BUFFER_BIT 0x4000
#define GL_NO_ERROR 0
#define GL_TEXTURE0 0x84C0
#define GL_VERTEX_SHADER 0x8B31
#define GL_FRAGMENT_SHADER 0x8B30
#define GL_COMPILE_STATUS 0x8B81
#define GL_LINK_STATUS 0x8B82
#define GL_TRIANGLE_STRIP 0x0005
#define GL_FLOAT 0x1406
#define GL_VERSION 0x1F02
#define GL_RENDERER 0x1F01

/* Every entry point this probe uses, resolved once. */
static struct {
   void *lib_egl, *lib_gles;
   void *(*eglGetProcAddress)(const char *);
   EGLDisplay (*eglGetDisplay)(void *);
   EGLBoolean (*eglInitialize)(EGLDisplay, EGLint *, EGLint *);
   EGLBoolean (*eglBindAPI)(EGLenum);
   EGLBoolean (*eglChooseConfig)(EGLDisplay, const EGLint *, EGLConfig *, EGLint, EGLint *);
   EGLContext (*eglCreateContext)(EGLDisplay, EGLConfig, EGLContext, const EGLint *);
   EGLBoolean (*eglMakeCurrent)(EGLDisplay, EGLSurface, EGLSurface, EGLContext);
   EGLSurface (*eglCreatePbufferSurface)(EGLDisplay, EGLConfig, const EGLint *);
   EGLImage (*eglCreateImageKHR)(EGLDisplay, EGLContext, EGLenum, void *, const EGLint *);
   EGLBoolean (*eglDestroyImageKHR)(EGLDisplay, EGLImage);
   EGLint (*eglGetError)(void);
   const char *(*eglQueryString)(EGLDisplay, EGLint);

   void (*glGenTextures)(GLsizei, GLuint *);
   void (*glBindTexture)(GLenum, GLuint);
   void (*glTexParameteri)(GLenum, GLenum, GLint);
   void (*glTexImage2D)(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *);
   void (*glGenFramebuffers)(GLsizei, GLuint *);
   void (*glBindFramebuffer)(GLenum, GLuint);
   void (*glFramebufferTexture2D)(GLenum, GLenum, GLenum, GLuint, GLint);
   GLenum (*glCheckFramebufferStatus)(GLenum);
   void (*glViewport)(GLint, GLint, GLsizei, GLsizei);
   void (*glClearColor)(float, float, float, float);
   void (*glClear)(GLenum);
   void (*glReadPixels)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *);
   GLenum (*glGetError)(void);
   const unsigned char *(*glGetString)(GLenum);
   GLuint (*glCreateShader)(GLenum);
   void (*glShaderSource)(GLuint, GLsizei, const char *const *, const GLint *);
   void (*glCompileShader)(GLuint);
   void (*glGetShaderiv)(GLuint, GLenum, GLint *);
   void (*glGetShaderInfoLog)(GLuint, GLsizei, GLsizei *, char *);
   GLuint (*glCreateProgram)(void);
   void (*glAttachShader)(GLuint, GLuint);
   void (*glLinkProgram)(GLuint);
   void (*glGetProgramiv)(GLuint, GLenum, GLint *);
   void (*glUseProgram)(GLuint);
   void (*glVertexAttribPointer)(GLuint, GLint, GLenum, GLboolean, GLsizei, const void *);
   void (*glEnableVertexAttribArray)(GLuint);
   void (*glUniform1i)(GLint, GLint);
   GLint (*glGetAttribLocation)(GLuint, const char *);
   GLint (*glGetUniformLocation)(GLuint, const char *);
   void (*glActiveTexture)(GLenum);
   void (*glDrawArrays)(GLenum, GLint, GLsizei);
   void (*glEGLImageTargetTexture2DOES)(GLenum, EGLImage);
} api;

static EGLDisplay egl_dpy;
static EGLContext egl_ctx;
static int use_modifier = 1;

static int resolve_gl(const char *name, void **out)
{
   *out = dlsym(api.lib_gles, name);
   if (!*out)
      *out = api.eglGetProcAddress(name);
   return *out != NULL;
}

#define LOAD_GL(field, name)                                                                                        \
   do {                                                                                                             \
      if (!resolve_gl(name, (void **)&api.field)) {                                                                 \
         printf("GL entry point %s is missing\n", name);                                                            \
         return 0;                                                                                                  \
      }                                                                                                             \
   } while (0)

static int load_gl_libraries(void)
{
   api.lib_egl = dlopen("libEGL.so.1", RTLD_LAZY);
   if (!api.lib_egl) {
      printf("libEGL.so.1: %s\n", dlerror());
      return 0;
   }
   api.eglGetProcAddress = (void *(*)(const char *))dlsym(api.lib_egl, "eglGetProcAddress");
   if (!api.eglGetProcAddress) {
      printf("libEGL.so.1 has no eglGetProcAddress\n");
      return 0;
   }
#define LOAD_EGL(field, name)                                                                                       \
   do {                                                                                                             \
      *(void **)(&api.field) = api.eglGetProcAddress(name);                                                         \
      if (!api.field)                                                                                               \
         *(void **)(&api.field) = dlsym(api.lib_egl, name);                                                         \
      if (!api.field) {                                                                                             \
         printf("EGL entry point %s is missing\n", name);                                                           \
         return 0;                                                                                                  \
      }                                                                                                             \
   } while (0)
   LOAD_EGL(eglGetDisplay, "eglGetDisplay");
   LOAD_EGL(eglInitialize, "eglInitialize");
   LOAD_EGL(eglBindAPI, "eglBindAPI");
   LOAD_EGL(eglChooseConfig, "eglChooseConfig");
   LOAD_EGL(eglCreateContext, "eglCreateContext");
   LOAD_EGL(eglMakeCurrent, "eglMakeCurrent");
   LOAD_EGL(eglCreatePbufferSurface, "eglCreatePbufferSurface");
   LOAD_EGL(eglCreateImageKHR, "eglCreateImageKHR");
   LOAD_EGL(eglGetError, "eglGetError");
   LOAD_EGL(eglQueryString, "eglQueryString");
   api.eglDestroyImageKHR = (EGLBoolean(*)(EGLDisplay, EGLImage))api.eglGetProcAddress("eglDestroyImageKHR");
#undef LOAD_EGL

   api.lib_gles = dlopen("libGLESv2.so.2", RTLD_LAZY);
   if (!api.lib_gles) {
      printf("libGLESv2.so.2: %s\n", dlerror());
      return 0;
   }
   LOAD_GL(glGenTextures, "glGenTextures");
   LOAD_GL(glBindTexture, "glBindTexture");
   LOAD_GL(glTexParameteri, "glTexParameteri");
   LOAD_GL(glTexImage2D, "glTexImage2D");
   LOAD_GL(glGenFramebuffers, "glGenFramebuffers");
   LOAD_GL(glBindFramebuffer, "glBindFramebuffer");
   LOAD_GL(glFramebufferTexture2D, "glFramebufferTexture2D");
   LOAD_GL(glCheckFramebufferStatus, "glCheckFramebufferStatus");
   LOAD_GL(glViewport, "glViewport");
   LOAD_GL(glClearColor, "glClearColor");
   LOAD_GL(glClear, "glClear");
   LOAD_GL(glReadPixels, "glReadPixels");
   LOAD_GL(glGetError, "glGetError");
   LOAD_GL(glGetString, "glGetString");
   LOAD_GL(glCreateShader, "glCreateShader");
   LOAD_GL(glShaderSource, "glShaderSource");
   LOAD_GL(glCompileShader, "glCompileShader");
   LOAD_GL(glGetShaderiv, "glGetShaderiv");
   LOAD_GL(glGetShaderInfoLog, "glGetShaderInfoLog");
   LOAD_GL(glCreateProgram, "glCreateProgram");
   LOAD_GL(glAttachShader, "glAttachShader");
   LOAD_GL(glLinkProgram, "glLinkProgram");
   LOAD_GL(glGetProgramiv, "glGetProgramiv");
   LOAD_GL(glUseProgram, "glUseProgram");
   LOAD_GL(glVertexAttribPointer, "glVertexAttribPointer");
   LOAD_GL(glEnableVertexAttribArray, "glEnableVertexAttribArray");
   LOAD_GL(glUniform1i, "glUniform1i");
   LOAD_GL(glGetAttribLocation, "glGetAttribLocation");
   LOAD_GL(glGetUniformLocation, "glGetUniformLocation");
   LOAD_GL(glActiveTexture, "glActiveTexture");
   LOAD_GL(glDrawArrays, "glDrawArrays");
   /* The extension entry point is the subject of this probe, so it is the one that may be absent and says so. */
   if (!resolve_gl("glEGLImageTargetTexture2DOES", (void **)&api.glEGLImageTargetTexture2DOES)) {
      printf("glEGLImageTargetTexture2DOES is not available\n");
      return 0;
   }
   return 1;
}

/* A pbuffer display and an ES3 context - what Firefox's WebRender gets on aarch64 (EGL, a GPU renderer, ES3). */
static int open_gl(void)
{
   egl_dpy = api.eglGetDisplay(NULL);
   if (egl_dpy == NO_DISPLAY || !api.eglInitialize(egl_dpy, NULL, NULL)) {
      printf("no EGL display on DISPLAY=%s\n", getenv("DISPLAY") ? getenv("DISPLAY") : "");
      return 0;
   }
   if (!api.eglBindAPI(EGL_OPENGL_ES_API))
      return 0;
   EGLint config_attribs[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
                              EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE};
   EGLConfig config = NULL;
   EGLint count = 0;
   if (!api.eglChooseConfig(egl_dpy, config_attribs, &config, 1, &count) || !count) {
      printf("no ES3 pbuffer config\n");
      return 0;
   }
   EGLint ctx_attribs[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
   egl_ctx = api.eglCreateContext(egl_dpy, config, NULL, ctx_attribs);
   if (!egl_ctx) {
      printf("eglCreateContext(ES3) failed: EGL error 0x%04x\n", (unsigned)api.eglGetError());
      return 0;
   }
   EGLint pb_attribs[] = {EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE};
   EGLSurface pb = api.eglCreatePbufferSurface(egl_dpy, config, pb_attribs);
   if (!pb || !api.eglMakeCurrent(egl_dpy, pb, pb, egl_ctx)) {
      printf("eglMakeCurrent failed: EGL error 0x%04x\n", (unsigned)api.eglGetError());
      return 0;
   }
   printf("GL renderer: %s (%s)\n", (const char *)api.glGetString(GL_RENDERER), (const char *)api.glGetString(GL_VERSION));
   return 1;
}

/* ---- the frame ------------------------------------------------------------------------------------- */

#define SURFACE_W 1280
#define SURFACE_H 720

struct plane {
   int fd;
   uint32_t fourcc, width, height, pitch, offset;
   uint64_t modifier;
};

/* What crosses the process boundary in Firefox's shape: the descriptor's geometry and the fds. */
struct frame_msg {
   uint32_t width, height, planes, with_modifier;
   struct plane plane[2];
};

struct verdict {
   int ok;
   int zeros;
   char detail[200];
};

static const char *fourcc_name(uint32_t f)
{
   static char buf[5];
   buf[0] = (char)(f & 0xff);
   buf[1] = (char)((f >> 8) & 0xff);
   buf[2] = (char)((f >> 16) & 0xff);
   buf[3] = (char)((f >> 24) & 0xff);
   buf[4] = 0;
   return buf;
}

/* Luma is the column index, chroma two constants that are neither 0 nor 128: an all-zero plane, a plane of 0x80 and
 * the pattern are three different pictures. */
static void fill_pattern(uint8_t *y, unsigned y_pitch, uint8_t *uv, unsigned uv_pitch, unsigned w, unsigned h)
{
   for (unsigned row = 0; row < h; row++)
      for (unsigned x = 0; x < w; x++)
         y[(size_t)row * y_pitch + x] = (uint8_t)((x * 255u) / (w ? w : 1));
   for (unsigned row = 0; row < h / 2; row++)
      for (unsigned x = 0; x < w / 2; x++) {
         uv[(size_t)row * uv_pitch + x * 2 + 0] = 64;  /* U */
         uv[(size_t)row * uv_pitch + x * 2 + 1] = 192; /* V */
      }
}

/* What the buffer holds, read through the exported fd: "the planes were never written" and "the import gave zeros" are
 * different failures, and only this line tells them apart. */
static void describe_buffer(const struct frame_msg *f)
{
   for (unsigned p = 0; p < f->planes; p++) {
      const struct plane *pl = &f->plane[p];
      size_t bytes = (size_t)pl->pitch * pl->height + pl->offset;
      if (pl->fd < 0 || !bytes)
         continue;
      uint8_t *map = mmap(NULL, bytes, PROT_READ, MAP_SHARED, pl->fd, 0);
      if (map == MAP_FAILED) {
         printf("  buffer plane %u: mmap failed: %s\n", p, strerror(errno));
         continue;
      }
      const uint8_t *base = map + pl->offset;
      size_t step_row = pl->height / 16 ? pl->height / 16 : 1;
      size_t step_col = pl->pitch / 64 ? pl->pitch / 64 : 1;
      unsigned long sum = 0, n = 0, lo = 255, hi = 0;
      for (size_t row = 0; row < pl->height; row += step_row)
         for (size_t x = 0; x < pl->pitch; x += step_col) {
            unsigned v = base[row * pl->pitch + x];
            sum += v;
            n++;
            lo = v < lo ? v : lo;
            hi = v > hi ? v : hi;
         }
      printf("  buffer plane %u: %ux%u pitch=%u offset=%u first=%u mean=%lu range=%lu..%lu%s\n", p, pl->width,
             pl->height, pl->pitch, pl->offset, base[0], n ? sum / n : 0, lo, hi,
             hi == 0 ? "  (ALL ZEROS: the planes hold no picture)" : "");
      munmap(map, bytes);
   }
}

/* ---- the import ------------------------------------------------------------------------------------ */

static int make_image(const struct plane *pl, EGLImage *out, char *why, size_t why_len)
{
   EGLint a[24];
   int n = 0;
   a[n++] = EGL_WIDTH;
   a[n++] = (EGLint)pl->width;
   a[n++] = EGL_HEIGHT;
   a[n++] = (EGLint)pl->height;
   a[n++] = EGL_LINUX_DRM_FOURCC_EXT;
   a[n++] = (EGLint)pl->fourcc;
   a[n++] = EGL_DMA_BUF_PLANE0_FD_EXT;
   a[n++] = pl->fd;
   a[n++] = EGL_DMA_BUF_PLANE0_OFFSET_EXT;
   a[n++] = (EGLint)pl->offset;
   a[n++] = EGL_DMA_BUF_PLANE0_PITCH_EXT;
   a[n++] = (EGLint)pl->pitch;
   if (use_modifier && pl->modifier != DRM_FORMAT_MOD_INVALID) {
      a[n++] = EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT;
      a[n++] = (EGLint)(pl->modifier & 0xffffffffu);
      a[n++] = EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT;
      a[n++] = (EGLint)(pl->modifier >> 32);
   }
   a[n++] = EGL_NONE;

   *out = api.eglCreateImageKHR(egl_dpy, NULL, EGL_LINUX_DMA_BUF_EXT, NULL, a);
   if (!*out) {
      unsigned err = (unsigned)api.eglGetError();
      snprintf(why, why_len, "eglCreateImageKHR failed: EGL error 0x%04x%s", err,
               err == EGL_BAD_MATCH ? " (EGL_BAD_MATCH: the display or the driver refused this fd/format)" : "");
      return 0;
   }
   return 1;
}

/* Renders one plane through a sampler at its own geometry and reads the pixels back. */
static int sample_plane(const struct plane *pl, uint8_t **pixels, char *why, size_t why_len)
{
   EGLImage img = NO_IMAGE;
   if (!make_image(pl, &img, why, why_len))
      return 0;

   GLuint tex = 0;
   GLenum target = GL_TEXTURE_2D;
   int bound = 0;
   api.glGenTextures(1, &tex);
   for (int attempt = 0; attempt < 2 && !bound; attempt++) {
      target = attempt == 0 ? GL_TEXTURE_2D : GL_TEXTURE_EXTERNAL_OES;
      api.glBindTexture(target, tex);
      api.glTexParameteri(target, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
      api.glTexParameteri(target, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
      api.glTexParameteri(target, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
      api.glTexParameteri(target, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
      while (api.glGetError() != GL_NO_ERROR) {
      }
      api.glEGLImageTargetTexture2DOES(target, img);
      if (api.glGetError() == GL_NO_ERROR)
         bound = 1;
   }
   if (!bound) {
      snprintf(why, why_len, "glEGLImageTargetTexture2DOES failed on a 2D and on an EXTERNAL_OES texture");
      return 0;
   }

   GLuint out_tex = 0, fbo = 0;
   api.glGenTextures(1, &out_tex);
   api.glBindTexture(GL_TEXTURE_2D, out_tex);
   api.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
   api.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
   api.glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, (GLsizei)pl->width, (GLsizei)pl->height, 0, GL_RGBA,
                    GL_UNSIGNED_BYTE, NULL);
   api.glGenFramebuffers(1, &fbo);
   api.glBindFramebuffer(GL_FRAMEBUFFER, fbo);
   api.glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, out_tex, 0);
   if (api.glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
      snprintf(why, why_len, "framebuffer incomplete");
      return 0;
   }
   api.glViewport(0, 0, (GLsizei)pl->width, (GLsizei)pl->height);
   /* Magenta ground: "nothing was drawn" is then not mistaken for "the plane read zero". */
   api.glClearColor(1.0f, 0.0f, 1.0f, 1.0f);
   api.glClear(GL_COLOR_BUFFER_BIT);

   static const char *vs = "attribute vec2 p; varying vec2 uv;\n"
                           "void main() { uv = p * 0.5 + 0.5; gl_Position = vec4(p, 0.0, 1.0); }\n";
   static const char *fs = "precision mediump float; uniform sampler2D t; varying vec2 uv;\n"
                           "void main() { vec4 c = texture2D(t, uv); gl_FragColor = vec4(c.r, c.g, 0.0, 1.0); }\n";
   GLuint prog = api.glCreateProgram();
   GLuint vsh = api.glCreateShader(GL_VERTEX_SHADER), fsh = api.glCreateShader(GL_FRAGMENT_SHADER);
   api.glShaderSource(vsh, 1, &vs, NULL);
   api.glCompileShader(vsh);
   api.glShaderSource(fsh, 1, &fs, NULL);
   api.glCompileShader(fsh);
   GLint ok = 0;
   api.glGetShaderiv(fsh, GL_COMPILE_STATUS, &ok);
   if (!ok) {
      char log[256] = "";
      api.glGetShaderInfoLog(fsh, sizeof(log) - 1, NULL, log);
      snprintf(why, why_len, "fragment shader did not compile: %s", log);
      return 0;
   }
   api.glAttachShader(prog, vsh);
   api.glAttachShader(prog, fsh);
   api.glLinkProgram(prog);
   api.glGetProgramiv(prog, GL_LINK_STATUS, &ok);
   if (!ok) {
      snprintf(why, why_len, "program did not link");
      return 0;
   }
   api.glUseProgram(prog);
   api.glActiveTexture(GL_TEXTURE0);
   api.glBindTexture(target, tex);
   api.glUniform1i(api.glGetUniformLocation(prog, "t"), 0);
   GLint loc = api.glGetAttribLocation(prog, "p");
   static const float quad[] = {-1, -1, 1, -1, -1, 1, 1, 1};
   api.glEnableVertexAttribArray((GLuint)loc);
   api.glVertexAttribPointer((GLuint)loc, 2, GL_FLOAT, 0, 0, quad);
   api.glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

   *pixels = calloc(1, (size_t)pl->width * pl->height * 4);
   if (!*pixels) {
      snprintf(why, why_len, "out of memory for the read-back");
      return 0;
   }
   api.glReadPixels(0, 0, (GLsizei)pl->width, (GLsizei)pl->height, GL_RGBA, GL_UNSIGNED_BYTE, *pixels);
   if (api.eglDestroyImageKHR)
      api.eglDestroyImageKHR(egl_dpy, img);
   return 1;
}

/* What plane 0's pixels say: the ramp, all zeros, or the ramp read at the wrong pitch (a correlation near -1 is a row
 * that is not the row it should be). */
static void judge_luma(const uint8_t *px, unsigned w, unsigned h, struct verdict *v)
{
   unsigned long sum = 0, n = 0, lo = 255, hi = 0;
   for (unsigned y = 0; y < h; y += (h / 16 ? h / 16 : 1))
      for (unsigned x = 0; x < w; x += (w / 64 ? w / 64 : 1)) {
         unsigned b = px[((size_t)y * w + x) * 4 + 0];
         sum += b;
         n++;
         lo = b < lo ? b : lo;
         hi = b > hi ? b : hi;
      }
   unsigned mean = n ? (unsigned)(sum / n) : 0;
   v->zeros = hi == 0;
   if (v->zeros) {
      snprintf(v->detail, sizeof(v->detail), "mean=%u range=%lu..%lu (ALL ZEROS - the picture of a green video element)",
               mean, lo, hi);
      v->ok = 0;
      return;
   }
   const uint8_t *row = px + (size_t)(h / 2) * w * 4;
   double mx = 0, my = 0, cov = 0, vx = 0, vy = 0;
   unsigned m = 0;
   for (unsigned x = 0; x < w; x += 4, m++) {
      mx += x;
      my += row[(size_t)x * 4];
   }
   mx /= m;
   my /= m;
   for (unsigned x = 0; x < w; x += 4) {
      double dx = x - mx, dy = row[(size_t)x * 4] - my;
      cov += dx * dy;
      vx += dx * dx;
      vy += dy * dy;
   }
   double r = (vx > 0 && vy > 0) ? cov / (sqrt(vx) * sqrt(vy)) : 0;
   snprintf(v->detail, sizeof(v->detail), "mean=%u range=%lu..%lu ramp correlation=%.4f%s", mean, lo, hi, r,
            r > 0.99 ? "" : r < -0.99 ? " (the ramp runs backwards: the pitch it was read at is not the pitch it is in)"
                                       : " (not the ramp)");
   v->ok = r > 0.99;
}

/* Plane 1's pixels: U and V are 64 and 192, in that order, so a swapped or zero plane is named rather than passed. */
static void judge_chroma(const uint8_t *px, unsigned w, unsigned h, struct verdict *v)
{
   unsigned long su = 0, sv = 0, n = 0;
   for (unsigned y = 0; y < h; y += (h / 8 ? h / 8 : 1))
      for (unsigned x = 0; x < w; x += (w / 32 ? w / 32 : 1)) {
         su += px[((size_t)y * w + x) * 4 + 0];
         sv += px[((size_t)y * w + x) * 4 + 1];
         n++;
      }
   unsigned u = n ? (unsigned)(su / n) : 0, vv = n ? (unsigned)(sv / n) : 0;
   v->zeros = u == 0 && vv == 0;
   int ok = abs((int)u - 64) <= 8 && abs((int)vv - 192) <= 8;
   if (!ok && abs((int)u - 192) <= 8 && abs((int)vv - 64) <= 8) {
      snprintf(v->detail, sizeof(v->detail), "U=%u V=%u (the two bytes come back swapped)", u, vv);
   } else if (v->zeros) {
      snprintf(v->detail, sizeof(v->detail), "U=0 V=0 (ALL ZEROS)");
   } else {
      snprintf(v->detail, sizeof(v->detail), "U=%u V=%u (expected 64/192)", u, vv);
   }
   v->ok = ok;
}

static int run_import(const struct frame_msg *f, const char *label)
{
   struct verdict luma, chroma;
   memset(&luma, 0, sizeof(luma));
   memset(&chroma, 0, sizeof(chroma));
   uint8_t *px = NULL;
   char why[256] = "";
   int ok = 1;

   if (!sample_plane(&f->plane[0], &px, why, sizeof(why))) {
      printf("%s: plane 0 (%s %ux%u pitch=%u): %s\n", label, fourcc_name(f->plane[0].fourcc), f->plane[0].width,
             f->plane[0].height, f->plane[0].pitch, why);
      ok = 0;
   } else {
      judge_luma(px, f->plane[0].width, f->plane[0].height, &luma);
      printf("%s: plane 0 (%s %ux%u pitch=%u): %s\n", label, fourcc_name(f->plane[0].fourcc), f->plane[0].width,
             f->plane[0].height, f->plane[0].pitch, luma.detail);
      free(px);
      px = NULL;
      ok &= luma.ok;
   }

   if (f->planes > 1) {
      if (!sample_plane(&f->plane[1], &px, why, sizeof(why))) {
         printf("%s: plane 1 (%s %ux%u pitch=%u): %s\n", label, fourcc_name(f->plane[1].fourcc), f->plane[1].width,
                f->plane[1].height, f->plane[1].pitch, why);
         ok = 0;
      } else {
         judge_chroma(px, f->plane[1].width, f->plane[1].height, &chroma);
         printf("%s: plane 1 (%s %ux%u pitch=%u): %s\n", label, fourcc_name(f->plane[1].fourcc), f->plane[1].width,
                f->plane[1].height, f->plane[1].pitch, chroma.detail);
         free(px);
         px = NULL;
         ok &= chroma.ok;
      }
   }
   printf("%s: %s\n", label, ok ? "PASS" : "FAIL");
   return ok;
}

/* ---- the child of the cross-process shape ---------------------------------------------------------- */

/* A parent that cannot produce a frame has nothing to send: the child would sit on the socket until it exits. */
static void
drop_child(pid_t child)
{
   if (child > 0)
      kill(child, SIGTERM);
}

static int child_main(int sock)
{
   struct frame_msg frame;
   struct iovec iov = {.iov_base = &frame, .iov_len = sizeof(frame)};
   char control[CMSG_SPACE(sizeof(int) * 2)];
   struct msghdr msg = {.msg_iov = &iov, .msg_iovlen = 1, .msg_control = control, .msg_controllen = sizeof(control)};
   ssize_t got = recvmsg(sock, &msg, 0);
   if (got <= 0) {
      /* The parent gave up before it had a frame (no VA display, no VPP): nothing to measure, and nothing to say. */
      printf("child: %s\n", got == 0 ? "the parent closed the socket" : strerror(errno));
      return 2;
   }
   if (got != (ssize_t)sizeof(frame)) {
      printf("child: a frame descriptor of %zd bytes arrived, not %zu\n", got, sizeof(frame));
      return 1;
   }
   int fds[2] = {-1, -1};
   struct cmsghdr *cmsg = CMSG_FIRSTHDR(&msg);
   if (cmsg && cmsg->cmsg_level == SOL_SOCKET && cmsg->cmsg_type == SCM_RIGHTS)
      memcpy(fds, CMSG_DATA(cmsg), sizeof(fds));
   for (unsigned p = 0; p < frame.planes; p++)
      frame.plane[p].fd = fds[p];

   if (!open_gl())
      return 1;
   use_modifier = frame.with_modifier;
   int ok = run_import(&frame, "cross(child)");
   return ok ? 0 : 1;
}

/* ---- main ----------------------------------------------------------------------------------------- */

int main(int argc, char **argv)
{
   int want_self = 1, want_cross = 1;
   if (argc > 1) {
      want_self = !strcmp(argv[1], "self") || !strcmp(argv[1], "all");
      want_cross = !strcmp(argv[1], "cross") || !strcmp(argv[1], "all");
      if (!want_self && !want_cross) {
         fprintf(stderr, "usage: %s [self|cross|all]\n", argv[0]);
         return 2;
      }
   }
   if (getenv("FFPROBE_NO_MODIFIER"))
      use_modifier = 0;
   signal(SIGPIPE, SIG_IGN);

   if (!load_gl_libraries())
      return 2;

   /* The child is forked before the VA driver is opened and before any buffer exists: nothing this process allocates
    * can be in its hands, which is Firefox's compositor. */
   int sk[2] = {-1, -1};
   pid_t child = -1;
   if (want_cross) {
      if (socketpair(AF_UNIX, SOCK_STREAM, 0, sk) != 0) {
         printf("socketpair: %s\n", strerror(errno));
         return 2;
      }
      child = fork();
      if (child < 0) {
         printf("fork: %s\n", strerror(errno));
         return 2;
      }
      if (child == 0) {
         close(sk[0]);
         return child_main(sk[1]);
      }
      close(sk[1]);
   }

   Display *x11 = XOpenDisplay(NULL);
   VADisplay dpy = x11 ? vaGetDisplay(x11) : NULL;
   int major = 0, minor = 0;
   if (!dpy || vaInitialize(dpy, &major, &minor) != VA_STATUS_SUCCESS) {
      printf("no VA display (DISPLAY=%s): run this in the desktop's terminal\n",
             getenv("DISPLAY") ? getenv("DISPLAY") : "");
      drop_child(child);
      return 2;
   }
   printf("VA driver: %s (VA-API %d.%d)\n", vaQueryVendorString(dpy), major, minor);

   VASurfaceID surface = VA_INVALID_ID;
   VAConfigAttrib attr = {.type = VAConfigAttribRTFormat, .value = VA_RT_FORMAT_YUV420};
   VAConfigID config = VA_INVALID_ID;
   if (vaCreateConfig(dpy, VAProfileNone, VAEntrypointVideoProc, &attr, 1, &config) != VA_STATUS_SUCCESS ||
       vaCreateSurfaces(dpy, VA_RT_FORMAT_YUV420, SURFACE_W, SURFACE_H, &surface, 1, NULL, 0) != VA_STATUS_SUCCESS) {
      printf("this driver has no NV12 surface to export (VPP config or vaCreateSurfaces failed)\n");
      drop_child(child);
      return 2;
   }

   /* The pattern goes in through a VA image, which is the path a client's own test frame takes. */
   VAImage image;
   VAImageFormat nv12 = {.fourcc = VA_FOURCC_NV12, .byte_order = VA_LSB_FIRST, .bits_per_pixel = 12};
   memset(&image, 0, sizeof(image));
   void *img_ptr = NULL;
   if (vaCreateImage(dpy, &nv12, SURFACE_W, SURFACE_H, &image) != VA_STATUS_SUCCESS ||
       vaMapBuffer(dpy, image.buf, &img_ptr) != VA_STATUS_SUCCESS || !img_ptr) {
      printf("vaCreateImage/vaMapBuffer(NV12) failed\n");
      drop_child(child);
      return 2;
   }
   fill_pattern((uint8_t *)img_ptr + image.offsets[0], image.pitches[0], (uint8_t *)img_ptr + image.offsets[1],
                image.pitches[1], SURFACE_W, SURFACE_H);
   vaUnmapBuffer(dpy, image.buf);

   VADRMPRIMESurfaceDescriptor desc;
   memset(&desc, 0, sizeof(desc));
   if (vaPutImage(dpy, surface, image.image_id, 0, 0, SURFACE_W, SURFACE_H, 0, 0, SURFACE_W, SURFACE_H) != VA_STATUS_SUCCESS ||
       vaExportSurfaceHandle(dpy, surface, VA_SURFACE_ATTRIB_MEM_TYPE_DRM_PRIME_2,
                             VA_EXPORT_SURFACE_READ_ONLY | VA_EXPORT_SURFACE_SEPARATE_LAYERS,
                             &desc) != VA_STATUS_SUCCESS) {
      printf("vaExportSurfaceHandle(DRM_PRIME_2, SEPARATE_LAYERS) failed - nothing to import\n");
      drop_child(child);
      return 2;
   }

   /* Firefox builds one EGLImage per layer, relabelling NV12's planes R8 and GR88, with the layer's own geometry. */
   struct frame_msg frame;
   memset(&frame, 0, sizeof(frame));
   frame.width = desc.width;
   frame.height = desc.height;
   frame.planes = desc.num_layers > 2 ? 2 : desc.num_layers;
   frame.with_modifier = (uint32_t)use_modifier;
   for (unsigned p = 0; p < frame.planes; p++) {
      const uint32_t obj = desc.layers[p].object_index[0];
      frame.plane[p].fourcc = desc.layers[p].drm_format;
      frame.plane[p].pitch = desc.layers[p].pitch[0];
      frame.plane[p].offset = desc.layers[p].offset[0];
      frame.plane[p].modifier = desc.objects[obj].drm_format_modifier;
      frame.plane[p].width = p ? (desc.width + 1) / 2 : desc.width;
      frame.plane[p].height = p ? (desc.height + 1) / 2 : desc.height;
      /* A dup per layer, which is what the client's own descriptor holds (it may be the same object twice). */
      frame.plane[p].fd = dup(desc.objects[obj].fd);
   }

   printf("surface %s %ux%u: %u object(s), %u layer(s)\n", fourcc_name(desc.fourcc), desc.width, desc.height,
          desc.num_objects, desc.num_layers);
   for (unsigned p = 0; p < frame.planes; p++)
      printf("  layer %u: %s %ux%u pitch=%u offset=%u fd=%d modifier=%#llx\n", p, fourcc_name(frame.plane[p].fourcc),
             frame.plane[p].width, frame.plane[p].height, frame.plane[p].pitch, frame.plane[p].offset,
             frame.plane[p].fd, (unsigned long long)frame.plane[p].modifier);
   describe_buffer(&frame);

   int rc = 0;
   char self_result[16] = "skipped", cross_result[16] = "skipped";

   if (want_self) {
      if (!open_gl()) {
         printf("self: no EGL/GL context\n");
         rc = 2;
         snprintf(self_result, sizeof(self_result), "error");
      } else {
         int ok = run_import(&frame, "self");
         snprintf(self_result, sizeof(self_result), "%s", ok ? "PASS" : "FAIL");
         if (!ok)
            rc = 1;
      }
   }

   if (want_cross) {
      struct iovec iov = {.iov_base = &frame, .iov_len = sizeof(frame)};
      char control[CMSG_SPACE(sizeof(int) * 2)];
      memset(control, 0, sizeof(control));
      struct msghdr msg = {.msg_iov = &iov, .msg_iovlen = 1, .msg_control = control, .msg_controllen = sizeof(control)};
      struct cmsghdr *cmsg = CMSG_FIRSTHDR(&msg);
      cmsg->cmsg_level = SOL_SOCKET;
      cmsg->cmsg_type = SCM_RIGHTS;
      cmsg->cmsg_len = CMSG_LEN(sizeof(int) * 2);
      int pass[2] = {frame.plane[0].fd, frame.plane[1].fd};
      memcpy(CMSG_DATA(cmsg), pass, sizeof(pass));
      if (sendmsg(sk[0], &msg, 0) != (ssize_t)sizeof(frame)) {
         printf("cross: sending the frame to the child failed: %s\n", strerror(errno));
         snprintf(cross_result, sizeof(cross_result), "FAIL");
         rc = 1;
      } else {
         int status = 0;
         waitpid(child, &status, 0);
         int ok = WIFEXITED(status) && WEXITSTATUS(status) == 0;
         snprintf(cross_result, sizeof(cross_result), "%s", ok ? "PASS" : "FAIL");
         if (!ok && rc == 0)
            rc = 1;
      }
   }

   printf("VERDICT self=%s cross=%s\n", self_result, cross_result);
   vaDestroySurfaces(dpy, &surface, 1);
   vaDestroyConfig(dpy, config);
   vaTerminate(dpy);
   return rc;
}
