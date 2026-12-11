/*
 * glbench2: the driver's own frame time for the two costs a WebGL scene has, measured with no window,
 * no browser and no compositor - an EGL pbuffer and one GLES3 context through zink, on whichever
 * Vulkan driver the environment names.
 *
 * Why: the browsers' numbers (Firefox ~50 fps on Turnip, ~20 on the vendor driver, Chrome the other
 * way round) mix three costs: the driver's work, the browser's frame handoff and presentation. This
 * measures only the first, so the other two can be subtracted instead of guessed.
 *
 *   fill     one quad covering the pbuffer, an 8-iteration complex-multiply shader: the fill rate,
 *            so a page's fragment load can be sized from it
 *   draws    2000 draw calls of 10 instanced quads each: per-draw submission cost, the other half of
 *            what a "20000 fish" page costs a driver
 *
 * Usage: glbench2 [width] [height]
 */
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define INSTANCES 20000
#define DRAW_CALLS 2000
#define PER_CALL (INSTANCES / DRAW_CALLS)

static double now(void)
{
   struct timespec t;
   clock_gettime(CLOCK_MONOTONIC, &t);
   return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}

static GLuint compile(GLenum kind, const char *src)
{
   GLuint s = glCreateShader(kind);
   glShaderSource(s, 1, &src, NULL);
   glCompileShader(s);
   GLint ok = 0;
   glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
   if (!ok) {
      char log[1024];
      glGetShaderInfoLog(s, sizeof log, NULL, log);
      fprintf(stderr, "shader: %s\n", log);
      exit(1);
   }
   return s;
}

static const char *vs =
   "#version 300 es\n"
   "layout(location=0) in vec2 corner;\n"
   "layout(location=1) in vec2 offset;\n"
   "layout(location=2) in vec2 scaleAndPhase;\n"
   "layout(location=3) in vec4 tint;\n"
   "uniform float frame;\n"
   "out vec2 uv; out vec4 color; out float phase;\n"
   "void main() {\n"
   "  phase = scaleAndPhase.y;\n"
   "  vec2 wobble = 0.02 * vec2(sin(frame * 0.05 + phase), cos(frame * 0.04 + phase));\n"
   "  vec2 p = offset + wobble + corner * scaleAndPhase.x;\n"
   "  uv = corner * 0.5 + 0.5;\n"
   "  color = tint;\n"
   "  gl_Position = vec4(p, 0.0, 1.0);\n"
   "}\n";

static const char *fs =
   "#version 300 es\n"
   "precision highp float;\n"
   "in vec2 uv; in vec4 color; in float phase;\n"
   "out vec4 frag;\n"
   "void main() {\n"
   "  vec2 q = uv * 6.0 + phase;\n"
   "  float n = 0.0;\n"
   "  for (int i = 0; i < 8; i++) {\n"
   "    q = vec2(q.x * q.x - q.y * q.y, 2.0 * q.x * q.y) * 0.62 + vec2(0.13, 0.07);\n"
   "    n += 0.125 * sin(q.x * 3.0 + q.y);\n"
   "  }\n"
   "  float body = smoothstep(0.95, 0.35, length(uv - 0.5));\n"
   "  frag = vec4(color.rgb * (0.55 + 0.45 * abs(n)) * body, 1.0);\n"
   "}\n";

struct instance {
   float offset[2];
   float scale, phase;
   float tint[4];
};

/* A fixed seed: the same instance data on every run, in every browser and driver. */
static void fill_instances(struct instance *v)
{
   unsigned s = 12345u;
   for (int i = 0; i < INSTANCES; i++) {
      s = s * 1103515245u + 12345u;
      float a = (float)((s >> 8) & 0xffff) / 65535.0f;
      s = s * 1103515245u + 12345u;
      float b = (float)((s >> 4) & 0xffff) / 65535.0f;
      s = s * 1103515245u + 12345u;
      float c = (float)((s >> 8) & 0xffff) / 65535.0f;
      v[i].offset[0] = a * 2.0f - 1.0f;
      v[i].offset[1] = b * 2.0f - 1.0f;
      v[i].scale = 0.018f + c * 0.008f;   /* ~35-50 px quads on a 1920-wide buffer */
      v[i].phase = a * 6.2831f;
      v[i].tint[0] = 0.2f + 0.8f * a;
      v[i].tint[1] = 0.2f + 0.8f * b;
      v[i].tint[2] = 0.2f + 0.8f * c;
      v[i].tint[3] = 1.0f;
   }
}

static double phase_run(GLint frame_uniform, int calls)
{
   const double warmup = 1.0, measure = 4.0;
   double t0 = now(), t = t0;
   long frames = 0, measured = 0;
   double measured_start = 0, measured_end = 0;

   while (t - t0 < warmup + measure) {
      glUniform1f(frame_uniform, (GLfloat)frames);
      for (int i = 0; i < calls; i++)
         glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, PER_CALL);
      glFinish();
      frames++;
      t = now();
      if (t - t0 >= warmup && measured_start == 0)
         measured_start = t;
      if (t - t0 >= warmup + measure && measured_end == 0)
         measured_end = t;
      measured = frames;
   }
   double elapsed = measured_end - measured_start;
   return elapsed > 0 ? (double)measured / elapsed : 0.0;
}

static GLuint program(GLint *frame_uniform)
{
   GLuint p = glCreateProgram();
   glAttachShader(p, compile(GL_VERTEX_SHADER, vs));
   glAttachShader(p, compile(GL_FRAGMENT_SHADER, fs));
   glLinkProgram(p);
   GLint ok = 0;
   glGetProgramiv(p, GL_LINK_STATUS, &ok);
   if (!ok) {
      char log[1024];
      glGetProgramInfoLog(p, sizeof log, NULL, log);
      fprintf(stderr, "link: %s\n", log);
      exit(1);
   }
   *frame_uniform = glGetUniformLocation(p, "frame");
   return p;
}

/* Both drawings share one vertex layout: a unit quad in vbo_corner, and one instance record per
 * quad.  The fill case is one instance whose scale is 2, so its quad covers the whole pbuffer. */
static void bind_attribs(GLuint vbo_corner, GLuint vbo_inst)
{
   glBindBuffer(GL_ARRAY_BUFFER, vbo_corner);
   glEnableVertexAttribArray(0);
   glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, (void *)0);
   glBindBuffer(GL_ARRAY_BUFFER, vbo_inst);
   glEnableVertexAttribArray(1);
   glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(struct instance), (void *)0);
   glVertexAttribDivisor(1, 1);
   glEnableVertexAttribArray(2);
   glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(struct instance), (void *)8);
   glVertexAttribDivisor(2, 1);
   glEnableVertexAttribArray(3);
   glVertexAttribPointer(3, 4, GL_FLOAT, GL_FALSE, sizeof(struct instance), (void *)16);
   glVertexAttribDivisor(3, 1);
}

int main(int argc, char **argv)
{
   int W = argc > 1 ? atoi(argv[1]) : 1920;
   int H = argc > 2 ? atoi(argv[2]) : 1080;

   EGLDisplay dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
   if (!eglInitialize(dpy, NULL, NULL)) {
      fprintf(stderr, "eglInitialize failed 0x%x\n", eglGetError());
      return 1;
   }
   EGLint cfg_attrs[] = { EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
                          EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
                          EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8,
                          EGL_NONE };
   EGLConfig cfg;
   EGLint n = 0;
   if (!eglChooseConfig(dpy, cfg_attrs, &cfg, 1, &n) || n < 1) {
      fprintf(stderr, "no EGL config\n");
      return 1;
   }
   EGLint pb_attrs[] = { EGL_WIDTH, W, EGL_HEIGHT, H, EGL_NONE };
   EGLSurface surf = eglCreatePbufferSurface(dpy, cfg, pb_attrs);
   EGLint ctx_attrs[] = { EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE };
   EGLContext ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, ctx_attrs);
   if (!surf || !ctx || !eglMakeCurrent(dpy, surf, surf, ctx)) {
      fprintf(stderr, "context failed 0x%x\n", eglGetError());
      return 1;
   }

   printf("vendor=%s\nrenderer=%s\nversion=%s\n",
          (const char *)glGetString(GL_VENDOR), (const char *)glGetString(GL_RENDERER),
          (const char *)glGetString(GL_VERSION));
   printf("pbuffer=%dx%d\n", W, H);

   struct instance *inst = malloc(sizeof *inst * INSTANCES);
   fill_instances(inst);

   const GLfloat corners[8] = { -1, -1, 1, -1, -1, 1, 1, 1 };
   GLuint vbo_corner = 0;
   glGenBuffers(1, &vbo_corner);
   glBindBuffer(GL_ARRAY_BUFFER, vbo_corner);
   glBufferData(GL_ARRAY_BUFFER, sizeof corners, corners, GL_STATIC_DRAW);

   GLuint vbo_inst = 0;
   glGenBuffers(1, &vbo_inst);
   glBindBuffer(GL_ARRAY_BUFFER, vbo_inst);
   glBufferData(GL_ARRAY_BUFFER, sizeof *inst * INSTANCES, inst, GL_STATIC_DRAW);

   struct instance full = { { 0, 0 }, 2.0f, 0.0f, { 1, 1, 1, 1 } };
   GLuint vbo_full = 0;
   glGenBuffers(1, &vbo_full);
   glBindBuffer(GL_ARRAY_BUFFER, vbo_full);
   glBufferData(GL_ARRAY_BUFFER, sizeof full, &full, GL_STATIC_DRAW);

   GLint frame_uniform = 0;
   GLuint prog = program(&frame_uniform);
   glUseProgram(prog);
   glViewport(0, 0, W, H);
   glDisable(GL_DEPTH_TEST);
   glDisable(GL_BLEND);
   glClearColor(0, 0, 0, 1);

   /* fill: one full-screen quad per frame */
   GLuint vao_fill = 0;
   glGenVertexArrays(1, &vao_fill);
   glBindVertexArray(vao_fill);
   bind_attribs(vbo_corner, vbo_full);
   double fill_fps = phase_run(frame_uniform, 1);

   /* draws: 2000 draw calls of 10 instanced quads */
   GLuint vao_inst = 0;
   glGenVertexArrays(1, &vao_inst);
   glBindVertexArray(vao_inst);
   bind_attribs(vbo_corner, vbo_inst);
   double draw_fps = phase_run(frame_uniform, DRAW_CALLS);

   double px = (double)W * (double)H;
   printf("fill  1quad   fps=%.2f ms=%.2f gpx_per_s=%.2f\n", fill_fps, 1000.0 / fill_fps,
          fill_fps * px / 1e9);
   printf("draws_%d   fps=%.2f ms=%.2f us_per_draw=%.2f\n", DRAW_CALLS, draw_fps,
          1000.0 / draw_fps, 1e6 / draw_fps / DRAW_CALLS);
   return 0;
}
