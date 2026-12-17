#ifndef XDESX_LIVE_GPU_H
#define XDESX_LIVE_GPU_H

/* A private GLES context on the live scene's worker. The scene owns all AHB
 * references and waits for SurfaceFlinger before reusing an output slot. */
#ifndef EGL_EGLEXT_PROTOTYPES
#define EGL_EGLEXT_PROTOTYPES 1
#endif
#ifndef GL_GLEXT_PROTOTYPES
#define GL_GLEXT_PROTOTYPES 1
#endif
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include <poll.h>

typedef struct {
    AHardwareBuffer *buffer;
    EGLImageKHR image;
    GLuint name;
    uint64_t revision;
} LiveTexture;

/* The output queue may return slots out of order. Remember what each one
 * actually contains, without keeping any retired input buffers alive. */
typedef struct {
    LiveTexture texture;
    bool valid;
    unsigned count;
    LiveItem items[LIVE_MAX];
    uint64_t revisions[LIVE_MAX];
} GpuOutput;

/* Diagnostic runs only: when each stage of a frame ended. GPU_WAIT is the
 * time until our own commands completed, GPU_ACQUIRE until X's copies did. */
enum { GPU_RECV, GPU_SLOT, GPU_ACQUIRE, GPU_IMPORT, GPU_DRAW, GPU_WAIT, GPU_MARKS };

typedef struct {
    EGLDisplay display;
    EGLContext context;
    EGLSurface surface;
    GLuint program, fbo;
    int width, height;
    uint64_t revision;
    GpuOutput outputs[GPU_OUTPUT_SLOTS];
    bool trace, priority;
    uint64_t mark[GPU_MARKS], pixels;
} LiveGpu;

static void gpu_mark(LiveGpu *g, int stage) {
    if (g->trace) g->mark[stage] = live_now_ns();
}

static void gpu_forget(LiveGpu *g, LiveTexture *tex) {
    if (tex->name) glDeleteTextures(1, &tex->name);
    if (tex->image) eglDestroyImageKHR(g->display, tex->image);
    *tex = (LiveTexture){0};
}

static void gpu_destroy(LiveGpu *g) {
    if (g->context && eglGetCurrentContext() == g->context) {
        if (g->fbo) glDeleteFramebuffers(1, &g->fbo);
        for (int i = 0; i < GPU_OUTPUT_SLOTS; ++i) gpu_forget(g, &g->outputs[i].texture);
        if (g->program) glDeleteProgram(g->program);
        eglMakeCurrent(g->display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    }
    if (g->surface) eglDestroySurface(g->display, g->surface);
    if (g->context) eglDestroyContext(g->display, g->context);
    /* EGL_DEFAULT_DISPLAY is shared with the desktop renderer. Never terminate it. */
    *g = (LiveGpu){0};
}

static bool gpu_shader(GLuint program, GLenum kind, const char *source) {
    GLuint shader = glCreateShader(kind);
    if (!shader) return false;
    glShaderSource(shader, 1, &source, NULL);
    glCompileShader(shader);
    GLint ok = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (ok) glAttachShader(program, shader);
    glDeleteShader(shader);
    return ok != 0;
}

/* Ask for priority over the X server's copies. A driver may refuse it. */
static EGLContext gpu_context(EGLDisplay d, EGLConfig config, bool boost) {
    const EGLint normal[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
    const EGLint high[] = { EGL_CONTEXT_CLIENT_VERSION, 2,
                            EGL_CONTEXT_PRIORITY_LEVEL_IMG, EGL_CONTEXT_PRIORITY_HIGH_IMG, EGL_NONE };
    const char *extensions = boost ? eglQueryString(d, EGL_EXTENSIONS) : NULL;
    if (extensions && strstr(extensions, "EGL_IMG_context_priority")) {
        EGLContext c = eglCreateContext(d, config, EGL_NO_CONTEXT, high);
        if (c) return c;
        eglGetError();
    }
    return eglCreateContext(d, config, EGL_NO_CONTEXT, normal);
}

static bool gpu_init(LiveGpu *g, int width, int height, bool boost) {
    const EGLint attrs[] = { EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE,
                            EGL_OPENGL_ES2_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8,
                            EGL_BLUE_SIZE, 8, EGL_NONE };
    const EGLint size[] = { EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE };
    EGLConfig config;
    EGLint count = 0;
    if (width <= 0 || height <= 0 || eglGetCurrentContext() != EGL_NO_CONTEXT) return false;
    EGLDisplay d = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (d == EGL_NO_DISPLAY ||
        (!eglQueryString(d, EGL_VERSION) && !eglInitialize(d, NULL, NULL)) ||
        !eglChooseConfig(d, attrs, &config, 1, &count) || !count) return false;
    g->display = d;
    g->context = gpu_context(d, config, boost);
    if (!g->context) goto fail;
    if (boost) {
        EGLint level = 0;
        g->priority = eglQueryContext(d, g->context, EGL_CONTEXT_PRIORITY_LEVEL_IMG, &level) &&
                      level == EGL_CONTEXT_PRIORITY_HIGH_IMG;
        eglGetError(); /* unsupported attribute */
    }
    g->surface = eglCreatePbufferSurface(d, config, size);
    if (!g->surface || !eglMakeCurrent(d, g->surface, g->surface, g->context)) goto fail;
    GLint limit = 0, viewport[2] = {0};
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &limit);
    glGetIntegerv(GL_MAX_VIEWPORT_DIMS, viewport);
    if (width > limit || height > limit || width > viewport[0] || height > viewport[1]) goto fail;
    g->width = width;
    g->height = height;
    g->program = glCreateProgram();
    if (!g->program || !gpu_shader(g->program, GL_VERTEX_SHADER,
            "attribute vec4 point; varying highp vec2 uv;"
            "void main(){gl_Position=vec4(point.xy,0.,1.);uv=point.zw;}") ||
        !gpu_shader(g->program, GL_FRAGMENT_SHADER,
            "varying highp vec2 uv; uniform sampler2D image;"
            "void main(){gl_FragColor=texture2D(image,uv);}")) goto fail;
    glBindAttribLocation(g->program, 0, "point");
    glLinkProgram(g->program);
    GLint linked = 0;
    glGetProgramiv(g->program, GL_LINK_STATUS, &linked);
    if (!linked) goto fail;
    glUseProgram(g->program);
    glEnableVertexAttribArray(0);
    glGenFramebuffers(1, &g->fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, g->fbo);
    glViewport(0, 0, width, height);
    glDisable(GL_DITHER);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glClearColor(0, 0, 0, 1);
    if (g->fbo && glGetError() == GL_NO_ERROR) return true;
fail:
    gpu_destroy(g);
    return false;
}

static bool gpu_import(LiveGpu *g, LiveTexture *tex, AHardwareBuffer *buffer, bool updated) {
    if (!buffer || (tex->buffer && tex->buffer != buffer)) return false;
    if (!tex->buffer) {
        const EGLint attrs[] = { EGL_IMAGE_PRESERVED_KHR, EGL_TRUE, EGL_NONE };
        EGLClientBuffer client = eglGetNativeClientBufferANDROID(buffer);
        if (!client) return false;
        tex->image = eglCreateImageKHR(g->display, EGL_NO_CONTEXT, EGL_NATIVE_BUFFER_ANDROID,
                                      client, attrs);
        if (!tex->image) return false;
        glGenTextures(1, &tex->name);
        if (!tex->name) return false;
        glBindTexture(GL_TEXTURE_2D, tex->name);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        tex->buffer = buffer;
        updated = true;
    }
    /* The X server may have replaced pixels since we last sampled this slot.
     * Rebind its EGLImage after acquire, retaining the import across moves. */
    if (updated) {
        glBindTexture(GL_TEXTURE_2D, tex->name);
        glEGLImageTargetTexture2DOES(GL_TEXTURE_2D, tex->image);
    }
    return true;
}

typedef struct { int left, top, right, bottom; } GpuDamage;

static void gpu_include(GpuDamage *d, const LiveItem *p) {
    int right = p->x + (int)p->width, bottom = p->y + (int)p->height;
    if (p->x < d->left) d->left = p->x;
    if (p->y < d->top) d->top = p->y;
    if (right > d->right) d->right = right;
    if (bottom > d->bottom) d->bottom = bottom;
}

/* Compare in stacking order. A move, replacement or restack damages both
 * footprints. Replay every overlapping layer in the clip, including alpha. */
static GpuDamage gpu_damage(const GpuOutput *out, const LiveFrame *f, LiveTexture **textures) {
    int w = (int)f->width, h = (int)f->height;
    if (!out->valid) return (GpuDamage){0,0,w,h};
    GpuDamage d = {w,h,0,0};
    for (unsigned i=0; i<out->count || i<f->count; ++i) {
        const LiveItem *a = i<out->count ? &out->items[i] : NULL;
        const LiveItem *b = i<f->count ? &f->items[i] : NULL;
        if (a && b && a->id == b->id && a->x == b->x && a->y == b->y &&
            a->width == b->width && a->height == b->height &&
            out->revisions[i] == textures[i]->revision) continue;
        if (a) gpu_include(&d, a);
        if (b) gpu_include(&d, b);
    }
    if (d.left < 0) d.left = 0;
    if (d.top < 0) d.top = 0;
    if (d.right > w) d.right = w;
    if (d.bottom > h) d.bottom = h;
    return d;
}

static bool gpu_draw(LiveGpu *g, const LiveFrame *frame, AHardwareBuffer **inputs,
                     LiveTexture **textures, AHardwareBuffer *target, int acquire_fd) {
    if (!target || frame->width != (uint32_t)g->width || frame->height != (uint32_t)g->height ||
        frame->count > LIVE_MAX) return false;
    if (acquire_fd >= 0) {
        struct pollfd fence = {.fd=acquire_fd, .events=POLLIN};
        if (poll(&fence, 1, 250) != 1 || fence.revents != POLLIN ||
            live_fence_type(acquire_fd) != LIVE_SYNC_FILE) return false;
    }
    gpu_mark(g, GPU_ACQUIRE);
    GpuOutput *out = NULL;
    for (int i = 0; i < GPU_OUTPUT_SLOTS; ++i) {
        GpuOutput *slot = &g->outputs[i];
        if (!slot->texture.buffer || slot->texture.buffer == target) { out = slot; break; }
    }
    if (!out || !gpu_import(g, &out->texture, target, false)) return false;
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, out->texture.name, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) return false;
    for (unsigned i = 0; i < frame->count; ++i) {
        bool updated = frame->items[i].flags & LIVE_CONTENT;
        if (inputs[i] == target || !gpu_import(g, textures[i], inputs[i], updated)) return false;
        /* A double-buffered input can have cycled twice since this output
         * was last used. Its slot number alone cannot establish equality. */
        if (updated || !textures[i]->revision) textures[i]->revision = ++g->revision;
    }
    if (glGetError() != GL_NO_ERROR) return false;
    gpu_mark(g, GPU_IMPORT);

    GpuDamage d = gpu_damage(out, frame, textures);
    if (d.left >= d.right || d.top >= d.bottom) {
        g->pixels = 0;
        gpu_mark(g, GPU_DRAW);
        gpu_mark(g, GPU_WAIT);
        return true;
    }
    g->pixels = (uint64_t)(d.right-d.left) * (d.bottom-d.top);
    out->valid = false;
    if (d.left || d.top || d.right != g->width || d.bottom != g->height) {
        glEnable(GL_SCISSOR_TEST);
        glScissor(d.left, d.top, d.right-d.left, d.bottom-d.top);
    } else glDisable(GL_SCISSOR_TEST);
    glClear(GL_COLOR_BUFFER_BIT);
    for (unsigned i = 0; i < frame->count; ++i) {
        const LiveItem *p = &frame->items[i];
        if (p->x >= d.right || p->y >= d.bottom ||
            p->x + (int)p->width <= d.left || p->y + (int)p->height <= d.top) continue;
        /* Both EGLImages start at buffer row zero. Map X y=0 to FBO row
         * zero (NDC -1, texture v=0); there is no window-surface Y flip. */
        float x0 = 2.f * p->x / g->width - 1.f;
        float y0 = 2.f * p->y / g->height - 1.f;
        float x1 = 2.f * (p->x + (int)p->width) / g->width - 1.f;
        float y1 = 2.f * (p->y + (int)p->height) / g->height - 1.f;
        const GLfloat v[] = { x0,y0,0,0, x1,y0,1,0, x0,y1,0,1, x1,y1,1,1 };
        glBindTexture(GL_TEXTURE_2D, textures[i]->name);
        glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 0, v);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    }
    gpu_mark(g, GPU_DRAW);
    /* LIVE_DONE also releases inputs. Never acknowledge a failed or incomplete
     * batch, even when SurfaceFlinger has already released the old output. */
    EGLSyncKHR sync = eglCreateSyncKHR(g->display, EGL_SYNC_FENCE_KHR, NULL);
    if (!sync) return false;
    EGLint status = eglClientWaitSyncKHR(g->display, sync, EGL_SYNC_FLUSH_COMMANDS_BIT_KHR, 250000000);
    eglDestroySyncKHR(g->display, sync);
    if (status != EGL_CONDITION_SATISFIED_KHR || glGetError() != GL_NO_ERROR) return false;
    gpu_mark(g, GPU_WAIT);
    out->count = frame->count;
    for (unsigned i=0; i<out->count; ++i) {
        out->items[i] = frame->items[i];
        out->revisions[i] = textures[i]->revision;
    }
    out->valid = true;
    return true;
}

#endif
