#ifndef ADRENO_FRAMEGEN_H
#define ADRENO_FRAMEGEN_H
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <string.h>

// One zero-initialized instance per ES3 context. Set scale before afg_init to
// estimate motion on luma downscaled by that factor (0 or 1: full resolution).
typedef struct {
    GLuint fbo, luma[2], flow, reverse, convert, warp;
    int w, h, bx, by, nx, ny, index, history;
    void (GL_APIENTRY *estimate)(GLuint, GLuint, GLuint);
    int scale;
} afg_context;
static const char afg_vertex[] =
    "#version 300 es\nvoid main(){vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);gl_Position=vec4(p*2.-1.,0,1);}";
// Box-filter scale x scale source texels into one luma texel.
static const char afg_luminance[] =
    "#version 300 es\nprecision highp float;precision highp int;uniform highp sampler2D frame;uniform int scale;out vec4 color;"
    "void main(){ivec2 o=ivec2(gl_FragCoord.xy)*scale,m=textureSize(frame,0)-1;vec3 s=vec3(0);"
    "for(int y=0;y<scale;y++)for(int x=0;x<scale;x++)s+=texelFetch(frame,min(o+ivec2(x,y),m),0).rgb;"
    "color=vec4(dot(s/float(scale*scale),vec3(.299,.587,.114)),0,0,1);}";
#include "afg_midpoint.h"

// The caller's bindings survive every afg_* call; blend, scissor, depth and
// stencil tests must be off, as in a default context.
typedef struct {
    GLint program, draw, read, active, viewport[4], textures[4], samplers[4];
    GLboolean dither;
} afg_state;
static void afg_save(afg_state *s) {
    glGetIntegerv(GL_CURRENT_PROGRAM, &s->program);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &s->draw);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &s->read);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &s->active);
    glGetIntegerv(GL_VIEWPORT, s->viewport);
    for (int i = 0; i < 4; i++) {
        glActiveTexture(GL_TEXTURE0 + i);
        glGetIntegerv(GL_SAMPLER_BINDING, &s->samplers[i]);
        glBindSampler(i, 0);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &s->textures[i]);
    }
    s->dither = glIsEnabled(GL_DITHER);
    glDisable(GL_DITHER);
}
static void afg_restore(const afg_state *s) {
    for (int i = 0; i < 4; i++) {
        glActiveTexture(GL_TEXTURE0 + i);
        glBindTexture(GL_TEXTURE_2D, s->textures[i]);
        glBindSampler(i, s->samplers[i]);
    }
    glActiveTexture(s->active);
    glUseProgram(s->program);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, s->draw);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, s->read);
    glViewport(s->viewport[0], s->viewport[1], s->viewport[2], s->viewport[3]);
    if (s->dither)
        glEnable(GL_DITHER);
}
// Errors left by the caller must not be blamed on the next afg call. Bounded:
// a lost context may report forever.
static void afg_clear_errors(void) {
    for (int i = 0; i < 16 && glGetError() != GL_NO_ERROR; i++) {
    }
}

static GLuint afg_program(const char *fragment) {
    GLuint prog = glCreateProgram();
    const char *src[] = {afg_vertex, fragment};
    for (int i = 0; i < 2; i++) {
        GLuint sh = glCreateShader(i ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER);
        glShaderSource(sh, 1, &src[i], NULL);
        glCompileShader(sh);
        glAttachShader(prog, sh);
        glDeleteShader(sh);
    }
    glLinkProgram(prog);
    GLint ok = 0;
    glGetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (!ok) {
        glDeleteProgram(prog);
        return 0;
    }
    return prog;
}
static void afg_texture_params(GLint filter) {
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}
static inline void afg_destroy(afg_context *ctx) {
    GLuint textures[] = {ctx->luma[0], ctx->luma[1], ctx->flow, ctx->reverse};
    glDeleteTextures(4, textures);
    glDeleteFramebuffers(1, &ctx->fbo);
    if (ctx->convert) glDeleteProgram(ctx->convert);
    if (ctx->warp) glDeleteProgram(ctx->warp);
    memset(ctx, 0, sizeof *ctx);
}
static int afg_setup(afg_context *ctx) {
    GLint n = 0;
    glGetIntegerv(GL_NUM_EXTENSIONS, &n);
    int supported = 0;
    for (GLint i = 0; i < n; i++)
        if (!strcmp((const char *)glGetStringi(GL_EXTENSIONS, i), "GL_QCOM_motion_estimation"))
            supported = 1;
    if (!supported)
        return 0;
    ctx->estimate = (void (GL_APIENTRY *)(GLuint, GLuint, GLuint))eglGetProcAddress("glTexEstimateMotionQCOM");
    if (!ctx->estimate) return 0;
    glGetIntegerv(0x8c90, &ctx->bx); // MOTION_ESTIMATION_SEARCH_BLOCK_X_QCOM
    glGetIntegerv(0x8c91, &ctx->by);
    if (ctx->bx <= 0 || ctx->by <= 0)
        return 0;
    int s = ctx->scale;
    ctx->nx = ((ctx->w + s - 1) / s + ctx->bx - 1) / ctx->bx;
    ctx->ny = ((ctx->h + s - 1) / s + ctx->by - 1) / ctx->by;
    ctx->convert = afg_program(afg_luminance);
    ctx->warp = afg_program(afg_midpoint);
    if (!ctx->convert || !ctx->warp)
        return 0;
    glUseProgram(ctx->convert);
    glUniform1i(glGetUniformLocation(ctx->convert, "scale"), s);
    glUseProgram(ctx->warp);
    glUniform1i(glGetUniformLocation(ctx->warp, "flow"), 1);
    glUniform1i(glGetUniformLocation(ctx->warp, "previousColor"), 2);
    glUniform1i(glGetUniformLocation(ctx->warp, "reverseFlow"), 3);
    glUniform2f(glGetUniformLocation(ctx->warp, "cell"), (float)(ctx->bx * s), (float)(ctx->by * s));
    glUniform1f(glGetUniformLocation(ctx->warp, "scale"), (float)s);
    glGenTextures(2, ctx->luma);
    glGenTextures(1, &ctx->flow);
    glGenTextures(1, &ctx->reverse);
    glActiveTexture(GL_TEXTURE0);
    for (int i = 0; i < 2; i++) {
        glBindTexture(GL_TEXTURE_2D, ctx->luma[i]);
        afg_texture_params(GL_NEAREST);
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_R8, ctx->nx * ctx->bx, ctx->ny * ctx->by);
        glBindTexture(GL_TEXTURE_2D, i ? ctx->reverse : ctx->flow);
        afg_texture_params(GL_LINEAR);
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA16F, ctx->nx, ctx->ny);
    }
    glGenFramebuffers(1, &ctx->fbo);
    return glGetError() == GL_NO_ERROR;
}
// 1 when usable, 0 to fall back to plain presentation; a failure frees everything.
static inline int afg_init(afg_context *ctx, int w, int h) {
    GLint limit = 0;
    afg_clear_errors();
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &limit);
    if (w <= 0 || h <= 0 || w > limit || h > limit || ctx->scale < 0 || ctx->scale > 2) {
        memset(ctx, 0, sizeof *ctx);
        return 0;
    }
    ctx->w = w;
    ctx->h = h;
    if (ctx->scale < 1) ctx->scale = 1;
    afg_state saved;
    afg_clear_errors();
    afg_save(&saved);
    int ok = afg_setup(ctx);
    afg_restore(&saved);
    if (!ok)
        afg_destroy(ctx);
    return ok;
}
static int afg_draw(afg_context *ctx, GLuint tex, GLuint shader, int w, int h) {
    glBindFramebuffer(GL_FRAMEBUFFER, ctx->fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        return 0;
    glViewport(0, 0, w, h);
    glUseProgram(shader);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    return glGetError() == GL_NO_ERROR;
}

static inline void afg_reset(afg_context *ctx) { ctx->history = 0; }

// -1 on failure, 0 while priming history, 1 when output contains a midpoint.
// previous must be the current of the preceding call; after skipping a real
// frame, call afg_reset.
static inline int afg_process(afg_context *ctx, GLuint previous, GLuint current, GLuint output) {
    afg_state saved;
    afg_clear_errors();
    afg_save(&saved);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, ctx->flow);
    glActiveTexture(GL_TEXTURE3);
    glBindTexture(GL_TEXTURE_2D, ctx->reverse);
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, previous);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, current);
    int ok = afg_draw(ctx, ctx->luma[ctx->index], ctx->convert, ctx->nx * ctx->bx, ctx->ny * ctx->by);
    // Submit the luma pass before the QCOM engine reads it on tile-based GPUs.
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glFlush();
    if (ok && ctx->history) {
        ctx->estimate(ctx->luma[1 - ctx->index], ctx->luma[ctx->index], ctx->flow);
        ok = glGetError() == GL_NO_ERROR;
        if (ok) {
            ctx->estimate(ctx->luma[ctx->index], ctx->luma[1 - ctx->index], ctx->reverse);
            ok = glGetError() == GL_NO_ERROR;
        }
        if (ok) ok = afg_draw(ctx, output, ctx->warp, ctx->w, ctx->h);
    }

    afg_restore(&saved);
    if (!ok) {
        afg_reset(ctx);
        return -1;
    }
    int ready = ctx->history;
    ctx->history = 1;
    ctx->index ^= 1;
    return ready;
}
#endif
