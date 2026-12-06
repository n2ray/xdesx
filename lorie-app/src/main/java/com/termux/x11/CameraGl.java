package com.termux.x11;

import android.graphics.SurfaceTexture;
import android.opengl.EGL14;
import android.opengl.EGLConfig;
import android.opengl.EGLContext;
import android.opengl.EGLDisplay;
import android.opengl.EGLExt;
import android.opengl.EGLSurface;
import android.opengl.GLES11Ext;
import android.opengl.GLES20;
import android.opengl.GLES30;
import android.os.Handler;
import android.os.HandlerThread;
import android.system.ErrnoException;
import android.system.Os;
import android.util.Size;
import android.view.Surface;

import java.io.FileDescriptor;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.FloatBuffer;
import java.util.concurrent.FutureTask;
import java.util.concurrent.TimeUnit;
import java.util.function.Consumer;
import java.util.function.IntSupplier;
import java.util.function.LongConsumer;

/**
 * A camera's frames made into what xdesk-camera hands to PipeWire, on the GPU: the camera writes into a SurfaceTexture
 * (GPU-only buffers, the HAL's own tiled format: no CPU conversion in the camera HAL, as for a preview on screen), and
 * one draw turns the picture upright, fits it into the negotiated size (black bars) and converts it into NV12, I420
 * or YUY2 bytes, packed four per RGBA8 pixel. glReadPixels into a pixel buffer, then one copy into the memfd slot.
 * All GL is on its own thread; the camera thread only learns which slot is ready (done) or that this broke (broken).
 */
final class CameraGl {
    private static final String VS = "attribute vec2 p;\nvoid main() { gl_Position = vec4(p, 0.0, 1.0); }\n";
    /*
     * One output RGBA8 pixel = 4 bytes of the frame; its row in the target = its row in memory (glReadPixels gives
     * row 0 first). Y: 4 pixels of a row. NV12: then H/2 rows of U V U V. I420: then the U plane's rows, two (of W/2
     * bytes) per target row, then the V plane's. YUY2: Y0 U Y1 V, 2 pixels per target pixel. BT.601 limited range, as
     * xdesk-camera's own conversion passes the camera's values through.
     */
    private static final String FS = "#extension GL_OES_EGL_image_external : require\n"
            + "precision highp float;\n"
            + "uniform samplerExternalOES tex;\n"
            + "uniform vec4 crop;\n"  // the buffer's picture: s, t of its first pixel, width, height (texture units)
            + "uniform vec4 fit;\n"   // the upright picture in the output: x, y, width, height (pixels, y down)
            + "uniform float rot;\n"  // clockwise quarter turns that make the camera's picture upright
            + "const vec3 KY = vec3(65.481, 128.553, 24.966) / 255.0;\n"
            + "const vec3 KU = vec3(-37.797, -74.203, 112.0) / 255.0;\n"
            + "const vec3 KV = vec3(112.0, -93.786, -18.214) / 255.0;\n"
            + "bool at(vec2 p, out vec3 c) {\n"   // the camera's colour at output point p (pixels); false: a black bar
            + "  vec2 u = (p - fit.xy) / fit.zw;\n"
            + "  if (u.x < 0.0 || u.y < 0.0 || u.x > 1.0 || u.y > 1.0) return false;\n"
            + "  vec2 b = rot < 0.5 ? u : rot < 1.5 ? vec2(u.y, 1.0 - u.x) : rot < 2.5 ? 1.0 - u : vec2(1.0 - u.y, u.x);\n"
            + "  c = texture2D(tex, crop.xy + b * crop.zw).rgb;\n"
            + "  return true;\n"
            + "}\n"
            + "float Y(vec2 p) { vec3 c; return at(p, c) ? dot(KY, c) + 16.0 / 255.0 : 16.0 / 255.0; }\n"
            + "vec2 C(vec2 p) { vec3 c; return at(p, c) ? vec2(dot(KU, c), dot(KV, c)) + 128.0 / 255.0 : vec2(128.0 / 255.0); }\n"
            + "void main() {\n"
            + "  vec2 f = floor(gl_FragCoord.xy);\n"
            + "#if FMT == 2\n"
            + "  vec2 p = vec2(f.x * 2.0, f.y);\n"
            + "  vec2 c = C(p + vec2(1.0, 0.5));\n"
            + "  gl_FragColor = vec4(Y(p + vec2(0.5, 0.5)), c.x, Y(p + vec2(1.5, 0.5)), c.y);\n"
            + "#else\n"
            + "  if (f.y < H) {\n"
            + "    vec2 p = vec2(f.x * 4.0 + 0.5, f.y + 0.5);\n"
            + "    gl_FragColor = vec4(Y(p), Y(p + vec2(1.0, 0.0)), Y(p + vec2(2.0, 0.0)), Y(p + vec2(3.0, 0.0)));\n"
            + "    return;\n"
            + "  }\n"
            + "#if FMT == 0\n"  // chroma sampled at the middle of its 2x2 luma pixels
            + "  vec2 p = vec2(f.x * 4.0 + 1.0, (f.y - H) * 2.0 + 1.0);\n"
            + "  gl_FragColor = vec4(C(p), C(p + vec2(2.0, 0.0)));\n"
            + "#else\n"
            + "  float k = f.y - H;\n"
            + "  float v = step(H / 4.0, k);\n"  // 0: the U plane, 1: the V plane
            + "  k -= v * H / 4.0;\n"
            + "  vec2 p = vec2(mod(f.x * 4.0, W / 2.0) * 2.0 + 1.0, (k * 2.0 + floor(f.x * 4.0 / (W / 2.0))) * 2.0 + 1.0);\n"
            + "  vec2 a = C(p), b = C(p + vec2(2.0, 0.0)), c = C(p + vec2(4.0, 0.0)), d = C(p + vec2(6.0, 0.0));\n"
            + "  gl_FragColor = v < 0.5 ? vec4(a.x, b.x, c.x, d.x) : vec4(a.y, b.y, c.y, d.y);\n"
            + "#endif\n"
            + "#endif\n"
            + "}\n";
    private static final FloatBuffer QUAD = ByteBuffer.allocateDirect(8 * 4).order(ByteOrder.nativeOrder())
            .asFloatBuffer().put(new float[] { -1, -1, 1, -1, -1, 1, 1, 1 });

    private final HandlerThread thread = new HandlerThread("xdesk-camera-gl");
    private final Handler gl;
    private final int W, H, fmt, tw, th, bytes, camW, camH, slots;
    private final long slot;
    private final FileDescriptor shm;
    private final IntSupplier rotation;
    private final LongConsumer done;
    private final Consumer<Exception> broken;
    private final float[] m = new float[16];
    private EGLDisplay dpy = EGL14.EGL_NO_DISPLAY;
    private EGLContext ctx = EGL14.EGL_NO_CONTEXT;
    private EGLSurface surf = EGL14.EGL_NO_SURFACE;
    private SurfaceTexture st;
    private Surface surface;
    private int uCrop, uFit, uRot;
    private long next;
    private boolean dead;

    /** The frame's size in bytes, 0 when this cannot make it (another format, or a size the packing does not fit). */
    static int bytes(int w, int h, String fmt) {
        int f = format(fmt);
        // Up to 2048 target rows: gl_FragCoord may be mediump (fp16) in GLSL ES 1.00, exact only that far
        if (f < 0 || w <= 0 || h <= 0 || w % 8 != 0 || h % 4 != 0 || w > 4096 || h > 1360) return 0;
        return f == 2 ? w * h * 2 : w * h * 3 / 2;
    }

    private static int format(String fmt) {
        return "NV12".equals(fmt) ? 0 : "I420".equals(fmt) ? 1 : "YUY2".equals(fmt) ? 2 : -1;
    }

    /**
     * Ready when this returns (EGL and GL set up, else it throws). shm: this one's own descriptor (closed by release());
     * frames go to slot (next % slots) * slot. done(offset) and broken(e) are called on the GL thread.
     */
    CameraGl(Size cam, int w, int h, String fmtName, FileDescriptor shm, long slot, int slots, IntSupplier rotation,
             LongConsumer done, Consumer<Exception> broken) throws Exception {
        W = w;
        H = h;
        fmt = format(fmtName);
        bytes = bytes(w, h, fmtName);
        tw = fmt == 2 ? w / 2 : w / 4;
        th = fmt == 2 ? h : h * 3 / 2;
        camW = cam.getWidth();
        camH = cam.getHeight();
        this.shm = shm;
        this.slot = slot;
        this.slots = slots;
        this.rotation = rotation;
        this.done = done;
        this.broken = broken;
        thread.start();
        gl = new Handler(thread.getLooper());
        FutureTask<Void> setup = new FutureTask<>(() -> {
            if (bytes == 0 || bytes > slot) throw new IllegalArgumentException(w + "x" + h + " " + fmtName);
            setup();
            return null;
        });
        gl.post(setup);
        try {
            setup.get(3, TimeUnit.SECONDS);
        } catch (Exception e) {
            release();
            throw e;
        }
    }

    Surface surface() {
        return surface;
    }

    private void setup() {
        dpy = EGL14.eglGetDisplay(EGL14.EGL_DEFAULT_DISPLAY);
        int[] v = new int[2];
        if (dpy == EGL14.EGL_NO_DISPLAY || !EGL14.eglInitialize(dpy, v, 0, v, 1)) throw egl("eglInitialize");
        EGLConfig[] cfg = new EGLConfig[1];
        int[] n = new int[1];
        if (!EGL14.eglChooseConfig(dpy, new int[] { EGL14.EGL_RENDERABLE_TYPE, EGLExt.EGL_OPENGL_ES3_BIT_KHR,
                EGL14.EGL_SURFACE_TYPE, EGL14.EGL_PBUFFER_BIT, EGL14.EGL_RED_SIZE, 8, EGL14.EGL_GREEN_SIZE, 8,
                EGL14.EGL_BLUE_SIZE, 8, EGL14.EGL_ALPHA_SIZE, 8, EGL14.EGL_NONE }, 0, cfg, 0, 1, n, 0) || n[0] < 1)
            throw egl("eglChooseConfig");
        ctx = EGL14.eglCreateContext(dpy, cfg[0], EGL14.EGL_NO_CONTEXT,
                new int[] { EGL14.EGL_CONTEXT_CLIENT_VERSION, 3, EGL14.EGL_NONE }, 0);
        if (ctx == EGL14.EGL_NO_CONTEXT) throw egl("eglCreateContext");
        surf = EGL14.eglCreatePbufferSurface(dpy, cfg[0], new int[] { EGL14.EGL_WIDTH, 1, EGL14.EGL_HEIGHT, 1, EGL14.EGL_NONE }, 0);
        if (surf == EGL14.EGL_NO_SURFACE) throw egl("eglCreatePbufferSurface");
        if (!EGL14.eglMakeCurrent(dpy, surf, surf, ctx)) throw egl("eglMakeCurrent");

        int prog = GLES20.glCreateProgram();
        GLES20.glAttachShader(prog, shader(GLES20.GL_VERTEX_SHADER, VS));
        GLES20.glAttachShader(prog, shader(GLES20.GL_FRAGMENT_SHADER,
                FS.replaceFirst("\n", "\n#define FMT " + fmt + "\n#define W " + W + ".0\n#define H " + H + ".0\n")));
        GLES20.glBindAttribLocation(prog, 0, "p");
        GLES20.glLinkProgram(prog);
        int[] ok = new int[1];
        GLES20.glGetProgramiv(prog, GLES20.GL_LINK_STATUS, ok, 0);
        if (ok[0] == 0) throw new IllegalStateException("link: " + GLES20.glGetProgramInfoLog(prog));
        GLES20.glUseProgram(prog);
        uCrop = GLES20.glGetUniformLocation(prog, "crop");
        uFit = GLES20.glGetUniformLocation(prog, "fit");
        uRot = GLES20.glGetUniformLocation(prog, "rot");
        GLES20.glUniform1i(GLES20.glGetUniformLocation(prog, "tex"), 0);
        GLES20.glEnableVertexAttribArray(0);
        GLES20.glVertexAttribPointer(0, 2, GLES20.GL_FLOAT, false, 0, QUAD.position(0));

        int[] id = new int[2];
        GLES20.glGenTextures(2, id, 0);
        GLES20.glActiveTexture(GLES20.GL_TEXTURE0);
        GLES20.glBindTexture(GLES20.GL_TEXTURE_2D, id[1]);  // the target: the frame's bytes
        GLES20.glTexImage2D(GLES20.GL_TEXTURE_2D, 0, GLES20.GL_RGBA, tw, th, 0, GLES20.GL_RGBA, GLES20.GL_UNSIGNED_BYTE, null);
        GLES20.glTexParameteri(GLES20.GL_TEXTURE_2D, GLES20.GL_TEXTURE_MIN_FILTER, GLES20.GL_NEAREST);
        GLES20.glTexParameteri(GLES20.GL_TEXTURE_2D, GLES20.GL_TEXTURE_MAG_FILTER, GLES20.GL_NEAREST);
        int[] fbo = new int[1];
        GLES20.glGenFramebuffers(1, fbo, 0);
        GLES20.glBindFramebuffer(GLES20.GL_FRAMEBUFFER, fbo[0]);
        GLES20.glFramebufferTexture2D(GLES20.GL_FRAMEBUFFER, GLES20.GL_COLOR_ATTACHMENT0, GLES20.GL_TEXTURE_2D, id[1], 0);
        int status = GLES20.glCheckFramebufferStatus(GLES20.GL_FRAMEBUFFER);
        if (status != GLES20.GL_FRAMEBUFFER_COMPLETE) throw new IllegalStateException("framebuffer 0x" + Integer.toHexString(status));
        GLES20.glViewport(0, 0, tw, th);
        GLES20.glBindTexture(GLES11Ext.GL_TEXTURE_EXTERNAL_OES, id[0]);  // the camera's
        GLES20.glTexParameteri(GLES11Ext.GL_TEXTURE_EXTERNAL_OES, GLES20.GL_TEXTURE_MIN_FILTER, GLES20.GL_LINEAR);
        GLES20.glTexParameteri(GLES11Ext.GL_TEXTURE_EXTERNAL_OES, GLES20.GL_TEXTURE_MAG_FILTER, GLES20.GL_LINEAR);
        GLES20.glTexParameteri(GLES11Ext.GL_TEXTURE_EXTERNAL_OES, GLES20.GL_TEXTURE_WRAP_S, GLES20.GL_CLAMP_TO_EDGE);
        GLES20.glTexParameteri(GLES11Ext.GL_TEXTURE_EXTERNAL_OES, GLES20.GL_TEXTURE_WRAP_T, GLES20.GL_CLAMP_TO_EDGE);
        int[] pbo = new int[1];
        GLES30.glGenBuffers(1, pbo, 0);
        GLES30.glBindBuffer(GLES30.GL_PIXEL_PACK_BUFFER, pbo[0]);
        GLES30.glBufferData(GLES30.GL_PIXEL_PACK_BUFFER, bytes, null, GLES30.GL_STREAM_READ);
        int err = GLES20.glGetError();
        if (err != GLES20.GL_NO_ERROR) throw new IllegalStateException("GL error 0x" + Integer.toHexString(err));

        st = new SurfaceTexture(id[0]);
        st.setDefaultBufferSize(camW, camH);
        st.setOnFrameAvailableListener(t -> frame(), gl);
        surface = new Surface(st);
    }

    private void frame() {
        if (dead) return;
        try {
            st.updateTexImage();
            // The picture's place in the texture: where the matrix puts the unit square. Its turn (for a display in
            // the phone's natural orientation, mirrored for the front camera) is not used: the buffer is as the
            // sensor sees it, as ImageReader's, and rotation() says how to turn that, as for the "f" frames.
            st.getTransformMatrix(m);
            float s0 = m[12], t0 = m[13], s1 = m[0] + m[4] + m[12], t1 = m[1] + m[5] + m[13];
            GLES20.glUniform4f(uCrop, Math.min(s0, s1), Math.min(t0, t1), Math.abs(s1 - s0), Math.abs(t1 - t0));
            // Fitted as geometry() in xdesk-camera.c
            int r = rotation.getAsInt();
            long rw = r % 180 != 0 ? camH : camW, rh = r % 180 != 0 ? camW : camH, cw, ch;
            if ((long) W * rh <= (long) H * rw) {
                cw = W;
                ch = Math.max(1, rh * W / rw);
            } else {
                ch = H;
                cw = Math.max(1, rw * H / rh);
            }
            GLES20.glUniform4f(uFit, (W - cw) / 2, (H - ch) / 2, cw, ch);
            GLES20.glUniform1f(uRot, r / 90);
            GLES20.glDrawArrays(GLES20.GL_TRIANGLE_STRIP, 0, 4);
            GLES30.glReadPixels(0, 0, tw, th, GLES20.GL_RGBA, GLES20.GL_UNSIGNED_BYTE, 0);  // into the pixel buffer
            // Waits here (this thread only) for the GPU's draw, a millisecond or two: no frame of extra latency
            ByteBuffer b = (ByteBuffer) GLES30.glMapBufferRange(GLES30.GL_PIXEL_PACK_BUFFER, 0, bytes, GLES30.GL_MAP_READ_BIT);
            if (b == null) throw new IllegalStateException("glMapBufferRange 0x" + Integer.toHexString(GLES20.glGetError()));
            long off = (next++ % slots) * slot;
            try {
                for (int pos = 0; pos < bytes; ) {
                    b.position(pos);
                    pos += Os.pwrite(shm, b, off + pos);
                }
            } finally {
                GLES30.glUnmapBuffer(GLES30.GL_PIXEL_PACK_BUFFER);
            }
            done.accept(off);
        } catch (ErrnoException | IOException | RuntimeException e) {
            dead = true;
            broken.accept(e);
        }
    }

    /** Everything goes, on the GL thread (after a frame in progress). */
    void release() {
        gl.post(() -> {
            dead = true;
            if (st != null) {
                st.setOnFrameAvailableListener(null);
                st.release();
            }
            if (surface != null) surface.release();
            if (dpy != EGL14.EGL_NO_DISPLAY) {
                // Not eglTerminate: the display is the process's, xdesx's renderer uses it too
                EGL14.eglMakeCurrent(dpy, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_CONTEXT);
                if (surf != EGL14.EGL_NO_SURFACE) EGL14.eglDestroySurface(dpy, surf);
                if (ctx != EGL14.EGL_NO_CONTEXT) EGL14.eglDestroyContext(dpy, ctx);  // its textures, buffers, program
                EGL14.eglReleaseThread();
            }
            try { Os.close(shm); } catch (ErrnoException ignored) { }
            thread.quitSafely();
        });
    }

    private static int shader(int type, String src) {
        int s = GLES20.glCreateShader(type);
        GLES20.glShaderSource(s, src);
        GLES20.glCompileShader(s);
        int[] ok = new int[1];
        GLES20.glGetShaderiv(s, GLES20.GL_COMPILE_STATUS, ok, 0);
        if (ok[0] == 0) throw new IllegalStateException("shader: " + GLES20.glGetShaderInfoLog(s));
        return s;
    }

    private static IllegalStateException egl(String what) {
        return new IllegalStateException(what + " 0x" + Integer.toHexString(EGL14.eglGetError()));
    }
}
