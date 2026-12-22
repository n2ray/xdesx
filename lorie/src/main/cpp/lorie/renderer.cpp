#pragma clang diagnostic ignored "-Wunknown-pragmas"
#pragma ide diagnostic ignored "UnusedParameter"
#pragma ide diagnostic ignored "DanglingPointer"
#pragma ide diagnostic ignored "ConstantConditionsOC"
#pragma ide diagnostic ignored "OCUnusedGlobalDeclarationInspection"
#pragma ide diagnostic ignored "UnreachableCode"
#pragma ide diagnostic ignored "OCUnusedMacroInspection"
#pragma ide diagnostic ignored "misc-no-recursion"
#pragma ide diagnostic ignored "readability-redundant-declaration"
#pragma ide diagnostic ignored "bugprone-reserved-identifier"
#pragma clang diagnostic ignored "-Wincompatible-pointer-types-discards-qualifiers"
#define EGL_EGLEXT_PROTOTYPES
#define GL_GLEXT_PROTOTYPES
#define __ANDROID_UNAVAILABLE_SYMBOLS_ARE_WEAK__

#define CVT_H_GRANULARITY 8

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include <android/native_window_jni.h>
#include <android/surface_control.h>
#include <android/log.h>
#include <android/trace.h>
#include <media/NdkImageReader.h>
#include <dlfcn.h>
#include <cmath>
#include <cstring>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <sys/syscall.h>
#include <sys/system_properties.h>
#include <linux/futex.h>
#include <unistd.h>
#include "list.h"
#include "lorie.h"
#include "live-placement.h"
#include "live-motion.h"

// libEGL exports this only since API 26, weak so the library still loads below that.
__attribute__((weak)) EGLClientBuffer eglGetNativeClientBufferANDROID(const struct AHardwareBuffer* buffer);

#define log(...) __android_log_print(ANDROID_LOG_DEBUG, "gles-renderer", __VA_ARGS__)
#define loge(...) __android_log_print(ANDROID_LOG_ERROR, "gles-renderer", __VA_ARGS__)

static constexpr EGLTimeKHR FENCE_TIMEOUT_NANOS = 100000000;

static void waitForFence(EGLDisplay egl_display, EGLSync fence, EGLint flags) {
    if (eglClientWaitSyncKHR(egl_display, fence, flags, FENCE_TIMEOUT_NANOS) == EGL_TIMEOUT_EXPIRED_KHR)
        loge("GPU fence wasn't signalled within %lldns, proceeding without it", (long long) FENCE_TIMEOUT_NANOS);
    eglDestroySyncKHR(egl_display, fence);
}

#define withStateLock(body) do { \
    pthread_mutex_lock(&stateLock); \
    body \
    if (state) \
        state->drawRequested = true; \
    pthread_cond_signal(stateCond); \
    pthread_mutex_unlock(&stateLock); \
} while (0)

static GLuint createProgram(const char* p_vertex_source, const char* p_fragment_source);

static void* printEglError(const char* msg, int line) {
    char descBuf[32] = {0};
    char* desc;
    int err = eglGetError();
    switch(err) {
#define E(code, text) case code: desc = (char*) text; break
        case EGL_SUCCESS: desc = nullptr; // "No error"
        E(EGL_NOT_INITIALIZED, "EGL not initialized or failed to initialize");
        E(EGL_BAD_ACCESS, "Resource inaccessible");
        E(EGL_BAD_ALLOC, "Cannot allocate resources");
        E(EGL_BAD_ATTRIBUTE, "Unrecognized attribute or attribute value");
        E(EGL_BAD_CONTEXT, "Invalid EGL context");
        E(EGL_BAD_CONFIG, "Invalid EGL frame buffer configuration");
        E(EGL_BAD_CURRENT_SURFACE, "Current surface is no longer valid");
        E(EGL_BAD_DISPLAY, "Invalid EGL display");
        E(EGL_BAD_SURFACE, "Invalid surface");
        E(EGL_BAD_MATCH, "Inconsistent arguments");
        E(EGL_BAD_PARAMETER, "Invalid argument");
        E(EGL_BAD_NATIVE_PIXMAP, "Invalid native pixmap");
        E(EGL_BAD_NATIVE_WINDOW, "Invalid native window");
        E(EGL_CONTEXT_LOST, "Context lost");
#undef E
        default:
            snprintf(descBuf, sizeof(descBuf) - 1, "Unknown error (%d)", err);
            desc = descBuf;
    }

    if (desc)
        log("renderer: %s: %s (%s:%d)\n", msg, desc, __FILE__, line);

    return nullptr;
}

static inline __always_inline void vprintEglError(const char* msg, int line) {
    printEglError(msg, line);
}

static void checkGlError(int line) {
    GLenum error;
    char *desc = nullptr;
    for (error = glGetError(); error; error = glGetError()) {
        switch (error) {
#define E(code) case code: desc = (char*)#code; break
            E(GL_INVALID_ENUM);
            E(GL_INVALID_VALUE);
            E(GL_INVALID_OPERATION);
            E(GL_STACK_OVERFLOW_KHR);
            E(GL_STACK_UNDERFLOW_KHR);
            E(GL_OUT_OF_MEMORY);
            E(GL_INVALID_FRAMEBUFFER_OPERATION);
            E(GL_CONTEXT_LOST_KHR);
            default:
                continue;
#undef E
        }
        log("Xlorie: GLES %d ERROR: %s.\n", line, desc);
        return;
    }
}

#define checkGlError() checkGlError(__LINE__)

static const char vertexShaderSrc[] =
    "attribute vec4 position;\n"
    "attribute vec2 texCoords;"
    "varying vec2 outTexCoords;\n"
    "void main(void) {\n"
    "   outTexCoords = texCoords;\n"
    "   gl_Position = position;\n"
    "}\n";

#define FRAGMENT_SHADER(texture) \
    "precision mediump float;\n" \
    "varying vec2 outTexCoords;\n" \
    "uniform sampler2D texture;\n" \
    "void main(void) {\n" \
    "   gl_FragColor = texture2D(texture, outTexCoords)" texture ";\n" \
    "}\n"

static const char fragmentShaderSrc[] = FRAGMENT_SHADER();
static const char fragmentShaderBgraSrc[] = FRAGMENT_SHADER(".bgra");

/*
 * The root's upscalers below render 100 (XdesxPanelState.filter). texSize: the texture's size in texels (a stride-wide
 * CPU buffer counts its stride); bounds: the centres of its first and last valid texels, in texture units, so no tap
 * reads the stride's padding or wraps. T(p) reads the texel whose centre is p (in texels).
 */
#define UPSCALE_HEADER(swizzle) \
    "#ifdef GL_FRAGMENT_PRECISION_HIGH\nprecision highp float;\n#else\nprecision mediump float;\n#endif\n" \
    "varying vec2 outTexCoords;\n" \
    "uniform sampler2D texture;\n" \
    "uniform vec2 texSize;\n" \
    "uniform vec4 bounds;\n" \
    "vec3 T(vec2 p) { return texture2D(texture, clamp(p / texSize, bounds.xy, bounds.zw))" swizzle ".rgb; }\n"

/* Catmull-Rom bicubic in 9 bilinear taps (the weights of the middle two texels folded into one linear tap). */
#define SHARP_SHADER(swizzle) UPSCALE_HEADER(swizzle) \
    "void main(void) {\n" \
    "   vec2 p = outTexCoords * texSize;\n" \
    "   vec2 t1 = floor(p - 0.5) + 0.5;\n" \
    "   vec2 f = p - t1;\n" \
    "   vec2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f));\n" \
    "   vec2 w1 = 1.0 + f * f * (-2.5 + 1.5 * f);\n" \
    "   vec2 w2 = f * (0.5 + f * (2.0 - 1.5 * f));\n" \
    "   vec2 w3 = f * f * (-0.5 + 0.5 * f);\n" \
    "   vec2 w12 = w1 + w2;\n" \
    "   vec2 t0 = t1 - 1.0, t3 = t1 + 2.0, t12 = t1 + w2 / w12;\n" \
    "   vec3 c = (T(vec2(t0.x, t0.y)) * w0.x + T(vec2(t12.x, t0.y)) * w12.x + T(vec2(t3.x, t0.y)) * w3.x) * w0.y\n" \
    "          + (T(vec2(t0.x, t12.y)) * w0.x + T(vec2(t12.x, t12.y)) * w12.x + T(vec2(t3.x, t12.y)) * w3.x) * w12.y\n" \
    "          + (T(vec2(t0.x, t3.y)) * w0.x + T(vec2(t12.x, t3.y)) * w12.x + T(vec2(t3.x, t3.y)) * w3.x) * w3.y;\n" \
    "   gl_FragColor = vec4(clamp(c, 0.0, 1.0), 1.0);\n" \
    "}\n"

/*
 * AMD FidelityFX Super Resolution 1.0, its upscaler EASU (edge-adaptive spatial upsampling), one pass, as AMD's
 * FsrEasuF with 12 taps. Copyright (c) 2021 Advanced Micro Devices, Inc. MIT licence: permission is granted free of
 * charge to deal in the Software without restriction, provided this notice is kept. RCAS (the sharpening pass) is not
 * used: EASU alone keeps text edges sharp at 1.5x and 2x.
 */
#define FSR_SHADER(swizzle) UPSCALE_HEADER(swizzle) \
    "float L(vec3 c) { return c.b * 0.5 + (c.r * 0.5 + c.g); }\n" \
    "void setF(inout vec2 dir, inout float len, float w, float lA, float lB, float lC, float lD, float lE) {\n" \
    "   float dc = lD - lC, cb = lC - lB;\n" \
    "   float lenX = max(abs(dc), abs(cb));\n" \
    "   lenX = lenX > 0.0 ? 1.0 / lenX : 0.0;\n" \
    "   float dirX = lD - lB;\n" \
    "   dir.x += dirX * w;\n" \
    "   lenX = clamp(abs(dirX) * lenX, 0.0, 1.0); lenX *= lenX; len += lenX * w;\n" \
    "   float ec = lE - lC, ca = lC - lA;\n" \
    "   float lenY = max(abs(ec), abs(ca));\n" \
    "   lenY = lenY > 0.0 ? 1.0 / lenY : 0.0;\n" \
    "   float dirY = lE - lA;\n" \
    "   dir.y += dirY * w;\n" \
    "   lenY = clamp(abs(dirY) * lenY, 0.0, 1.0); lenY *= lenY; len += lenY * w;\n" \
    "}\n" \
    "void tap(inout vec3 aC, inout float aW, vec2 off, vec2 dir, vec2 len2, float lob, float clp, vec3 c) {\n" \
    "   vec2 v = vec2(dot(off, dir), dot(off, vec2(-dir.y, dir.x))) * len2;\n" \
    "   float d2 = min(dot(v, v), clp);\n" \
    "   float wB = 0.4 * d2 - 1.0, wA = lob * d2 - 1.0;\n" \
    "   wB *= wB; wA *= wA;\n" \
    "   wB = 1.5625 * wB - 0.5625;\n" \
    "   float w = wB * wA;\n" \
    "   aC += c * w; aW += w;\n" \
    "}\n" \
    "void main(void) {\n" \
    "   vec2 pp = outTexCoords * texSize - 0.5;\n" \
    "   vec2 fp = floor(pp);\n" \
    "   pp -= fp;\n" \
    "   vec2 q = fp + 0.5;\n" \
    /*     b c        texels around the pixel: f is the one up and left of it                                      */ \
    /*   e f g h                                                                                                    */ \
    /*   i j k l                                                                                                    */ \
    /*     n o                                                                                                      */ \
    "   vec3 b = T(q + vec2(0.0, -1.0)), c = T(q + vec2(1.0, -1.0));\n" \
    "   vec3 e = T(q + vec2(-1.0, 0.0)), f = T(q), g = T(q + vec2(1.0, 0.0)), h = T(q + vec2(2.0, 0.0));\n" \
    "   vec3 i = T(q + vec2(-1.0, 1.0)), j = T(q + vec2(0.0, 1.0)), k = T(q + vec2(1.0, 1.0)), l = T(q + vec2(2.0, 1.0));\n" \
    "   vec3 n = T(q + vec2(0.0, 2.0)), o = T(q + vec2(1.0, 2.0));\n" \
    "   float bL = L(b), cL = L(c), eL = L(e), fL = L(f), gL = L(g), hL = L(h);\n" \
    "   float iL = L(i), jL = L(j), kL = L(k), lL = L(l), nL = L(n), oL = L(o);\n" \
    "   vec2 dir = vec2(0.0); float len = 0.0;\n" \
    "   setF(dir, len, (1.0 - pp.x) * (1.0 - pp.y), bL, eL, fL, gL, jL);\n" \
    "   setF(dir, len, pp.x * (1.0 - pp.y), cL, fL, gL, hL, kL);\n" \
    "   setF(dir, len, (1.0 - pp.x) * pp.y, fL, iL, jL, kL, nL);\n" \
    "   setF(dir, len, pp.x * pp.y, gL, jL, kL, lL, oL);\n" \
    "   vec2 dir2 = dir * dir;\n" \
    "   float dirR = dir2.x + dir2.y;\n" \
    "   bool zro = dirR < 1.0 / 32768.0;\n" \
    "   dirR = zro ? 1.0 : inversesqrt(dirR);\n" \
    "   dir.x = zro ? 1.0 : dir.x;\n" \
    "   dir *= dirR;\n" \
    "   len = len * 0.5; len *= len;\n" \
    "   float stretch = dot(dir, dir) / max(abs(dir.x), abs(dir.y));\n" \
    "   vec2 len2 = vec2(1.0 + (stretch - 1.0) * len, 1.0 - 0.5 * len);\n" \
    "   float lob = 0.5 + ((1.0 / 4.0 - 0.04) - 0.5) * len;\n" \
    "   float clp = 1.0 / lob;\n" \
    "   vec3 mn = min(min(f, g), min(j, k)), mx = max(max(f, g), max(j, k));\n" \
    "   vec3 aC = vec3(0.0); float aW = 0.0;\n" \
    "   tap(aC, aW, vec2(0.0, -1.0) - pp, dir, len2, lob, clp, b);\n" \
    "   tap(aC, aW, vec2(1.0, -1.0) - pp, dir, len2, lob, clp, c);\n" \
    "   tap(aC, aW, vec2(-1.0, 1.0) - pp, dir, len2, lob, clp, i);\n" \
    "   tap(aC, aW, vec2(0.0, 1.0) - pp, dir, len2, lob, clp, j);\n" \
    "   tap(aC, aW, vec2(0.0, 0.0) - pp, dir, len2, lob, clp, f);\n" \
    "   tap(aC, aW, vec2(-1.0, 0.0) - pp, dir, len2, lob, clp, e);\n" \
    "   tap(aC, aW, vec2(1.0, 1.0) - pp, dir, len2, lob, clp, k);\n" \
    "   tap(aC, aW, vec2(2.0, 1.0) - pp, dir, len2, lob, clp, l);\n" \
    "   tap(aC, aW, vec2(2.0, 0.0) - pp, dir, len2, lob, clp, h);\n" \
    "   tap(aC, aW, vec2(1.0, 0.0) - pp, dir, len2, lob, clp, g);\n" \
    "   tap(aC, aW, vec2(1.0, 2.0) - pp, dir, len2, lob, clp, o);\n" \
    "   tap(aC, aW, vec2(0.0, 2.0) - pp, dir, len2, lob, clp, n);\n" \
    "   gl_FragColor = vec4(min(mx, max(mn, aC / aW)), 1.0);\n" \
    "}\n"

static const char sharpShaderSrc[] = SHARP_SHADER("");
static const char sharpShaderBgraSrc[] = SHARP_SHADER(".bgra");
static const char fsrShaderSrc[] = FSR_SHADER("");
static const char fsrShaderBgraSrc[] = FSR_SHADER(".bgra");

// Notifies activity.cpp's end of the GUI<->X server socket immediately when a GPU copy batch
// finishes, instead of it waiting for the next vblank-tick poll. The fd is read under the event
// lock so connect()/teardown can not close it between the check and the write.
void Renderer::notifyGpuCopyDone() const {
    if (!connFdPtr)
        return;
    lorieEvent e = { .type = EVENT_GPU_COPY_DONE };
    lorieEventWriteLock();
    if (*connFdPtr != -1)
        lorieWriteEventLocked(*connFdPtr, &e, nullptr, 0);
    lorieEventWriteUnlock();
}

void Renderer::bindTexture(GLuint id) const {
    glBindTexture(GL_TEXTURE_2D, id);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filtering);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filtering);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}

void Renderer::reportViewport(int dstX, int dstY, int dstW, int dstH, float left, float top, float width, float height) {
    JNIEnv* env = rendererEnv;
    if (!env || !thiz || !setRendererViewportMethod)
        return;

    if (reportedViewportX == dstX && reportedViewportY == dstY &&
        reportedViewportW == dstW && reportedViewportH == dstH &&
        reportedSourceLeft == left && reportedSourceTop == top &&
        reportedSourceWidth == width && reportedSourceHeight == height)
        return;

    env->CallVoidMethod(thiz, setRendererViewportMethod, dstX, dstY, dstW, dstH, left, top, width, height);
    if (env->ExceptionCheck()) {
        env->ExceptionDescribe();
        env->ExceptionClear();
    } else {
        reportedViewportX = dstX;
        reportedViewportY = dstY;
        reportedViewportW = dstW;
        reportedViewportH = dstH;
        reportedSourceLeft = left;
        reportedSourceTop = top;
        reportedSourceWidth = width;
        reportedSourceHeight = height;
    }
}

static const EGLint ctxattribs[] = {
        EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE
};

// The window the context is kept current on while the real surface is gone. Nothing ever reads
// from the texture behind it, and neither it nor the surface is released, both live as long as
// the renderer does.
//
// Weird devices without proper EGL_KHR_surfaceless_context support
// We can not use pbuffer-based surfaces because it will require searching for configs supporting it
// and I am not sure all devices have configs supporting both pbuffers and regular surfaces simultaneously
static ANativeWindow* createDefaultWindow(JNIEnv* env) {
    if (__builtin_available(android 24, *)) {
        AImageReader* reader = nullptr; // Never released, lives as long as the renderer does, same as the window
        ANativeWindow* win = nullptr;
        if (AImageReader_new(1, 1, AIMAGE_FORMAT_RGBA_8888, 2, &reader) != AMEDIA_OK) {
            log("Failed to initialise ImageReader");
        } else {
            AImageReader_ImageListener listener = { .context = nullptr, .onImageAvailable = [](void* context, AImageReader* reader) {
                AImage* image = nullptr;
                if (AImageReader_acquireLatestImage(reader, &image) == AMEDIA_OK && image)
                    AImage_delete(image);
            } };
            if (AImageReader_setImageListener(reader, &listener) != AMEDIA_OK) {
                log("Failed to set ImageReader listener");
                AImageReader_delete(reader);
            } else if (AImageReader_getWindow(reader, &win) != AMEDIA_OK) {
                log("Failed to obtain ImageReader native window");
                AImageReader_delete(reader);
            }
        }

        if (win)
            return win;
    }

    jclass surfaceTextureClass = env->FindClass("android/graphics/SurfaceTexture");
    jclass surfaceClass = env->FindClass("android/view/Surface");
    if (!surfaceTextureClass || !surfaceClass) {
        log("Failed to find SurfaceTexture or Surface class");
        return nullptr;
    }

    jobject surfaceTexture = env->NewObject(surfaceTextureClass, env->GetMethodID(surfaceTextureClass, "<init>", "(Z)V"), true);
    jobject surface = surfaceTexture ? env->NewObject(surfaceClass, env->GetMethodID(surfaceClass, "<init>", "(Landroid/graphics/SurfaceTexture;)V"), surfaceTexture) : nullptr;
    if (!surface) {
        log("Failed to instantiate SurfaceTexture or Surface");
        env->ExceptionClear();
        return nullptr;
    }

    env->NewGlobalRef(surfaceTexture);
    env->NewGlobalRef(surface);
    return ANativeWindow_fromSurface(env, surface);
}

void* Renderer::initThread() {
    JavaVMAttachArgs attachArgs = { JNI_VERSION_1_6, "LorieRendererThread", nullptr };
    if (jvm->AttachCurrentThread(&rendererEnv, &attachArgs) != JNI_OK) {
        log("Failed to attach renderer thread to JVM");
        rendererEnv = nullptr;
    } else
        run();

    // EGL failed to start, or the loop stopped: nothing answers setWindow and setSharedState any more, so they
    // must not wait for it (the UI thread would hang there, an ANR)
    pthread_mutex_lock(&stateLock);
    threadDone = true;
    windowChanged = FALSE;
    stateChanged = false;
    pthread_cond_broadcast(&stateChangeFinishCond);
    pthread_mutex_unlock(&stateLock);
    // ART aborts a thread that ends attached
    if (rendererEnv) {
        jvm->DetachCurrentThread();
        rendererEnv = nullptr;
    }
    return nullptr;
}

void* Renderer::run() {

    EGLint major, minor;
    EGLint numConfigs;
    EGLint *const alphaAttrib = &configAttribs[11];

    xorg_list_init(&addedBuffers);
    xorg_list_init(&buffers);
    xorg_list_init(&removedBuffers);

    egl_display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (egl_display == EGL_NO_DISPLAY)
        return printEglError("Got no EGL display", __LINE__);

    if (eglInitialize(egl_display, &major, &minor) != EGL_TRUE)
        return printEglError("Unable to initialize EGL", __LINE__);

    log("Xlorie: Initialized EGL version %d.%d\n", major, minor);
    eglBindAPI(EGL_OPENGL_ES_API);

    if (eglChooseConfig(egl_display, configAttribs, &cfg, 1, &numConfigs) != EGL_TRUE &&
        (*alphaAttrib = 8) &&
        eglChooseConfig(egl_display, configAttribs, &cfg, 1, &numConfigs) != EGL_TRUE)
        return printEglError("eglChooseConfig failed", __LINE__);

    ctx = eglCreateContext(egl_display, cfg, nullptr, ctxattribs);
    if (ctx == EGL_NO_CONTEXT)
        return printEglError("eglCreateContext failed", __LINE__);

    win = defaultWin = createDefaultWindow(rendererEnv);
    if (!defaultWin)
        return printEglError("Got no window to keep the context current on", __LINE__);

    ANativeWindow_acquire(defaultWin);

    sfc = defaultSfc = eglCreateWindowSurface(egl_display, cfg, win, nullptr);

    eglMakeCurrent(egl_display, sfc, sfc, ctx);
    eglSwapInterval(egl_display, 0);

    g_texture_program = createProgram(vertexShaderSrc, fragmentShaderSrc);
    if (!g_texture_program)
        log("Xlorie: GLESv2: Unable to create shader program.\n");

    g_texture_program_bgra = createProgram(vertexShaderSrc, fragmentShaderBgraSrc);
    if (!g_texture_program_bgra)
        log("Xlorie: GLESv2: Unable to create bgra shader program.\n");

    gv_pos = (GLuint) glGetAttribLocation(g_texture_program, "position");
    gv_coords = (GLuint) glGetAttribLocation(g_texture_program, "texCoords");

    // The upscalers: one that does not build leaves 0, and the root is drawn with the plain program instead
    g_upscale_program[0][0] = createProgram(vertexShaderSrc, sharpShaderSrc);
    g_upscale_program[0][1] = createProgram(vertexShaderSrc, sharpShaderBgraSrc);
    g_upscale_program[1][0] = createProgram(vertexShaderSrc, fsrShaderSrc);
    g_upscale_program[1][1] = createProgram(vertexShaderSrc, fsrShaderBgraSrc);
    for (int m = 0; m < 2; m++)
        for (int o = 0; o < 2; o++)
            if (!g_upscale_program[m][o])
                log("Xlorie: GLESv2: upscaler %d/%d did not build, plain scaling instead.\n", m + 1, o);

    gv_pos_bgra = (GLuint) glGetAttribLocation(g_texture_program_bgra, "position");
    gv_coords_bgra = (GLuint) glGetAttribLocation(g_texture_program_bgra, "texCoords");

    glActiveTexture(GL_TEXTURE0);
    glGenTextures(1, &cursor.id);

    threadLoop();
    return nullptr;
}

void Renderer::init(JNIEnv* env, jobject view) {
    // The thread, not ctx: ctx is set on the thread, a while after this returns
    if (thread)
        return;
    threadDone = false;

    env->GetJavaVM(&jvm);
    thiz = env->NewGlobalRef(view);
    jclass clazz = env->FindClass("com/termux/x11/LorieView");
    lorieViewClass = (jclass) env->NewGlobalRef(clazz);
    setRendererViewportMethod = env->GetMethodID(lorieViewClass, "setRendererViewport", "(IIIIFFFF)V");
    liveCursorFailedMethod = env->GetMethodID(lorieViewClass, "liveCursorFailed", "(J)V");

    pthread_mutex_init(&stateLock, nullptr);

    // Created once, never recreated; only the fd is (re)sent to the X server whenever it (re)connects.
    pthread_condattr_t cond_attr;
    pthread_condattr_init(&cond_attr);
    pthread_condattr_setpshared(&cond_attr, PTHREAD_PROCESS_SHARED);
    stateCondFd = LorieBuffer_createRegion("renderer-cond", sizeof(pthread_cond_t));
    stateCond = stateCondFd == -1 ? (pthread_cond_t*) MAP_FAILED : (pthread_cond_t*) mmap(nullptr, sizeof(pthread_cond_t), PROT_READ|PROT_WRITE, MAP_SHARED, stateCondFd, 0);
    if (stateCond == MAP_FAILED) {
        loge("Failed to allocate renderer wakeup cond var, aborting");
        abort();
    }
    pthread_cond_init(stateCond, &cond_attr);

    pthread_cond_init(&stateChangeFinishCond, nullptr);
    pthread_spin_init(&bufferLock, false);

    stopping = false;
    pthread_create(&thread, nullptr, +[](void* cookie) -> void* {
        return ((Renderer*) cookie)->initThread();
    }, this);
}

void Renderer::destroy() {
    // Never initialized, or already destroyed. Not ctx: a destroy right after init comes before the thread has
    // made it, and the thread must still be joined before this Renderer is freed
    if (!thread)
        return;

    pthread_mutex_lock(&stateLock);
    stopping = true;
    pthread_cond_signal(stateCond);
    pthread_mutex_unlock(&stateLock);

    pthread_join(thread, nullptr);
    thread = 0;
    ctx = EGL_NO_CONTEXT; // re-passes init()'s `if (ctx) return;` guard for a future re-init
}

int Renderer::getWakeupCondFd() const {
    return stateCondFd;
}

void Renderer::setFiltering(jint f) {
    // 1 and 2: the upscalers, which sample linearly; else a GL filter
    upscale = f == 1 || f == 2 ? f : 0;
    filtering = upscale ? GL_LINEAR : f;
}

static const int relockProbeSize = 64;
static const uint64_t relockProbeCpuUsage = AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN | AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN;

static const uint32_t relockProbeRed = 0xff0000ff, relockProbeBlue = 0xffff0000;

// Probe process: locks the parent's red buffer, paints it blue and sends back verdict bits (locked, saw red).
int rendererRelockProbeChild(int fd) {
    AHardwareBuffer *buf = nullptr;
    AHardwareBuffer_Desc desc;
    volatile uint32_t *pixels = nullptr;
    uint8_t verdict = 0;

    if (__builtin_available(android 26, *)) {
        if (AHardwareBuffer_recvHandleFromUnixSocket(fd, &buf) == 0) {
            AHardwareBuffer_describe(buf, &desc);
            if (AHardwareBuffer_lock(buf, relockProbeCpuUsage, -1, nullptr, (void **) &pixels) == 0 && pixels) {
                verdict = 1;
                bool red = true;
                for (int y = 0; y < relockProbeSize; y++)
                    for (int x = 0; x < relockProbeSize; x++) {
                        red &= pixels[(size_t) y * desc.stride + x] == relockProbeRed;
                        pixels[(size_t) y * desc.stride + x] = relockProbeBlue;
                    }
                if (red)
                    verdict |= 2;
            }
        }
    }
    write(fd, &verdict, 1);
    pause(); // keeps the lock until the parent kills us
    return verdict == 3 ? 0 : 1;
}

// Whether a second process can lock a write-locked AHardwareBuffer coherently.
static bool rendererCanRelockWhileLocked() {
    AHardwareBuffer_Desc desc = {.width = relockProbeSize, .height = relockProbeSize, .layers = 1,
            .format = AHARDWAREBUFFER_FORMAT_R8G8B8X8_UNORM,
            .usage = relockProbeCpuUsage | AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE | AHARDWAREBUFFER_USAGE_GPU_FRAMEBUFFER};
    AHardwareBuffer *buf = nullptr;
    volatile uint32_t *pixels = nullptr;
    uint8_t verdict = 0;
    bool coherent = false;
    Dl_info info;

    if (!__builtin_available(android 26, *))
        return false;
    if (!dladdr((void *) rendererCanRelockWhileLocked, &info) || !info.dli_fname)
        return false;
    if (AHardwareBuffer_allocate(&desc, &buf) != 0 || !buf)
        return false;
    AHardwareBuffer_describe(buf, &desc);
    if (AHardwareBuffer_lock(buf, relockProbeCpuUsage, -1, nullptr, (void **) &pixels) != 0 || !pixels) {
        AHardwareBuffer_release(buf);
        return false;
    }
    for (int y = 0; y < relockProbeSize; y++)
        for (int x = 0; x < relockProbeSize; x++)
            pixels[(size_t) y * desc.stride + x] = relockProbeRed;

    char preload[PATH_MAX + 16];
    snprintf(preload, sizeof(preload), "LD_PRELOAD=%s", info.dli_fname);
    char *env[] = {preload, nullptr};
    int sv[2];
    pid_t pid = -1;

    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0) {
        if (AHardwareBuffer_sendHandleToUnixSocket(buf, sv[0]) == 0) {
            char fdArg[16];
            snprintf(fdArg, sizeof(fdArg), "%d", sv[1]);
            char *argv[] = {(char *) "sh", (char *) "--relock-probe", fdArg, nullptr};
            pid = vfork();
            if (pid == 0) {
                // Without exec, gfxstream usually crashes the whole emulator on a probe like this.
#ifdef __LP64__
                execve("/system/bin/sh", argv, env);
                execve("/system/bin/app_process64", argv, env);
#else
                execve("/system/bin/app_process32", argv, env);
#endif
                _exit(1);
            }
        }
        close(sv[1]);
        if (pid > 0) {
            struct pollfd pfd = {sv[0], POLLIN, 0};
            // Both processes still hold their locks here.
            coherent = poll(&pfd, 1, 3000) > 0 && read(sv[0], &verdict, 1) == 1 && verdict == 3;
            for (int y = 0; y < relockProbeSize; y++)
                for (int x = 0; x < relockProbeSize; x++)
                    coherent &= pixels[(size_t) y * desc.stride + x] == relockProbeBlue;
            kill(pid, SIGKILL);
            waitpid(pid, nullptr, 0);
        }
        close(sv[0]);
    }

    AHardwareBuffer_unlock(buf, nullptr);
    AHardwareBuffer_release(buf);
    log("Xlorie: second process lock of a write-locked AHardwareBuffer: child verdict %d, data %s in both processes, preload %s",
        verdict, coherent ? "coherent" : "not coherent", info.dli_fname);
    return coherent;
}

// Mimics what the X server and the renderer do to the root buffer: the server holds a CPU lock
// while the renderer draws into the same buffer. Needs a current GLES context.
static bool cpuAndGpuShareAhbMemory(EGLDisplay egl_display) {
    const EGLint imageAttributes[] = {EGL_IMAGE_PRESERVED_KHR, EGL_TRUE, EGL_NONE};
    AHardwareBuffer_Desc desc = {
            .width = 64,
            .height = 64,
            .layers = 1,
            .format = AHARDWAREBUFFER_FORMAT_R8G8B8X8_UNORM,
            .usage = AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE | AHARDWAREBUFFER_USAGE_GPU_FRAMEBUFFER |
                     AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN | AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN
    };
    AHardwareBuffer *buf = nullptr;
    EGLImageKHR image = EGL_NO_IMAGE_KHR;
    GLuint texture = 0, fbo = 0;
    volatile uint32_t *pixels = nullptr;
    bool result = true;

    if (AHardwareBuffer_allocate(&desc, &buf) != 0 || !buf)
        return true;

    EGLClientBuffer clientBuffer = eglGetNativeClientBufferANDROID(buf);
    if (clientBuffer)
        image = eglCreateImageKHR(egl_display, EGL_NO_CONTEXT, EGL_NATIVE_BUFFER_ANDROID, clientBuffer, imageAttributes);
    if (image == EGL_NO_IMAGE_KHR)
        goto out;

    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glEGLImageTargetTexture2DOES(GL_TEXTURE_2D, image);
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        goto out;

    if (AHardwareBuffer_lock(buf, AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN | AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN,
                             -1, nullptr, (void **) &pixels) != 0 || !pixels)
        goto out;
    pixels[0] = 0;

    // GPU writes while the buffer is locked by the CPU.
    glClearColor(0x11 / 255.f, 0x22 / 255.f, 0x33 / 255.f, 1.f);
    glClear(GL_COLOR_BUFFER_BIT);
    glFinish();

    if ((pixels[0] & 0xffffff) != 0x332211) {
        loge("CPU mapping does not see GPU writes (got %08x)", pixels[0]);
        AHardwareBuffer_unlock(buf, nullptr);
        result = false;
        goto out;
    }

    // Unlocking must not bring back stale CPU data over what the GPU has written.
    AHardwareBuffer_unlock(buf, nullptr);
    {
        uint8_t px[4] = {0, 0, 0, 0};
        glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
        if (px[0] != 0x11 || px[1] != 0x22 || px[2] != 0x33) {
            loge("CPU unlock overwrote GPU writes (got %02x%02x%02x)", px[0], px[1], px[2]);
            result = false;
        }
    }

out:
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (fbo)
        glDeleteFramebuffers(1, &fbo);
    if (texture)
        glDeleteTextures(1, &texture);
    if (image != EGL_NO_IMAGE_KHR)
        eglDestroyImageKHR(egl_display, image);
    AHardwareBuffer_release(buf);
    return result;
}

void Renderer::testCapabilities(int* legacy_drawing, int* gpu_present_disabled, int* renderer_relock) {
    *renderer_relock = 0;
    // Some devices do not support sampling from HAL_PIXEL_FORMAT_BGRA_8888, here we are checking it.
    const EGLint imageAttributes[] = {EGL_IMAGE_PRESERVED_KHR, EGL_TRUE, EGL_NONE};
    EGLint numConfigs;
    EGLClientBuffer clientBuffer;
    EGLImageKHR img;
    EGLint major, minor;
    AHardwareBuffer *new_ = nullptr;
    int status;
    AHardwareBuffer_Desc d0 = {
            .width = 64,
            .height = 64,
            .layers = 1,
            .format = AHARDWAREBUFFER_FORMAT_R8G8B8X8_UNORM,
            .usage = AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE | AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN | AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN
    };

    if (!__builtin_available(android 26, *)) {
        loge("No AHardwareBuffer on this platform, forcing legacy drawing");
        *legacy_drawing = 1;
        return;
    }

    if (egl_display == EGL_NO_DISPLAY) {
        egl_display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
        if (egl_display == EGL_NO_DISPLAY)
            return vprintEglError("Got no EGL display", __LINE__);
    }

    if (eglInitialize(egl_display, &major, &minor) != EGL_TRUE)
        return vprintEglError("Unable to initialize EGL", __LINE__);

    loge("Xlorie: Initialized EGL version %d.%d\n", major, minor);
    eglBindAPI(EGL_OPENGL_ES_API);

    status = AHardwareBuffer_allocate(&d0, &new_);
    if (status != 0 || new_ == nullptr) {
        loge("Failed to allocate native buffer (%p, error %d)", new_, status);
        loge("Forcing legacy drawing");
        *legacy_drawing = 1;
        return;
    }

    uint32_t *pixels;
    if (AHardwareBuffer_lock(new_, AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN | AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN, -1, nullptr, (void **) &pixels) == 0) {
        pixels[0] = 0xAABBCCDD;
        AHardwareBuffer_unlock(new_, nullptr);
    } else {
        loge("Failed to lock native buffer (%p, error %d)", new_, status);
        loge("Forcing legacy drawing");
        *legacy_drawing = 1;
        AHardwareBuffer_release(new_);
        return;
    }

    clientBuffer = eglGetNativeClientBufferANDROID(new_);
    if (!clientBuffer) {
        *legacy_drawing = 1;
        AHardwareBuffer_release(new_);
        return vprintEglError("Failed to obtain EGLClientBuffer from AHardwareBuffer, forcing legacy drawing", __LINE__);
    }

    if (!(img = eglCreateImageKHR(egl_display, EGL_NO_CONTEXT, EGL_NATIVE_BUFFER_ANDROID, clientBuffer, imageAttributes))) {
        loge("Failed to obtain EGLImageKHR from EGLClientBuffer");
        loge("Forcing legacy drawing");
        *legacy_drawing = 1;
        AHardwareBuffer_release(new_);
    } else {
        // For some reason all devices I checked had no GL_EXT_texture_format_BGRA8888 support, but some of them still provided BGRA extension.
        // EGL does not provide functions to query texture format in runtime.
        // Workarounds are less performant but at least they let us use Termux:X11 on devices with missing BGRA support.
        // We handle two cases.
        // If resulting texture has BGRA format but still drawing RGBA we should flip format to RGBA and flip pixels manually in shader.
        // In the case if for some reason we can not use HAL_PIXEL_FORMAT_BGRA_8888 we should fallback to legacy drawing method (uploading pixels via glTexImage2D).
        configAttribs[1] = EGL_PBUFFER_BIT;
        EGLConfig checkcfg = nullptr;
        GLuint fbo = 0, texture = 0;
        if (eglChooseConfig(egl_display, configAttribs, &checkcfg, 1, &numConfigs) != EGL_TRUE)
            return vprintEglError("check eglChooseConfig failed", __LINE__);

        EGLContext testctx = eglCreateContext(egl_display, checkcfg, nullptr, ctxattribs);
        if (testctx == EGL_NO_CONTEXT)
            return vprintEglError("check eglCreateContext failed", __LINE__);

        const EGLint pbufferAttributes[] = {
                EGL_WIDTH, 64,
                EGL_HEIGHT, 64,
                EGL_NONE,
        };
        EGLSurface checksfc = eglCreatePbufferSurface(egl_display, checkcfg, pbufferAttributes);

        if (eglMakeCurrent(egl_display, checksfc, checksfc, testctx) != EGL_TRUE)
            return vprintEglError("check eglMakeCurrent failed", __LINE__);

        // Probed once per process: the probe preloads this library by the path it was loaded
        // from, and after the app is updated while the X server keeps running that path is gone.
        // Every server reset (the last client leaving, e.g. a session restart) then failed the
        // probe ("CANNOT LINK EXECUTABLE sh ... libXlorie.so not found") and switched the
        // renderer to the fallback path for the rest of the server's life.
        static int relockProbed = -1;
        if (relockProbed < 0)
            relockProbed = rendererCanRelockWhileLocked();
        *renderer_relock = relockProbed;

        // Present's GPU offload writes the root buffer from the renderer while the X server keeps
        // it locked for CPU drawing. That only works when the CPU and GPU views of an
        // AHardwareBuffer are one memory, which is not the case on e.g. gfxstream.
        if (!*gpu_present_disabled && !cpuAndGpuShareAhbMemory(egl_display)) {
            loge("CPU and GPU views of AHardwareBuffer are not coherent on this device, disabling Present GPU offload");
            *gpu_present_disabled = 1;
        }

        glActiveTexture(GL_TEXTURE0); checkGlError();
        glGenTextures(1, &texture); checkGlError();
        bindTexture(texture);
        glEGLImageTargetTexture2DOES(GL_TEXTURE_2D, img); checkGlError();
        glGenFramebuffers(1, &fbo); checkGlError();
        glBindFramebuffer(GL_FRAMEBUFFER, fbo); checkGlError();
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0); checkGlError();
        uint32_t pixel[64*64];
        glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, &pixel); checkGlError();
        if (pixel[0] != 0xAABBCCDD && pixel[0] != 0xFFBBCCDD) {
            log("Xlorie: GLES receives broken pixels. Forcing legacy drawing. 0x%X\n", pixel[0]);
            *legacy_drawing = 1;
        }
        eglMakeCurrent(egl_display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroyContext(egl_display, testctx);
        eglDestroyImageKHR(egl_display, img);
        eglDestroySurface(egl_display, checksfc);
        AHardwareBuffer_release(new_);
    }
}

void rendererTestCapabilities(int* legacy_drawing, int* gpu_present_disabled, int* renderer_relock) {
    Renderer scratch;
    scratch.testCapabilities(legacy_drawing, gpu_present_disabled, renderer_relock);
}

void Renderer::setSharedState(struct lorie_shared_server_state* newState) {
    pthread_mutex_lock(&stateLock);
    pendingState = newState;
    stateChanged = true;
    pthread_cond_signal(stateCond);

    while(stateChanged && !threadDone)
        pthread_cond_wait(&stateChangeFinishCond, &stateLock);

    pthread_mutex_unlock(&stateLock);
}

void Renderer::addBuffer(LorieBuffer* buf) {
    pthread_spin_lock(&bufferLock);
    LorieBuffer_addToList(buf, &addedBuffers);
    pthread_cond_signal(stateCond);
    pthread_spin_unlock(&bufferLock);
}

void Renderer::removeBuffer(uint64_t id) {
    pthread_spin_lock(&bufferLock);
    LorieBuffer* buf = LorieBufferList_findById(&addedBuffers, id);
    if (buf)
        // Buffer was not attached to GL yet, it is safe to release it now.
        LorieBuffer_release(buf);
    else {
        buf = LorieBufferList_findById(&buffers, id);
        if (buf) {
            // The buffer is attached to GL so we should release it from renderer thread.
            LorieBuffer_removeFromList(buf);
            LorieBuffer_addToList(buf, &removedBuffers);
        }
    }
    pthread_spin_unlock(&bufferLock);
}

void Renderer::removeAllBuffers() {
    LorieBuffer *buf = nullptr;

    pthread_spin_lock(&bufferLock);
    while ((buf = LorieBufferList_first(&addedBuffers))) {
        // These buffers are not yet attached to GL, it is safe to release them
        LorieBuffer_release(buf);
    }
    while ((buf = LorieBufferList_first(&buffers))) {
        // These buffers are attached to GL, we must release them from renderer thread.
        LorieBuffer_removeFromList(buf);
        LorieBuffer_addToList(buf, &removedBuffers);
    }
    pthread_spin_unlock(&bufferLock);
}

// The buffer transform for a surface whose transform hint is `hint`: its inverse, as HWUI and the Vulkan loader set it.
// debug.xdesx.prerotate=0 draws upright and leaves the turn to the compositor, =hint uses the hint itself.
static int bufferTransformFor(int hint) {
    if (hint != ANATIVEWINDOW_TRANSFORM_ROTATE_90 && hint != ANATIVEWINDOW_TRANSFORM_ROTATE_180 &&
        hint != ANATIVEWINDOW_TRANSFORM_ROTATE_270)
        return 0;
    // Off by default: Adreno's EGL already pre-rotates to the hint by itself (Xiaomi 15 Ultra: the layer is DEVICE,
    // buffer 1440x3020, picture upright; turning it here as well left the landscape desktop black). "on"/"hint" keep
    // the manual turn for drivers that do not.
    char prop[PROP_VALUE_MAX] = "";
    __system_property_get("debug.xdesx.prerotate", prop);
    if (strcmp(prop, "on") && strcmp(prop, "hint"))
        return 0;
    if (!strcmp(prop, "hint") || hint == ANATIVEWINDOW_TRANSFORM_ROTATE_180)
        return hint;
    return hint ^ ANATIVEWINDOW_TRANSFORM_ROTATE_180; // 90 <-> 270
}

void Renderer::setWindow(JNIEnv *env, jobject jsfc, int transformHint) {
    ANativeWindow* newWin = jsfc ? ANativeWindow_fromSurface(env, jsfc) : nullptr;
    int newTransform = newWin ? bufferTransformFor(transformHint) : 0;
    if (newWin)
        ANativeWindow_acquire(newWin);

    pthread_mutex_lock(&stateLock);
    if (newWin && pendingWin == newWin) {
        pendingTransform = newTransform;
        ANativeWindow_release(newWin);
        pthread_mutex_unlock(&stateLock);
        return;
    }

    if (pendingWin)
        ANativeWindow_release(pendingWin);

    pendingWin = newWin;
    pendingTransform = newTransform;
    expectedW = expectedH = 0;
    windowChanged = TRUE;

    pthread_cond_signal(stateCond);

    // We should wait until renderer destroys EGLSurface before SurfaceCallback::surfaceDestroyed finishes
    // Otherwise we will have weird errors like
    // `freeAllBuffers: 1 buffers were freed while being dequeued!`
    // or
    // `query: BufferQueue has been abandoned`
    while(windowChanged && !threadDone)
        pthread_cond_wait(&stateChangeFinishCond, &stateLock);

    pthread_mutex_unlock(&stateLock);
}

void Renderer::releaseWinAndSurface(ANativeWindow** anw, EGLSurface *esfc) {
    if (esfc && *esfc && *esfc != defaultSfc) {
        // Requeue the dequeued buffer, causes flickering during window reconfiguring
        eglSwapBuffers(egl_display, *esfc);
        if (eglMakeCurrent(egl_display, defaultSfc, defaultSfc, ctx) != EGL_TRUE)
            return vprintEglError("eglMakeCurrent failed (EGL_NO_SURFACE)", __LINE__);
        if (eglDestroySurface(egl_display, *esfc) != EGL_TRUE)
            return vprintEglError("eglDestoySurface failed", __LINE__);
        *esfc = defaultSfc;
    }

    if (anw && *anw && *anw != defaultWin) {
        ANativeWindow_release(*anw);
        *anw = defaultWin;
    }
}

void Renderer::setViewport(int x, int y, int w, int h, int ew, int eh, int hidden) {
    withStateLock({
        viewportX = x;
        viewportY = y;
        viewportW = w;
        viewportH = h;
        expectedW = ew;
        expectedH = eh;
        hiddenBottom = hidden;
        viewportChanged = true;
        reportedViewportX = reportedViewportY = reportedViewportW = reportedViewportH = -1;
        reportedSourceLeft = reportedSourceTop = reportedSourceWidth = reportedSourceHeight = -1.f;
    });
}

void Renderer::setZoom(int percent) {
    withStateLock({
        zoomPercent = percent < 100 ? 100 : (percent > 400 ? 400 : percent);
        reportedViewportX = reportedViewportY = reportedViewportW = reportedViewportH = -1;
        reportedSourceLeft = reportedSourceTop = reportedSourceWidth = reportedSourceHeight = -1.f;
    });
}

void Renderer::setZoomAnchor(float sourceX, float sourceY, float fracX, float fracY) {
    withStateLock({
        pinchAnchorSourceX = sourceX;
        pinchAnchorSourceY = sourceY;
        pinchAnchorFracX = fracX;
        pinchAnchorFracY = fracY;
    });
}

void Renderer::clearZoomAnchor() {
    withStateLock({ pinchAnchorSourceX = -1.f; });
}

void Renderer::setFollowCursorPan(bool enabled) {
    withStateLock({ followCursorPan = enabled; });
}

void Renderer::refreshContext() {
    int width = pendingWin ? ANativeWindow_getWidth(pendingWin) : 0;
    int height = pendingWin ? ANativeWindow_getHeight(pendingWin) : 0;
    log("rendererSetWindow %p %d %d", pendingWin, width, height);

    releaseWinAndSurface(&win, &sfc);

    if (pendingWin && (width <= 0 || height <= 0)) {
        log("Xlorie: We've got invalid surface. Probably it became invalid before we started working with it.\n");
        releaseWinAndSurface(&pendingWin, nullptr);
    }

    win = pendingWin ? pendingWin : defaultWin;
    transform = win != defaultWin ? pendingTransform : 0;
    pendingWin = nullptr;
    windowChanged = FALSE;

    if (win != defaultWin) {
        // Undo what an earlier turn left on this window (the phone's surface survives rotations), then give a
        // quarter turn the buffer size the compositor turns back into the surface's size.
        ANativeWindow_setBuffersGeometry(win, 0, 0, 0);
        if (transform & ANATIVEWINDOW_TRANSFORM_ROTATE_90)
            ANativeWindow_setBuffersGeometry(win, ANativeWindow_getHeight(win), ANativeWindow_getWidth(win), 0);
        ANativeWindow_setBuffersTransform(win, transform);
        log("Xlorie: buffer transform %d, buffers %dx%d\n", transform, ANativeWindow_getWidth(win), ANativeWindow_getHeight(win));

        // The phone's surface can still be the output of the virtual display it just stopped being: SurfaceFlinger
        // lets go of it in its next transaction. Until then connecting fails.
        // Seen taking 230 ms when an Android app leaves full screen (the display's density changes in the same
        // moment); giving up left the phone on the app's last picture for good.
        // ponytail: blocks the renderer up to 1 s on that switch; a timed retry in the loop if it shows
        for (int attempt = 0; (sfc = eglCreateWindowSurface(egl_display, cfg, win, nullptr)) == EGL_NO_SURFACE && attempt < 100; attempt++)
            usleep(10000);
        if (sfc == EGL_NO_SURFACE) {
            printEglError("eglCreateWindowSurface failed", __LINE__);
            sfc = defaultSfc;
            releaseWinAndSurface(&win, nullptr);
            win = defaultWin; // as a missing surface: no drawing until the next setWindow
            transform = 0;
        }
    }

    if (win == defaultWin) {
        eglMakeCurrent(egl_display, defaultSfc, defaultSfc, ctx);
        if (state)
            state->surfaceAvailable = false;
        notifyGpuCopyDone(); // Wake up any GPU copy stuck waiting on a surface we no longer have.
        return;
    }

    if (eglMakeCurrent(egl_display, sfc, sfc, ctx) != EGL_TRUE) {
        if (state)
            state->surfaceAvailable = false;
        notifyGpuCopyDone();
        return vprintEglError("eglMakeCurrent failed", __LINE__);
    }

    eglSwapInterval(egl_display, 0);

    // We should redraw image at least once right after surface change
    if (state)
        state->surfaceAvailable = state->drawRequested = state->cursor.updated = win != defaultWin;

    glViewport(0, 0, ANativeWindow_getWidth(win), ANativeWindow_getHeight(win));
    log("Xlorie: new surface applied: %p\n", sfc);
}

// Looks up a registered buffer by id and attaches it to GL if it was only queued by the UI
// thread so far. The caller must be the renderer thread (GL is thread-affine). No waiting: the
// wait is done by findBufferWithRetry() before the X server's lock is taken.
LorieBuffer *Renderer::findBuffer(uint64_t id) {
    LorieBuffer *buf;

    pthread_spin_lock(&bufferLock);
    buf = LorieBufferList_findById(&buffers, id);
    if (!buf && (buf = LorieBufferList_findById(&addedBuffers, id))) {
        LorieBuffer_attachToGL(buf);
        LorieBuffer_addToList(buf, &buffers);
    }
    pthread_spin_unlock(&bufferLock);
    return buf;
}

// A GPU copy can reach the renderer before the UI thread has received the buffer's registration
// over the socket: wait for it (bounded) here, on the renderer thread and with no lock the X
// server needs. Sleeping while holding state->lock (as the copy loop used to do) stalls every X
// request behind one buffer that may never come.
LorieBuffer *Renderer::findBufferWithRetry(uint64_t id) {
    LorieBuffer *buf = findBuffer(id);

    for (int attempt = 0; attempt < 20 && !buf; attempt++) {
        usleep(5000);
        buf = findBuffer(id);
    }
    return buf;
}

// Resolves every buffer the queued copies need before state->lock is taken. What is still
// missing after this is skipped, not waited for, under the lock.
void Renderer::prefetchGpuCopyBuffers() {
    uint32_t read, write;

    if (!state)
        return;
    read = state->gpuCopyQueue.readIndex;
    write = __atomic_load_n(&state->gpuCopyQueue.writeIndex, __ATOMIC_ACQUIRE);
    // Entries can arrive while a buffer is being waited for: keep going until the queue stops
    // growing, so nothing reaches the locked pass without having been waited for. The queue is
    // bounded, so this converges.
    for (;;) {
        for (; read != write; read++) {
            LorieGpuCopyEntry entry = state->gpuCopyQueue.entries[read % LORIE_GPU_COPY_QUEUE_CAPACITY];
            findBufferWithRetry(entry.srcBufferId);
            findBufferWithRetry(entry.dstBufferId);
        }
        write = __atomic_load_n(&state->gpuCopyQueue.writeIndex, __ATOMIC_ACQUIRE);
        if (write == read)
            break;
    }
    prefetchedWrite = write;
}

// Drains the deferred GPU copy queue (filled by present_execute_copy) into the destination
// textures via an FBO. Assumes the caller holds state->lock and will flush/fence before
// unlocking - returns the highest drained serial WITHOUT publishing it to completedSerial, since
// the caller must only do that after the fence confirms the GPU actually finished (not just
// submitted) the draws; publishing early would let the client's next write race our still-in-flight read.
uint64_t Renderer::applyPendingGpuCopiesLocked(uint64_t* ackSerial) {
    bool fboSetUp = false;
    uint64_t lastSerial = 0;
    uint64_t boundDstId = 0;
    GLint prevViewport[4];

    if (ackSerial)
        *ackSerial = 0;
    if (!state || state->gpuCopyQueue.readIndex == state->gpuCopyQueue.writeIndex)
        return 0;

    // The buffers were already looked up (prefetchGpuCopyBuffers) before the lock: a missing one
    // is skipped now instead of sleeping here, which would block every X request.
    while (state->gpuCopyQueue.readIndex != __atomic_load_n(&state->gpuCopyQueue.writeIndex, __ATOMIC_ACQUIRE)) {
        LorieGpuCopyEntry entry = state->gpuCopyQueue.entries[state->gpuCopyQueue.readIndex % LORIE_GPU_COPY_QUEUE_CAPACITY];
        LorieBuffer *src = findBuffer(entry.srcBufferId);
        LorieBuffer *dst = findBuffer(entry.dstBufferId);

        if (!src || !dst) {
            if ((int32_t) (state->gpuCopyQueue.readIndex - prefetchedWrite) >= 0) {
                // The entry was queued after the prefetch (the lock wait is not instant): leave
                // it for the next frame, where it is waited for, instead of losing it.
                break;
            }
            if (!src)
                log("rendererApplyPendingGpuCopies: source buffer %llu not found, skipping\n", (unsigned long long) entry.srcBufferId);
            if (!dst)
                log("rendererApplyPendingGpuCopies: destination buffer %llu not found, skipping\n", (unsigned long long) entry.dstBufferId);
            // A skipped serial can never be reported as presented: Present would release the
            // client's buffer while the screen still shows the old pixels. completedSerial is a
            // high-water mark, so it stops here for good.
            gpuCopyAckBlocked = true;
        }

        if (src && dst) {
            const LorieBuffer_Desc *srcDesc = LorieBuffer_description(src);
            const LorieBuffer_Desc *dstDesc = LorieBuffer_description(dst);
            int i;

            if (!fboSetUp) {
                glGetIntegerv(GL_VIEWPORT, prevViewport);
                if (!gpuCopyFbo)
                    glGenFramebuffers(1, &gpuCopyFbo);
                glBindFramebuffer(GL_FRAMEBUFFER, gpuCopyFbo);
                fboSetUp = true;
            }
            // Different entries can target different pixmaps (root, or a Composite-redirected
            // window's own backing pixmap); only rebind the FBO's attachment when it changes.
            if (boundDstId != entry.dstBufferId) {
                glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, LorieBuffer_getGLTextureId(dst), 0);
                glViewport(0, 0, dstDesc->width, dstDesc->height);
                boundDstId = entry.dstBufferId;

                // Diagnostic: GLES2 has no glGetTexLevelParameteriv, so ask the AHardwareBuffer
                // itself what it was actually allocated as, instead of trusting our own desc.
                {
                    if (lorieDebugEnabled && (dstSizeLogCount++ & 15) == 0 && dstDesc->buffer) {
                        AHardwareBuffer_Desc realDstDesc;
                        AHardwareBuffer_describe(dstDesc->buffer, &realDstDesc);
                        loge("gpucopy dst texId=%u real AHB size %ux%u stride=%u vs LorieBuffer desc %dx%d\n",
                             LorieBuffer_getGLTextureId(dst), realDstDesc.width, realDstDesc.height,
                             realDstDesc.stride, dstDesc->width, dstDesc->height);
                    }
                }
            }

            LorieBuffer_bindTexture(src);
            {
                if (lorieDebugEnabled && (srcSizeLogCount++ & 15) == 0 && srcDesc->buffer) {
                    AHardwareBuffer_Desc realSrcDesc;
                    AHardwareBuffer_describe(srcDesc->buffer, &realSrcDesc);
                    loge("gpucopy src texId=%u real AHB size %ux%u stride=%u vs LorieBuffer desc %dx%d (stride=%d)\n",
                         LorieBuffer_getGLTextureId(src), realSrcDesc.width, realSrcDesc.height,
                         realSrcDesc.stride, srcDesc->width, srcDesc->height, srcDesc->stride);
                }
            }
            for (i = 0; i < entry.numRects; i++) {
                LorieGpuCopyRect r = entry.rects[i];
                float x0 = 2.f * (float) (r.x1 + entry.xOff) / (float) dstDesc->width - 1.f;
                float x1 = 2.f * (float) (r.x2 + entry.xOff) / (float) dstDesc->width - 1.f;
                // FBO writes and on-screen draws use opposite y conventions here, unlike x.
                float y0 = 1.f - 2.f * (float) (r.y1 + entry.yOff) / (float) dstDesc->height;
                float y1 = 1.f - 2.f * (float) (r.y2 + entry.yOff) / (float) dstDesc->height;
                // EGLImage-backed textures sample by logical width regardless of row stride;
                // only our own CPU-uploaded LORIEBUFFER_FD texture is stride-wide.
                float srcUvDivisor = srcDesc->type == LORIEBUFFER_FD ? (float) srcDesc->stride : (float) srcDesc->width;
                float u0 = (float) r.x1 / srcUvDivisor;
                float u1 = (float) r.x2 / srcUvDivisor;
                float v0 = (float) r.y1 / (float) srcDesc->height;
                float v1 = (float) r.y2 / (float) srcDesc->height;
                // Only swap channels if src/dst storage formats actually differ.
                uint8_t needsSwizzle = LorieBuffer_isRgba(src) != LorieBuffer_isRgba(dst);
                // Every rect of every copy: only with debugging on, logcat is a blocking write on the frame's path
                if (lorieDebugEnabled)
                    log("rendererApplyPendingGpuCopies: rect (%d,%d)-(%d,%d) off=(%d,%d) -> ndc=(%.3f,%.3f)-(%.3f,%.3f) uv=(%.3f,%.3f)-(%.3f,%.3f) srcTex=%u dstTex=%u swizzle=%d\n",
                    r.x1, r.y1, r.x2, r.y2, entry.xOff, entry.yOff, x0, y0, x1, y1, u0, v0, u1, v1,
                    LorieBuffer_getGLTextureId(src), LorieBuffer_getGLTextureId(dst), needsSwizzle);
                drawRegion(0, x0, y0, x1, y1, u0, v0, u1, v1, needsSwizzle);
            }
        }

        if (src && dst)
            lastSerial = entry.serial;
        state->gpuCopyQueue.readIndex++;
    }

    if (fboSetUp) {
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glViewport(prevViewport[0], prevViewport[1], prevViewport[2], prevViewport[3]);
    }
    if (ackSerial && !gpuCopyAckBlocked)
        *ackSerial = lastSerial;
    return lastSerial;
}

static void lockServerState(struct lorie_shared_server_state *state, int connFd) {
    state->rendererWaiting = TRUE;
    lorie_mutex_lock(&state->lock, &state->lockingPid, connFd);
    __atomic_store_n(&state->rendererWaiting, 0, __ATOMIC_RELEASE);
    syscall(SYS_futex, &state->rendererWaiting, FUTEX_WAKE, 1, nullptr, nullptr, 0);
}

static void syncRootForGpu(LorieBuffer *root) {
    void *mapped;
    if (LorieBuffer_description(root)->type != LORIEBUFFER_AHARDWAREBUFFER)
        return;
    if (LorieBuffer_isLocked(root))
        LorieBuffer_unlock(root);
    LorieBuffer_lock(root, &mapped);
}

// Standalone entry point used by the renderer thread's main loop. Used when no redraw is going to
// happen on this tick (rare for GPU copies in practice, since scheduling one also marks damage
// non-empty - see lorieTryScheduleGpuCopy), so it has to take the lock and fence/unlock itself.
void Renderer::applyPendingGpuCopies() {
    uint64_t serial;
    if (!state || state->gpuCopyQueue.readIndex == state->gpuCopyQueue.writeIndex)
        return;
    // Resolve buffers first: the wait for a late registration must not happen under state->lock.
    prefetchGpuCopyBuffers();
    lockServerState(state, connFd());
    if (state->rendererRelock) {
        pthread_spin_lock(&bufferLock);
        LorieBuffer *root = LorieBufferList_findById(&buffers, state->rootWindowTextureID);
        pthread_spin_unlock(&bufferLock);
        syncRootForGpu(root);
    }
    uint64_t ackSerial = 0;
    serial = applyPendingGpuCopiesLocked(&ackSerial);
    if (serial) {
        EGLSync fence = eglCreateSyncKHR(egl_display, EGL_SYNC_FENCE_KHR, nullptr);
        glFlush();
        waitForFence(egl_display, fence, 0);
        // Only now that the GPU has actually finished (not just been told to start) is it safe to
        // let present_execute_copy release/idle the source pixmap back to the client. A skipped
        // copy leaves ackSerial behind: it is never reported as presented.
        if (ackSerial) {
            __atomic_store_n(&state->gpuCopyQueue.completedSerial, ackSerial, __ATOMIC_RELEASE);
            notifyGpuCopyDone();
        }
    }
    lorie_mutex_unlock(&state->lock, &state->lockingPid);
}

// Keeps the shown region still while the cursor stays inside it, panning only when the cursor
// enters the 5% band near an edge.
static float panToCursor(float offset, float cursor, float shown, float total) {
    float edge = shown * 0.05f;
    if (cursor < offset + edge)
        offset = cursor - edge;
    else if (cursor > offset + shown - edge)
        offset = cursor - shown + edge;
    return fmaxf(0.f, fminf(offset, total - shown));
}

// A child of the same output as the window layers, above all of them. The
// main thread can reject the lease before the WM hands off the desktop. Once
// handed over, only the renderer touches the layer or submits transactions.
bool Renderer::setLiveCursor(jlong serial, bool motion, bool diagnostics) {
    if (!thread) return false;
    pthread_mutex_lock(&stateLock);
    bool ok = !stopping && !threadDone;
    ASurfaceControl *layer = nullptr;
    if (ok && serial) {
        ok = state && state->surfaceAvailable && !stateChanged && !windowChanged &&
             win && win != defaultWin && !transform && zoomPercent == 100 && !hiddenBottom &&
             expectedW > 0 && expectedH > 0 && viewportX >= 0 && viewportY >= 0 &&
             viewportW > 0 && viewportH > 0 &&
             viewportX + viewportW <= ANativeWindow_getWidth(win) &&
             viewportY + viewportH <= ANativeWindow_getHeight(win);
        if (ok) layer = ASurfaceControl_createFromWindow(win, "xdesx pointer");
        ok = layer != nullptr;
    }
    if (ok) {
        // A bind followed immediately by cancel may never reach the renderer.
        if (pendingLive.layer) ASurfaceControl_release(pendingLive.layer);
        pendingLive = {layer, serial};
        pendingLive.motion = motion;
        pendingLive.diagnostics = diagnostics;
        liveChanged = true;
        pthread_cond_signal(stateCond);
    }
    pthread_mutex_unlock(&stateLock);
    return ok;
}

void Renderer::dropLiveCursor(bool notify) {
    if (!live.layer) return;
    ASurfaceTransaction *t = ASurfaceTransaction_create();
    if (t) {
        ASurfaceTransaction_setVisibility(t, live.layer, ASURFACE_TRANSACTION_VISIBILITY_HIDE);
        ASurfaceTransaction_reparent(t, live.layer, nullptr);
        ASurfaceTransaction_apply(t);
        ASurfaceTransaction_delete(t);
    }
    ASurfaceControl_release(live.layer);
    jlong serial = live.serial;
    live = {};
    if (notify) {
        rendererEnv->CallVoidMethod(thiz, liveCursorFailedMethod, serial);
        if (rendererEnv->ExceptionCheck()) {
            rendererEnv->ExceptionDescribe();
            rendererEnv->ExceptionClear();
        }
    }
}

static void logLiveUpdate(unsigned *count, const char *event) {
    if (*count > 6000) return;
    if ((*count)++ == 6000) event = "limit";
    timespec stamp;
    clock_gettime(CLOCK_MONOTONIC, &stamp);
    __android_log_print(ANDROID_LOG_INFO,"XDesX","live renderer: event=%s time_ns=%lld",
                        event, (long long)stamp.tv_sec*1000000000LL+stamp.tv_nsec);
}

// Shape changes are infrequent. Give each a fresh, immutable buffer so a
// delayed release cannot race the next shape. Copy shared pixels under the
// cursor lock only. Gralloc and SurfaceFlinger run outside both X mutexes.
bool Renderer::updateLiveCursor(bool visible, int desktopW, int desktopH) {
    auto &c = state->cursor;
    AHardwareBuffer *image = nullptr;
    if (c.updated) {
        lorie_mutex_lock(&c.lock, &c.lockingPid, connFd());
        const int w = (int)c.width, h = (int)c.height;
        live.hotX = (int)c.xhot;
        live.hotY = (int)c.yhot;
        c.updated = false;
        uint32_t *pixels = nullptr;
        if (w > 0 && h > 0 && w <= 512 && h <= 512) {
            pixels = (uint32_t*)malloc(w * h * sizeof(*pixels));
            if (pixels) memcpy(pixels, c.bits, w * h * sizeof(*pixels));
        }
        lorie_mutex_unlock(&c.lock, &c.lockingPid);
        if (w && h) {
            if (!pixels) return false;
            AHardwareBuffer_Desc desc = {};
            desc.width = w;
            desc.height = h;
            desc.layers = 1;
            desc.format = AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM;
            desc.usage = AHARDWAREBUFFER_USAGE_CPU_WRITE_RARELY |
                         AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE | AHARDWAREBUFFER_USAGE_COMPOSER_OVERLAY;
            void *data = nullptr;
            bool ok = AHardwareBuffer_allocate(&desc, &image) == 0 &&
                      AHardwareBuffer_lock(image, AHARDWAREBUFFER_USAGE_CPU_WRITE_RARELY, -1, nullptr, &data) == 0;
            if (ok) {
                AHardwareBuffer_describe(image, &desc);
                for (int y = 0; y < h; ++y)
                    memcpy((uint32_t*)data + y * desc.stride, pixels + y * w, w * sizeof(*pixels));
                ok = AHardwareBuffer_unlock(image, nullptr) == 0;
            }
            free(pixels);
            if (!ok) {
                if (image) AHardwareBuffer_release(image);
                return false;
            }
        }
        live.width = w;
        live.height = h;
    }

    ARect src, dst;
    int x = (int)__atomic_load_n(&c.x, __ATOMIC_RELAXED);
    int y = (int)__atomic_load_n(&c.y, __ATOMIC_RELAXED);
    bool show = visible && live_placement(x - live.hotX, y - live.hotY, live.width, live.height,
                                         desktopW, desktopH, viewportX, viewportY,
                                         viewportW, viewportH, &src, &dst);
    if (!show && !live.shown && !image) return true;
    if (live.motion && show && live.shown && !image &&
            live_rect_equal(src,live.src) && live_rect_equal(dst,live.dst)) {
        if (live.diagnostics) logLiveUpdate(&live.samples,"duplicate");
        return true;
    }
    ASurfaceTransaction *t = ASurfaceTransaction_create();
    if (!t) {
        if (image) AHardwareBuffer_release(image);
        return false;
    }
    if (image) {
        ASurfaceTransaction_setZOrder(t, live.layer, 10000);
        ASurfaceTransaction_setBuffer(t, live.layer, image, -1);
    }
    if (image || show != live.shown)
        ASurfaceTransaction_setVisibility(t, live.layer, show ? ASURFACE_TRANSACTION_VISIBILITY_SHOW
                                                              : ASURFACE_TRANSACTION_VISIBILITY_HIDE);
    bool translated = show && live.motion && live.shown && !image &&
            live_translation(live.src,live.dst,src,dst,live.width,live.height) &&
            live_position(t,live.layer,dst);
    if (show) {
        if (!translated) ASurfaceTransaction_setGeometry(t, live.layer, src, dst, 0);
        live.src=src;
        live.dst=dst;
    }
    if (live.diagnostics) logLiveUpdate(&live.samples, image ? "shape" :
            translated ? "position" : show ? "geometry" : "hide");
    ASurfaceTransaction_apply(t);
    ASurfaceTransaction_delete(t);
    if (image) AHardwareBuffer_release(image);
    live.shown = show;
    return true;
}

void Renderer::redrawLocked(bool* waitingForBuffers) {
    float xfactor = 1.f;
    const LorieBuffer_Desc *desc = nullptr;
    EGLSync fence;

    // The buffer will not be released until this function ends, but main thread can modify buffer list
    pthread_spin_lock(&bufferLock);
    LorieBuffer *buffer = LorieBufferList_findById(&buffers, state->rootWindowTextureID);
    // Probably X server requested us to draw removed buffer and immediately requested to remove it. Let's display it one last time.
    if (!buffer)
        buffer = LorieBufferList_findById(&removedBuffers, state->rootWindowTextureID);
    if (!buffer)
        *waitingForBuffers = true;
    pthread_spin_unlock(&bufferLock);
    if (!buffer) {
        log("Buffer %llu not found", (unsigned long long) state->rootWindowTextureID);
        // Nothing is going to be drawn on this tick: drain the copies queued for other windows
        // here (the shared lock+fence path below is not reached), instead of doing it twice.
        applyPendingGpuCopies();
        return;
    }

    desc = LorieBuffer_description(buffer);

    int alignedExpectedW = expectedW - (expectedW % CVT_H_GRANULARITY);

    if (!expectedW || !expectedH || desc->height != expectedH ||
        (desc->width != alignedExpectedW && desc->width != expectedW)) {
        log("Buffer %llu is not of expected size, expecting %dx%d or %dx%d, got %dx%d",
            (unsigned long long) state->rootWindowTextureID, alignedExpectedW, expectedH, expectedW, expectedH,
            desc->width, desc->height);
        // Otherwise rendererShouldWait sees drawRequested or a pending cursor update and busy-spins
        // retrying this same mismatch instead of waiting for the buffer of the requested size.
        state->drawRequested = FALSE;
        *waitingForBuffers = true;
        applyPendingGpuCopies();   // as above: the shared flush below is skipped
        return;
    }

    // Take the event before the snapshot. Don't spend this refresh on a hidden
    // pointer if the displayed frame already has no cursor and cannot pan.
    bool moved = lorieClaimCursor(&state->cursor.moved);
    bool visible = __atomic_load_n(&state->cursor.visible, __ATOMIC_RELAXED);
    if (!live.layer && moved && lorieCursorCanSkip(cursor.wasVisible, visible, zoomPercent, hiddenBottom) &&
        !state->drawRequested && !state->cursor.updated &&
        state->gpuCopyQueue.readIndex == state->gpuCopyQueue.writeIndex)
        return;

    // A window-only GPU copy is not a displayed frame. Keep the permit for
    // the root if damage follows this copy in the same refresh.
    if (live.layer && !moved && !state->cursor.updated && !state->drawRequested) {
        applyPendingGpuCopies();
        return;
    }

    // Glamor may have taken back this permit while publishing a new root.
    if (!lorieClaimFrame(&state->waitForNextFrame)) {
        if (moved) lorieMarkCursor(&state->cursor.moved);
        return;
    }

    if (live.layer) {
        if ((moved || state->cursor.updated) &&
            !updateLiveCursor(visible, desc->width, desc->height)) {
            loge("Window layers: cursor update failed, returning to the desktop surface");
            dropLiveCursor(true);
            state->cursor.updated = true;
            state->drawRequested = true;
        } else if (!state->drawRequested) {
            // Moving the pointer alone never needs a root GL pass or swap.
            applyPendingGpuCopies();
            return;
        }
    }

    // Everything below is laid out on the surface as the user sees it; only the GL calls go to the turned buffer.
    int bufferW = ANativeWindow_getWidth(win), bufferH = ANativeWindow_getHeight(win);
    bool quarterTurn = transform & ANATIVEWINDOW_TRANSFORM_ROTATE_90;
    int surfaceW = quarterTurn ? bufferH : bufferW;
    int surfaceH = quarterTurn ? bufferW : bufferH;
    int renderViewportX = viewportX, renderViewportY = viewportY, renderViewportW = viewportW, renderViewportH = viewportH;
    float destinationScaleX = 1.f, destinationScaleY = 1.f;
    if (zoomPercent > 100 && viewportW > 0 && viewportH > 0) {
        float requestedScale = (float) zoomPercent / 100.f;
        float centerX = (float) viewportX + (float) viewportW / 2.f;
        float centerY = (float) viewportY + (float) viewportH / 2.f;
        float maxW = 2.f * fminf(centerX, (float) surfaceW - centerX);
        float maxH = 2.f * fminf(centerY, (float) surfaceH - centerY);
        destinationScaleX = fminf(requestedScale, maxW / (float) viewportW);
        destinationScaleY = fminf(requestedScale, maxH / (float) viewportH);
        if (destinationScaleX < 1.f)
            destinationScaleX = 1.f;
        if (destinationScaleY < 1.f)
            destinationScaleY = 1.f;

        renderViewportW = (int) lroundf((float) viewportW * destinationScaleX);
        renderViewportH = (int) lroundf((float) viewportH * destinationScaleY);
        renderViewportX = (int) lroundf(centerX - (float) renderViewportW / 2.f);
        renderViewportY = (int) lroundf(centerY - (float) renderViewportH / 2.f);
    }

    auto sourceWidth = (float) desc->width, sourceHeight = (float) desc->height;
    auto logicalSourceWidth = (float) expectedW, logicalSourceHeight = (float) expectedH;
    if (zoomPercent > 100) {
        float requestedScale = (float) zoomPercent / 100.f;
        sourceWidth = (float) expectedW * destinationScaleX / requestedScale;
        sourceHeight = (float) expectedH * destinationScaleY / requestedScale;
        logicalSourceWidth = sourceWidth;
        logicalSourceHeight = sourceHeight;
    }

    // The soft keyboard hides the bottom of the picture instead of the picture shrinking for it,
    // so only the part fitting above it is drawn, at the same scale as the whole picture.
    int cut = renderViewportY + renderViewportH - (viewportY + viewportH - hiddenBottom);
    bool bottomHidden = hiddenBottom > 0 && cut > 0 && cut < renderViewportH;
    if (bottomHidden) {
        float shown = (float) (renderViewportH - cut) / (float) renderViewportH;
        sourceHeight *= shown;
        logicalSourceHeight *= shown;
        renderViewportH -= cut;
    }

    // The keyboard swaps the zone the picture is at for the one it was left at on the other side of
    // the switch. Zoomed in the picture pans on its own while the keyboard is away, so there it is
    // only put back once the keyboard is gone, to where it was before the keyboard covered it.
    if (bottomHidden != bottomWasHidden) {
        bottomWasHidden = bottomHidden;
        float other = hiddenPanSourceTop;
        hiddenPanSourceTop = panSourceTop;
        if (other >= 0.f && (!bottomHidden || zoomPercent == 100))
            panSourceTop = other;
    }

    auto cursorX = (float) __atomic_load_n(&state->cursor.x, __ATOMIC_RELAXED);
    auto cursorY = (float) __atomic_load_n(&state->cursor.y, __ATOMIC_RELAXED);

    if (pinchAnchorSourceX >= 0.f) {
        panSourceLeft = fmaxf(0.f, fminf(pinchAnchorSourceX - pinchAnchorFracX * sourceWidth, (float) expectedW - sourceWidth));
        panSourceTop = fmaxf(0.f, fminf(pinchAnchorSourceY - pinchAnchorFracY * sourceHeight, (float) expectedH - sourceHeight));
    } else {
        // Cursor tracking while zoomed in is opt-out; a vertical shrink caused by the keyboard
        // hiding the bottom (rather than by zoom) always tracks the cursor regardless of that.
        bool trackCursor = followCursorPan || zoomPercent == 100;

        // The buffer can be a few pixels narrower than the screen because of the mode granularity,
        // so panning horizontally only makes sense when zoomed in.
        panSourceLeft = zoomPercent > 100 && trackCursor
                        ? panToCursor(panSourceLeft, cursorX, sourceWidth, (float) expectedW)
                        : (zoomPercent > 100 ? panSourceLeft : 0.f);
        panSourceTop = sourceHeight < (float) expectedH && trackCursor
                       ? panToCursor(panSourceTop, cursorY, sourceHeight, (float) expectedH)
                       : (sourceHeight < (float) expectedH ? panSourceTop : 0.f);
    }
    float sourceLeft = panSourceLeft, sourceTop = panSourceTop;

    glDisable(GL_SCISSOR_TEST);
    glViewport(0, 0, bufferW, bufferH);
    glClearColor(0.f, 0.f, 0.f, 1.f);
    glClear(GL_COLOR_BUFFER_BIT);
    {
        // GL's origin is the bottom left. The buffer holds the surface turned back by `transform`.
        int x = renderViewportX, y = surfaceH - renderViewportY - renderViewportH, w = renderViewportW, h = renderViewportH;
        switch (transform) {
            case ANATIVEWINDOW_TRANSFORM_ROTATE_90:  glViewport(surfaceH - y - h, x, h, w); break;
            case ANATIVEWINDOW_TRANSFORM_ROTATE_180: glViewport(surfaceW - x - w, surfaceH - y - h, w, h); break;
            case ANATIVEWINDOW_TRANSFORM_ROTATE_270: glViewport(y, surfaceW - x - w, h, w); break;
            default: glViewport(x, y, w, h);
        }
    }

    reportViewport(renderViewportX, renderViewportY, renderViewportW, renderViewportH,
                   sourceLeft, sourceTop, logicalSourceWidth, logicalSourceHeight);

    // Resolve the buffers of the queued copies first: a late registration is waited for here,
    // before state->lock (a wait under it stalls every X request).
    prefetchGpuCopyBuffers();
    // We should signal X server to not use root window while we actively copy it
    const bool trace = ATrace_isEnabled();
    if (trace) ATrace_beginSection("xdesx root lock");
    lockServerState(state, connFd());
    if (trace) ATrace_endSection();
    // glamor publishes into two vetrine and switches rootWindowTextureID under this lock; the one looked up above,
    // before it, may already be the one the X server writes again. Take the one named now.
    if (state->rootWindowTextureID != desc->id) {
        pthread_spin_lock(&bufferLock);
        LorieBuffer *shown = LorieBufferList_findById(&buffers, state->rootWindowTextureID);
        pthread_spin_unlock(&bufferLock);
        const LorieBuffer_Desc *shownDesc = shown ? LorieBuffer_description(shown) : nullptr;
        if (!shownDesc || shownDesc->width != desc->width || shownDesc->height != desc->height) {
            // Not attached yet, or a new size: drawRequested stays set, the next refresh sorts it out
            if (moved) lorieMarkCursor(&state->cursor.moved);
            lorie_mutex_unlock(&state->lock, &state->lockingPid);
            *waitingForBuffers = !shown;
            applyPendingGpuCopies();
            return;
        }
        buffer = shown;
        desc = shownDesc;
    }
    if (state->rendererRelock)
        syncRootForGpu(buffer);
    // Share this draw's flush+fence below instead of a separate round trip per frame.
    uint64_t gpuCopyAck = 0;
    applyPendingGpuCopiesLocked(&gpuCopyAck);
    state->drawRequested = FALSE;

    LorieBuffer_bindTexture(buffer);
    if (desc->type == LORIEBUFFER_FD)
        xfactor = (float) desc->width/(float) desc->stride;
    ndcTransform = transform; // after the GPU copies above, which draw into pixmaps
    {
        // Scaled (render below 100, a kept fullscreen size): the user's upscaler; 1:1 plainly, which it would only blur
        GLuint program = 0;
        int mode = upscale;
        bool scaled = fabsf(sourceWidth - (float) renderViewportW) > 0.5f || fabsf(sourceHeight - (float) renderViewportH) > 0.5f;
        if (mode && scaled)
            program = g_upscale_program[mode - 1][LorieBuffer_isRgba(buffer) ? 1 : 0];
        if (program) {
            float texW = (float) (desc->type == LORIEBUFFER_FD ? desc->stride : desc->width), texH = (float) desc->height;
            glUseProgram(program);
            glUniform2f(glGetUniformLocation(program, "texSize"), texW, texH);
            glUniform4f(glGetUniformLocation(program, "bounds"), 0.5f / texW, 0.5f / texH,
                        ((float) desc->width - 0.5f) / texW, ((float) desc->height - 0.5f) / texH);
        }
        drawRegion(0, -1.f, -1.f, 1.f, 1.f,
                   sourceLeft / (float) desc->width * xfactor, sourceTop / (float) desc->height,
                   (sourceLeft + sourceWidth) / (float) desc->width * xfactor,
                   (sourceTop + sourceHeight) / (float) desc->height,
                   LorieBuffer_isRgba(buffer), program);
    }
    fence = eglCreateSyncKHR(egl_display, EGL_SYNC_FENCE_KHR, nullptr);
    glFlush();

    if (!live.layer && state->cursor.updated) {
        log("Xlorie: updating cursor\n");
        lorie_mutex_lock(&state->cursor.lock, &state->cursor.lockingPid, connFd());
        state->cursor.updated = false;
        bindTexture(cursor.id);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, (GLsizei) state->cursor.width, (GLsizei) state->cursor.height, 0, GL_RGBA, GL_UNSIGNED_BYTE, state->cursor.bits);
        lorie_mutex_unlock(&state->cursor.lock, &state->cursor.lockingPid);
    }

    bool drewCursor = !live.layer && visible && drawCursor(sourceWidth, sourceHeight, sourceLeft, sourceTop, cursorX, cursorY);
    ndcTransform = 0;
    if (drewCursor)
        glFlush();

    // Wait until root window drawing is finished before giving control back to X server
    if (trace) ATrace_beginSection("xdesx root fence");
    waitForFence(egl_display, fence, 0);
    if (trace) ATrace_endSection();
    if (gpuCopyAck) {
        __atomic_store_n(&state->gpuCopyQueue.completedSerial, gpuCopyAck, __ATOMIC_RELEASE);
        notifyGpuCopyDone();
    }
    // A trace marker at the old completion-time store identifies draws that
    // would have consumed the next refresh permit.
    if (trace && lorieFrameAvailable(&state->waitForNextFrame)) {
        ATrace_beginSection("xdesx refresh during redraw");
        ATrace_endSection();
    }
    lorie_mutex_unlock(&state->lock, &state->lockingPid);

    if (trace) ATrace_beginSection("xdesx swap");
    if (eglSwapBuffers(egl_display, sfc) != EGL_TRUE) {
        if (moved) lorieMarkCursor(&state->cursor.moved);
        printEglError("Failed to swap buffers", __LINE__);
    } else {
        cursor.wasVisible = drewCursor;
        if (live.layer && live.diagnostics) logLiveUpdate(&live.samples,"root");
    }

    if (trace) {
        ATrace_endSection();
        ATrace_beginSection("xdesx next buffer");
    }
    // Perform a little drawing operation to make sure the next buffer is ready on the next invocation of drawing
    glEnable(GL_SCISSOR_TEST);
    glScissor(0, 0, 1, 1);
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT);
    glDisable(GL_SCISSOR_TEST);
    fence = eglCreateSyncKHR(egl_display, EGL_SYNC_FENCE_KHR, nullptr);
    waitForFence(egl_display, fence, EGL_SYNC_FLUSH_COMMANDS_BIT_KHR);
    if (trace) ATrace_endSection();

    state->renderedFrames++;
}

bool Renderer::shouldWait(bool *waitingForBuffers) {
    bool buffersChanged, gpuCopyPending;
    if (viewportChanged) {
        // setWindow drops the expected size, so the buffer rejected right after it fits again
        // as soon as the viewport is reapplied, and no new buffer is going to arrive.
        viewportChanged = false;
        *waitingForBuffers = false;
    }
    pthread_spin_lock(&bufferLock);
    buffersChanged = !xorg_list_is_empty(&addedBuffers) || !xorg_list_is_empty(&removedBuffers);
    pthread_spin_unlock(&bufferLock);
    gpuCopyPending = state && state->gpuCopyQueue.readIndex != state->gpuCopyQueue.writeIndex;
    if (stateChanged || windowChanged || liveChanged || buffersChanged || gpuCopyPending)
        // If there are pending changes we should process them immediately.
        return false;

    if (state) {
        if (lastRequestedBufferId != state->rootWindowTextureID)
            *waitingForBuffers = false;
        lastRequestedBufferId = state->rootWindowTextureID;
    }

    if (!state || !state->surfaceAvailable || !lorieFrameAvailable(&state->waitForNextFrame) || *waitingForBuffers)
        // Even in the case if there are pending changes, we can not draw it without rendering surface
        return true;

    if (state->drawRequested || lorieCursorPending(&state->cursor.moved) || state->cursor.updated)
        // X server reported drawing or cursor changes, no need to wait.
        return false;

    // Probably spurious wake, no changes we can work with.
    return true;
}

// LorieBuffer_bindTexture gives up waiting for a client GPU after 50 ms instead of blocking the
// renderer (and the X server, which waits for the lock). Say so, at most once every 10 seconds.
static void reportDmaBufSyncTimeouts() {
    static uint32_t reported = 0;
    static time_t lastReport = 0;
    uint32_t timeouts = LorieBuffer_dmaBufSyncTimeouts();
    struct timespec now = {};

    if (timeouts == reported)
        return;
    clock_gettime(CLOCK_MONOTONIC, &now);
    if (lastReport && now.tv_sec - lastReport < 10)
        return;
    loge("%u CPU reads of client dma-bufs gave up waiting 50 ms for the client's GPU and were read unsynced", timeouts - reported);
    reported = timeouts;
    lastReport = now.tv_sec;
}

void Renderer::threadLoop() {
    LorieBuffer* buf;
    bool waitingForBuffers = false;
    while (!stopping) {
        while (!stopping && shouldWait(&waitingForBuffers))
            pthread_cond_wait(stateCond, &stateLock);
        if (stopping)
            break;

        if (liveChanged) {
            dropLiveCursor(false);
            live = pendingLive;
            pendingLive = {};
            liveChanged = false;
            if (state) state->cursor.updated = state->drawRequested = true;
        }
        if (live.layer && (stateChanged || windowChanged)) dropLiveCursor(true);

        if (stateChanged) {
            struct lorie_shared_server_state* oldState = nullptr;
            if (state && pendingState != state)
                oldState = state;

            state = pendingState;
            pendingState = nullptr;
            stateChanged = false;
            waitingForBuffers = false;

            if (state)
                state->surfaceAvailable = win != defaultWin;
            else if (win != defaultWin) {
                glClearColor(0, 0, 0, 0);
                glClear(GL_COLOR_BUFFER_BIT);
                eglSwapBuffers(egl_display, sfc);
            }

            if (oldState)
                munmap(oldState, sizeof(*oldState));
        }

        if (windowChanged)
            refreshContext();

        // Attach all pending buffers to GL.
        pthread_spin_lock(&bufferLock);
        while((buf = LorieBufferList_first(&addedBuffers))) {
            LorieBuffer_attachToGL(buf);
            LorieBuffer_addToList(buf, &buffers);
            waitingForBuffers = false;
        }
        pthread_spin_unlock(&bufferLock);

        pthread_cond_signal(&stateChangeFinishCond);
        pthread_mutex_unlock(&stateLock);

        // Prefer a full redraw over the standalone apply below so a pending GPU copy shares one
        // lock+fence with the root/cursor draw, instead of two GPU round trips per frame.
        bool gpuCopyPending = state && state->gpuCopyQueue.readIndex != state->gpuCopyQueue.writeIndex;
        if (state && state->surfaceAvailable && lorieFrameAvailable(&state->waitForNextFrame) &&
            (state->drawRequested || lorieCursorPending(&state->cursor.moved) || state->cursor.updated || gpuCopyPending))
            redrawLocked(&waitingForBuffers);
        else if (gpuCopyPending)
            applyPendingGpuCopies();
        reportDmaBufSyncTimeouts();

        pthread_spin_lock(&bufferLock);
        // Remove all buffers which were attached to GL.
        while((buf = LorieBufferList_first(&removedBuffers)))
            LorieBuffer_release(buf);
        pthread_spin_unlock(&bufferLock);
        pthread_mutex_lock(&stateLock);
    }
    pthread_mutex_unlock(&stateLock);

    dropLiveCursor(false);
    if (pendingLive.layer) ASurfaceControl_release(pendingLive.layer);
    pendingLive = {};
    liveChanged = false;

    // Runs on the renderer thread: safe to touch GL/EGL here, they are thread-affine.
    removeAllBuffers();
    pthread_spin_lock(&bufferLock);
    while ((buf = LorieBufferList_first(&removedBuffers)))
        LorieBuffer_release(buf);
    pthread_spin_unlock(&bufferLock);

    if (state) {
        munmap(state, sizeof(*state));
        state = nullptr;
    }

    glDeleteProgram(g_texture_program);
    glDeleteProgram(g_texture_program_bgra);
    for (int m = 0; m < 2; m++)
        for (int o = 0; o < 2; o++) {
            glDeleteProgram(g_upscale_program[m][o]);
            g_upscale_program[m][o] = 0;
        }
    glDeleteTextures(1, &cursor.id);
    if (gpuCopyFbo)
        glDeleteFramebuffers(1, &gpuCopyFbo);
    // The Renderer can be initialised again with a new context, which must not reuse these names.
    g_texture_program = g_texture_program_bgra = 0;
    cursor.id = 0;
    gpuCopyFbo = 0;
    eglMakeCurrent(egl_display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    if (sfc != defaultSfc) // defensive; setWindow(nullptr) already reverts this before onDetachedFromWindow runs
        eglDestroySurface(egl_display, sfc);
    eglDestroySurface(egl_display, defaultSfc);
    eglDestroyContext(egl_display, ctx);
    // Intentionally not calling eglTerminate(egl_display): the EGLDisplay is a process-wide
    // driver connection, not a per-instance resource.
    ANativeWindow_release(defaultWin);
    munmap(stateCond, sizeof(pthread_cond_t));
    close(stateCondFd);
    jvm->DetachCurrentThread();
}

static GLuint loadShader(GLenum shaderType, const char* pSource) {
    GLint compiled = 0, infoLen = 0;
    GLuint shader = glCreateShader(shaderType);
    if (!shader)
        return 0;

    glShaderSource(shader, 1, &pSource, nullptr);
    glCompileShader(shader);
    glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
    if (compiled)
        return shader;

    glGetShaderiv(shader, GL_INFO_LOG_LENGTH, &infoLen);
    if (infoLen) {
        char buf[infoLen];
        glGetShaderInfoLog(shader, infoLen, nullptr, buf);
        log("renderer: Could not compile shader %d:\n%s\n", shaderType, buf);
    }
    glDeleteShader(shader);

    return 0;
}

static GLuint createProgram(const char* p_vertex_source, const char* p_fragment_source) {
    GLuint program, vertexShader, pixelShader;
    GLint linkStatus = GL_FALSE, bufLength = 0;
    vertexShader = loadShader(GL_VERTEX_SHADER, p_vertex_source);
    pixelShader = loadShader(GL_FRAGMENT_SHADER, p_fragment_source);
    if (!pixelShader || !vertexShader) {
        return 0;
    }

    program = glCreateProgram();
    if (!program)
        return 0;

    glAttachShader(program, vertexShader);
    glAttachShader(program, pixelShader);
    glLinkProgram(program);
    glGetProgramiv(program, GL_LINK_STATUS, &linkStatus);
    if (linkStatus == GL_TRUE)
        return program;

    glGetProgramiv(program, GL_INFO_LOG_LENGTH, &bufLength);
    if (bufLength) {
        char buf[bufLength];
        glGetProgramInfoLog(program, bufLength, nullptr, buf);
        log("renderer: Could not link program:\n%s\n", buf);
    }
    glDeleteProgram(program);

    return 0;
}

void Renderer::drawRegion(GLuint id, float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1, uint8_t flip,
                          GLuint program) {
    float coords[16] = {
        x0, -y0, u0, v0,
        x1, -y0, u1, v0,
        x0, -y1, u0, v1,
        x1, -y1, u1, v1,
    };

    // Turned back by the buffer transform, which the compositor applies again: same turn as glViewport's above
    for (int i = 0; ndcTransform && i < 16; i += 4) {
        float x = coords[i], y = coords[i + 1];
        switch (ndcTransform) {
            case ANATIVEWINDOW_TRANSFORM_ROTATE_90:  coords[i] = -y; coords[i + 1] = x;  break;
            case ANATIVEWINDOW_TRANSFORM_ROTATE_180: coords[i] = -x; coords[i + 1] = -y; break;
            case ANATIVEWINDOW_TRANSFORM_ROTATE_270: coords[i] = y;  coords[i + 1] = -x; break;
        }
    }

    GLuint p = flip ? gv_pos_bgra : gv_pos, c = flip ? gv_coords_bgra : gv_coords;
    if (program) {
        p = (GLuint) glGetAttribLocation(program, "position");
        c = (GLuint) glGetAttribLocation(program, "texCoords");
    }

    glActiveTexture(GL_TEXTURE0);
    glUseProgram(program ? program : flip ? g_texture_program_bgra : g_texture_program);
    if (id)
        glBindTexture(GL_TEXTURE_2D, id);

    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filtering);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filtering);
    glVertexAttribPointer(p, 2, GL_FLOAT, GL_FALSE, 16, coords);
    glVertexAttribPointer(c, 2, GL_FLOAT, GL_FALSE, 16, &coords[2]);
    glEnableVertexAttribArray(p);
    glEnableVertexAttribArray(c);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4); checkGlError();
}

bool Renderer::drawCursor(float displayWidth, float displayHeight, float sourceLeft, float sourceTop, float cursorX, float cursorY) {
    float x, y, w, h;

    if (!state->cursor.width || !state->cursor.height)
        return false;

    x = 2.f * (cursorX - sourceLeft - (float) state->cursor.xhot) / displayWidth - 1.f;
    y = 2.f * (cursorY - sourceTop - (float) state->cursor.yhot) / displayHeight - 1.f;
    w = 2.f * (float) state->cursor.width / displayWidth;
    h = 2.f * (float) state->cursor.height / displayHeight;
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    drawRegion(cursor.id, x, y, x + w, y + h, 0.f, 0.f, 1.f, 1.f, false);
    glDisable(GL_BLEND);
    return true;
}
