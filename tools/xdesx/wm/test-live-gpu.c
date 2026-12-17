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
static unsigned clears;
static void count_clear(GLbitfield mask) {
    ++clears;
    glClear(mask);
}
#define glClear count_clear
#include "live-gpu.h"
#undef glClear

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

static Pixel over(Pixel fg, Pixel bg) {
    return (Pixel){fg.r + (bg.r*(255-fg.a)+127)/255, fg.g + (bg.g*(255-fg.a)+127)/255,
                   fg.b + (bg.b*(255-fg.a)+127)/255, 255};
}

static void check(int w, int h) {
    LiveGpu gpu = {0};
    assert(gpu_init(&gpu, w, h, w > W*4));
    Pixel *bg = malloc(w*h*sizeof(Pixel)), *pixels = malloc(w*h*sizeof(Pixel)), top[W*H], cover[W*H];
    assert(bg && pixels);
    for (int y=0; y<h; ++y) for (int x=0; x<w; ++x)
        bg[y*w+x] = (Pixel){x % 251, y % 253, (x+y) % 247, 255};
    for (int i=0; i<W*H; ++i) cover[i] = (Pixel){32,96,60,i % 2 ? 255 : 128};
    AHardwareBuffer root, slot[LIVE_SLOTS], out[GPU_OUTPUT_SLOTS], overlay;
    create(&root, w, h, bg);
    create(&overlay, W, H, cover);
    for (int k=0; k<LIVE_SLOTS; ++k) create(&slot[k], W, H, NULL);
    for (int k=0; k<GPU_OUTPUT_SLOTS; ++k) create(&out[k], w, h, NULL);
    LiveTexture tx[4] = {0};
    GLuint read;
    glGenFramebuffers(1, &read);
    /* Return outputs in a non-round-robin order after the first two cycles. */
    const int queue[] = {0,1,2, 0,1,2, 0,2,1, 0,2,1, 2,1,0, 1,0,2, 0,1,2};
    for (int i=0; i<(int)(sizeof(queue)/sizeof(*queue)); ++i) {
        int k = i == 4;
        bool update = i == 0 || i == 4 || i == 5;
        if (update) {
            for (int j=0; j<W*H; ++j) top[j] = (Pixel){20+j+i, 5+j, 32+i, 128};
            glBindTexture(GL_TEXTURE_2D, slot[k].id);
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, top);
        }
        if (i == 14) {
            for (int j=0; j<w*h; ++j) bg[j].r ^= 0x7f;
            glBindTexture(GL_TEXTURE_2D, root.id);
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, bg);
        }
        bool swap = i == 10 || i == 13;
        LiveFrame f = {.width=w, .height=h, .count= i==17 ? 0 : i==11 ? 2 : 3};
        f.items[0] = (LiveItem){.id=1, .width=w, .height=h, .flags=(!i || i==14)?LIVE_CONTENT:0};
        LiveItem *p = &f.items[1+swap];
        *p = (LiveItem){.id=2, .width=W, .height=H, .slot=k, .flags=update ? LIVE_CONTENT : 0,
                        .x=i==7 ? -2 : i==8 ? w-2 : i==9 ? w/2 : 1,
                        .y=i==7 ? -1 : i==8 ? h-2 : i==9 ? h/2 : 1};
        f.items[2-swap] = (LiveItem){.id=3, .x=3, .y=2, .width=W, .height=H};
        AHardwareBuffer *inputs[] = {&root, swap?&overlay:&slot[k], swap?&slot[k]:&overlay};
        LiveTexture *textures[] = {&tx[0], swap?&tx[3]:&tx[1+k], swap?&tx[1+k]:&tx[3]};
        AHardwareBuffer *target = &out[queue[i]];
        if (!i) {
            int fd[2];
            assert(!pipe(fd));
            assert(!gpu_draw(&gpu, &f, inputs, textures, &out[0], fd[0]));
            close(fd[0]);
            close(fd[1]);
        }
        unsigned before = clears;
        gpu.trace = i==3 || i==6;
        memset(gpu.mark, 0, sizeof(gpu.mark));
        gpu.pixels = 99;
        gpu_mark(&gpu, GPU_SLOT);
        assert(gpu_draw(&gpu, &f, inputs, textures, target, -1));
        for (int m=GPU_ACQUIRE; m<GPU_MARKS; ++m)
            assert(gpu.trace ? gpu.mark[m] && gpu.mark[m]>=gpu.mark[m-1] : !gpu.mark[m]);
        if (gpu.trace) assert(gpu.pixels == (i==3 ? 0 : W*H));
        if (i<3 || i==14) assert(clears == before+1 && !glIsEnabled(GL_SCISSOR_TEST));
        if (i==3) assert(clears == before); /* reuse the identical first output */
        if (i==6) {
            /* The same input slot as frame 3, but refreshed twice on other outputs. */
            GLint box[4];
            glGetIntegerv(GL_SCISSOR_BOX, box);
            assert(clears == before+1 && glIsEnabled(GL_SCISSOR_TEST));
            assert(box[0]==1 && box[1]==1 && box[2]==W && box[3]==H);
        }
        glBindFramebuffer(GL_FRAMEBUFFER, read);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, target->id, 0);
        assert(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
        glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
        assert(glGetError() == GL_NO_ERROR);
        glBindFramebuffer(GL_FRAMEBUFFER, gpu.fbo);
        for (int y=0; y<h; ++y) for (int x=0; x<w; ++x) {
            Pixel want = f.count ? bg[y*w+x] : (Pixel){0,0,0,255}, got = pixels[y*w+x];
            int u = x-p->x, v = y-p->y;
            bool overlap = f.count==3 && x>=3 && x<3+W && y>=2 && y<2+H;
            if (overlap && swap) want = over(cover[(y-2)*W+x-3], want);
            if (f.count && u>=0 && u<W && v>=0 && v<H) want = over(top[v*W+u], want);
            if (overlap && !swap) want = over(cover[(y-2)*W+x-3], want);
            if (abs(got.r-want.r)>1 || abs(got.g-want.g)>1 || abs(got.b-want.b)>1 || got.a!=255) {
                fprintf(stderr, "frame %d wrong pixel at (%d,%d) on %dx%d\n", i, x, y, w, h);
                abort();
            }
        }
    }
    glDeleteFramebuffers(1, &read);
    for (int k=0; k<4; ++k) gpu_forget(&gpu, &tx[k]);
    gpu_destroy(&gpu);
    assert(eglGetCurrentContext() == EGL_NO_CONTEXT);
    free(pixels);
    free(bg);
    printf("PASS %dx%d: three outputs, scissor, stale slots, restack, alpha, backdrop, clear and timeout\n", w,h);
}

int main(void) {
    check(13, 9);
    check(2560, 1600);
    return 0;
}
