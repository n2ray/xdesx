/* Run with test-live-gpu.sh. Substitute Mesa texture storage for gralloc.
 * The shaders, EGLImage siblings, draw calls and completion fences are real.
 * A device is still needed to verify Android buffer import and scanout. */
#define EGL_EGLEXT_PROTOTYPES 1
#define GL_GLEXT_PROTOTYPES 1
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include "live-wire.h"

typedef struct AHardwareBuffer { GLuint id; } AHardwareBuffer;
#define EXT(name) ((__typeof__(&name))eglGetProcAddress(#name))
static EGLImageKHR mesa_image(EGLDisplay d, EGLContext c, EGLenum target, EGLClientBuffer client,
                              const EGLint *attrs) {
    assert(c == EGL_NO_CONTEXT && target == EGL_NATIVE_BUFFER_ANDROID);
    GLuint id = ((AHardwareBuffer *)client)->id;
    return EXT(eglCreateImageKHR)(d, eglGetCurrentContext(), EGL_GL_TEXTURE_2D_KHR,
                                  (EGLClientBuffer)(uintptr_t)id, attrs);
}
#define eglGetNativeClientBufferANDROID(b) ((EGLClientBuffer)(b))
#define eglCreateImageKHR mesa_image
#define glEGLImageTargetTexture2DOES(...) EXT(glEGLImageTargetTexture2DOES)(__VA_ARGS__)
#define eglClientWaitSyncKHR(...) EXT(eglClientWaitSyncKHR)(__VA_ARGS__)
#define eglCreateSyncKHR(...) EXT(eglCreateSyncKHR)(__VA_ARGS__)
#define eglDestroySyncKHR(...) EXT(eglDestroySyncKHR)(__VA_ARGS__)
#define eglDestroyImageKHR(...) EXT(eglDestroyImageKHR)(__VA_ARGS__)
#include "live-gpu.h"

typedef struct { uint8_t r, g, b, a; } Pixel;
enum { W = 5, H = 4 };

static void create(AHardwareBuffer *b, int w, int h, const Pixel *pixels) {
    glGenTextures(1, &b->id);
    glBindTexture(GL_TEXTURE_2D, b->id);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    assert(glGetError() == GL_NO_ERROR);
}

static void check(int w, int h, int frames) {
    LiveGpu gpu = {0};
    assert(gpu_init(&gpu, w, h));
    Pixel *bg = malloc(w*h*sizeof(Pixel)), *pixels = malloc(w*h*sizeof(Pixel)), top[W*H];
    assert(bg && pixels);
    for (int y=0; y<h; ++y) for (int x=0; x<w; ++x)
        bg[y*w+x] = (Pixel){x % 251, y % 253, (x+y) % 247, 255};
    AHardwareBuffer root, slot[2], out[2];
    create(&root, w, h, bg);
    for (int k=0; k<2; ++k) {
        create(&slot[k], W, H, NULL);
        create(&out[k], w, h, NULL);
    }
    LiveTexture tx[3] = {0};
    LiveFrame f = {.width=w, .height=h, .count=2,
                   .items={{.width=w, .height=h}, {.width=W, .height=H}}};
    LiveItem *p = &f.items[1];
    GLuint read;
    glGenFramebuffers(1, &read);
    for (int i=0; i<frames; ++i) {
        int k = (i/3) & 1;
        /* Refresh a slot on every third frame. Move without writing in between. */
        f.items[0].flags = i ? 0 : LIVE_NEW | LIVE_CONTENT;
        p->flags = i % 3 ? 0 : LIVE_CONTENT;
        p->slot = k;
        if (p->flags & LIVE_CONTENT) {
            for (int j=0; j<W*H; ++j) top[j] = (Pixel){20+j+i, 5+j, 32+i, 128};
            glBindTexture(GL_TEXTURE_2D, slot[k].id);
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, top);
        }
        p->x = i%3 == 0 ? -2 : i%3 == 1 ? w-2 : w/2;
        p->y = i%3 == 0 ? -1 : i%3 == 1 ? h-2 : h/2;
        AHardwareBuffer *inputs[] = {&root, &slot[k]};
        LiveTexture *textures[] = {&tx[0], &tx[1+k]};
        if (!i) {
            int fd[2];
            assert(!pipe(fd));
            assert(!gpu_draw(&gpu, &f, inputs, textures, &out[0], fd[0]));
            close(fd[0]);
            close(fd[1]);
        }
        assert(gpu_draw(&gpu, &f, inputs, textures, &out[i&1], -1));
        glBindFramebuffer(GL_FRAMEBUFFER, read);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, out[i&1].id, 0);
        assert(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
        glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
        assert(glGetError() == GL_NO_ERROR);
        glBindFramebuffer(GL_FRAMEBUFFER, gpu.fbo);
        for (int y=0; y<h; ++y) for (int x=0; x<w; ++x) {
            Pixel want = bg[y*w+x], got = pixels[y*w+x];
            int u = x-p->x, v = y-p->y;
            if (u>=0 && u<W && v>=0 && v<H) {
                Pixel fg = top[v*W+u];
                want.r = fg.r + (want.r*(255-fg.a)+127)/255;
                want.g = fg.g + (want.g*(255-fg.a)+127)/255;
                want.b = fg.b + (want.b*(255-fg.a)+127)/255;
            }
            if (abs(got.r-want.r)>1 || abs(got.g-want.g)>1 || abs(got.b-want.b)>1 || got.a!=255) {
                fprintf(stderr, "frame %d wrong pixel at (%d,%d) on %dx%d\n", i, x, y, w, h);
                abort();
            }
        }
    }
    glDeleteFramebuffers(1, &read);
    for (int k=0; k<3; ++k) gpu_forget(&gpu, &tx[k]);
    gpu_destroy(&gpu);
    assert(eglGetCurrentContext() == EGL_NO_CONTEXT);
    free(pixels);
    free(bg);
    printf("PASS %dx%d: %d frames, slot reuse, translation, clipping, alpha, row order and timeout\n", w,h,frames);
}

int main(void) {
    check(13, 9, 40);
    check(2560, 1600, 4);
    return 0;
}
