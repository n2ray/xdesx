#pragma once

#include <android/hardware_buffer.h>
#include <android/native_window_jni.h>
#include <android/choreographer.h>
#include <android/log.h>

#include <stdbool.h>
#include <X11/Xdefs.h>
#include <X11/keysymdef.h>
#include <jni.h>
#include <screenint.h>
#include <errno.h>
#include <sys/socket.h>
#include "linux/input-event-codes.h"
#include "buffer.h"
#include "frame-permit.h"
#include "cursor-motion.h"

#define PORT 17892
#define DOCUMENT_PORT_BASE 7900
#define MAGIC "0xDEADBEEF"

#ifdef __cplusplus
extern "C" {
#endif

struct lorie_shared_server_state;

void lorieConfigureNotify(int width, int height, int framerate, int frameCap, int dpi, size_t name_size, char* name);
void lorieEnableClipboardSync(Bool enable);
/* What a clipboard carries: text, which this server serves as UTF8_STRING and STRING, or a PNG image it serves as
 * image/png. */
enum { LORIE_CLIPBOARD_TEXT = 0, LORIE_CLIPBOARD_PNG = 1 };
/* The largest copy that crosses the socket. The app refuses a larger event and hangs up (it can not resynchronise a
 * stream it did not read to the end), so this server never sends one: a copy that grows past it in conversion stays on
 * the X side (clipboard.c). */
#define LORIE_CLIPBOARD_MAX (64u << 20)

void lorieSendClipboardData(const char* data, size_t len);
void lorieInitClipboard(void);
// xdesx: the X windows for the window exchange, see xwindows.c
void lorieInitWindows(void);
void lorieRegisterWindowsNatives(JNIEnv *env);
void lorieDrainWindowsRequests(void);
Bool lorieVidModeInit(ScreenPtr pScreen, uint32_t framerate);
void lorieVidModeUpdate(ScreenPtr pScreen, uint32_t framerate);
void lorieVidModeExtensionInit(void);
void lorieRequestClipboard(uint32_t serial);
void lorieHandleClipboardAnnounce(uint32_t mime);
void lorieHandleClipboardData(const char* data, size_t len, uint32_t mime, uint32_t serial);
void lorieSetStylusEnabled(Bool enabled);
void lorieSyncLockKeysState(uint8_t state);
void lorieWakeServer(void);
void lorieRecheckGpuCopies(void);
void lorieChoreographerFrameCallback(int64_t t, void* data);
// Starts the vsync callback chain: it keeps itself posted while there is a connection or a
// pending vblank, and stops otherwise (see lorieChoreographerFrameCallback).
void lorieSetChoreographer(AChoreographer* choreographer);
void lorieSetDesktopRefreshPaused(int paused);
void lorieActivityConnected(void);
void lorieSendSharedServerState(int memfd);
void lorieRegisterBuffer(LorieBuffer* buffer);
void lorieUnregisterBuffer(LorieBuffer* buffer);
bool lorieConnectionAlive(int fd);
extern bool lorieDebugEnabled; // Set from TERMUX_X11_DEBUG: by startLogcat in the app, by start() in the X server.
void lorieSetRendererWakeupCond(int fd);
void lorieSetCursorVisible(Bool visible);
void lorieSetCursorHidden(Bool hidden);
void lorieSendSyncReply(uint32_t serial);
void lorieSendHeartbeat(void);

typedef struct {
    uint16_t code; // Linux key code that does not fit into X keycode range.
    uint32_t keysym;
} lorieExtendedKey;
extern const lorieExtendedKey lorieExtendedKeys[];
extern const size_t lorieExtendedKeysCount;
void registerCmdEntryPointNatives(JNIEnv *env);
void lorieListenForKnocks(int port, const char *tag);

__unused void rendererTestCapabilities(int* legacy_drawing, int* gpu_present_disabled, int* renderer_relock);
int rendererRelockProbeChild(int fd);

static inline __always_inline void lorie_mutex_lock(pthread_mutex_t* mutex, pid_t* lockingPid, int connFd) {
    // Unfortunately there is no robust mutexes in bionic.
    // Posix does not define any valid way to unlock stuck non-robust mutex
    // so in the case if renderer or X server process unexpectedly die with locked mutex
    // we will simply reinitialize it.
    struct timespec ts = {0};
    while(true) {
        clock_gettime(CLOCK_REALTIME, &ts);

        // 33 msec is enough to complete any drawing operation on both X server and renderer side
        // In the case if mutex is locked most likely other thread died with the mutex locked
        ts.tv_nsec += 33UL * 1000000UL;
        if (ts.tv_nsec >= 1000000000L) {
            ts.tv_sec  += ts.tv_nsec / 1000000000L;
            ts.tv_nsec  = ts.tv_nsec % 1000000000L;
        }

        int ret = pthread_mutex_timedlock(mutex, &ts);
        if (ret == ETIMEDOUT) {
            if (*lockingPid == getpid() || lorieConnectionAlive(connFd))
                continue;

            pthread_mutexattr_t attr;
            pthread_mutex_t initializer = PTHREAD_MUTEX_INITIALIZER;
            pthread_mutexattr_init(&attr);
            pthread_mutexattr_setpshared(&attr, PTHREAD_PROCESS_SHARED);
            pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
            memcpy(mutex, &initializer, sizeof(initializer));
            pthread_mutex_init(mutex, &attr);
            // Mutex will be locked fine on the next iteration
        } else {
            *lockingPid = getpid();
            return;
        }
    }
}

static inline __always_inline void lorie_mutex_unlock(pthread_mutex_t* mutex, pid_t* lockingPid) {
    *lockingPid = 0;
    pthread_mutex_unlock(mutex);
}

typedef enum {
    EVENT_UNKNOWN __unused = 0,
    EVENT_SHARED_SERVER_STATE,
    EVENT_ADD_BUFFER,
    EVENT_REMOVE_BUFFER,
    EVENT_SCREEN_SIZE,
    EVENT_TOUCH,
    EVENT_MOUSE,
    EVENT_KEY,
    EVENT_STYLUS,
    EVENT_STYLUS_ENABLE,
    EVENT_UNICODE,
    EVENT_CLIPBOARD_ENABLE,
    EVENT_CLIPBOARD_ANNOUNCE,
    EVENT_CLIPBOARD_REQUEST,
    EVENT_CLIPBOARD_SEND,
    EVENT_WINDOW_FOCUS_CHANGED,
    EVENT_RENDERER_WAKEUP_COND,
    EVENT_GPU_COPY_DONE,
    EVENT_LOCK_KEYS_STATE,
    EVENT_SYNC,
    EVENT_SYNC_REPLY,
    EVENT_HEARTBEAT,
    EVENT_CURSOR_HIDDEN,
    EVENT_LAYOUT_KEY,
    EVENT_FINGER,
} eventType;

typedef union {
    uint8_t type;
    struct {
        uint8_t t;
        uint16_t width, height, framerate;
        size_t name_size;
        // On the wire this slot carries the X screen's DPI from xdesx (0: keep it) and the frame rate limit in force (0:
        // none, also what an older app sends); the server points it at the name it read after the event. Same size and
        // layout as before (arm64 only: 8 byte pointer), so an X server and an app of different versions still agree.
        union {
            char *name;
            struct {
                uint32_t dpi;
                uint32_t frameCap;
            };
        };
    } screenSize;
    struct {
        uint8_t t;
        unsigned long id;
    } removeBuffer;
    struct {
        uint8_t t;
        uint16_t type, id, x, y;
    } touch;
    struct {
        uint8_t t;
        float x, y;
        uint8_t detail, down, relative;
    } mouse;
    struct {
        uint8_t t;
        uint16_t key;
        uint8_t state;
    } key;
    struct {
        uint8_t t, state;
        uint32_t sym;
    } layoutKey;
    struct {
        uint8_t t;
        float x, y;
        uint16_t pressure;
        int8_t tilt_x, tilt_y;
        int16_t orientation;
        uint8_t buttons, eraser, mouse;
    } stylus;
    struct {
        uint8_t t, enable;
    } stylusEnable;
    struct {
        uint8_t t;
        Bool hidden;
    } cursorHidden;
    struct {
        uint8_t t;
        uint32_t code;
    } unicode;
    struct {
        uint8_t t;
        uint8_t enable;
    } clipboardEnable;
    struct {
        uint8_t t;
        uint32_t mime;
    } clipboardAnnounce;
    struct {
        uint8_t t;
        uint32_t mime;
        uint32_t count;
        uint32_t serial;
    } clipboardSend;
    struct {
        uint8_t t;
        uint8_t state; // bit0 = Caps Lock, bit1 = Num Lock, bit2 = Scroll Lock
    } lockKeysState;
    struct {
        uint8_t t;
        uint32_t serial;
    } sync;
    /* Existing 24-byte wire envelope (including on mixed-version reconnect).
     * 0 query, 1 tap, 2/3/4/5 drag begin/move/end/cancel. Reply carries kind. */
    struct {
        uint8_t t, op, kind;
        uint32_t serial;
        float x, y, scale;
    } finger;
} lorieEvent;
bool lorieFingerTarget(lorieEvent *e);

/*
 * One event socket has more than one writer in a process (the UI thread and the renderer
 * thread), and an event can be a header plus a payload or a file descriptor: take this lock
 * around the whole event so no other event can land in the middle of it. The caller takes the
 * lock and calls `lorieWriteEventLocked`, which writes the event in full, looping on short
 * writes; the fd that belongs to an event (or its payload) is written under the same lock.
 */
void lorieEventWriteLock(void);
void lorieEventWriteUnlock(void);
bool lorieWriteEventLocked(int fd, const lorieEvent* event, const void* payload, size_t payloadSize);

typedef struct { int16_t x1, y1, x2, y2; } LorieGpuCopyRect;

#define LORIE_GPU_COPY_MAX_RECTS 64
#define LORIE_GPU_COPY_QUEUE_CAPACITY 8

typedef struct {
    uint64_t serial;
    uint64_t srcBufferId;
    uint64_t dstBufferId;
    int16_t xOff, yOff;
    uint16_t numRects;
    LorieGpuCopyRect rects[LORIE_GPU_COPY_MAX_RECTS];
} LorieGpuCopyEntry;

/*
 * The X server and the app can come from different xdesx versions: an X server started before the
 * app was updated keeps running the old code. The app checks these before it uses the shared state.
 * Bump LORIE_SHARED_STATE_VERSION whenever struct lorie_shared_server_state (or anything in it) changes.
 */
#define LORIE_SHARED_STATE_MAGIC 0x4b534458u /* "XDSK" */
#define LORIE_SHARED_STATE_VERSION 1u

struct lorie_shared_server_state {
    // Set by the X server once the state is mapped: LORIE_SHARED_STATE_MAGIC, _VERSION and sizeof(the state).
    uint32_t magic, version, size;

    /*
     * Renderer and X server are separated into 2 different processes.
     * Root window and cursor content and properties are shared across these 2 processes.
     * Reading/drawing root window in renderer the same time X server writes it can cause
     * tearing, texture garbling and other visual artifacts so we should block X server while we are drawing.
     */
    pthread_mutex_t lock; // initialized at X server side.
    pid_t lockingPid;

    /*
     * Single-producer (X server, present_execute_copy)/single-consumer (renderer) ring buffer
     * of deferred GPU copies to be applied to the root window texture before it is drawn to screen.
     * X server only ever advances writeIndex, renderer only ever advances readIndex and completedSerial.
     */
    struct {
        volatile uint32_t writeIndex;
        volatile uint32_t readIndex;
        volatile uint64_t completedSerial;
        LorieGpuCopyEntry entries[LORIE_GPU_COPY_QUEUE_CAPACITY];
    } gpuCopyQueue;

    /* ID of root window texture to be drawn. */
    uint64_t rootWindowTextureID;

    /* A signal to renderer to update root window texture content from shared fragment if needed */
    volatile uint8_t drawRequested;

    /* Renderer is waiting for `lock`, the X server hands it over when the current request is done */
    volatile uint32_t rendererWaiting;

    /* The renderer may lock the root buffer again while the X server holds it locked for writing */
    volatile uint8_t rendererRelock;

    /* We should avoid triggering renderer if there is no output surface */
    volatile uint8_t surfaceAvailable;

    /*
     * We do not want to block the X server for an extended period; ideally, we would avoid blocking it at all.
     * However, if we don’t block the X server, it will overwrite root window memory fragment, causing tearing or frame distortion.
     * On some devices, there is no way to make EGL/GLES2 render a frame without calling eglSwapBuffers;
     * calls like glFinish, eglWaitGL, and eglWaitClient have no effect.
     * The only way to force EGL to render a frame and flush the command queue is by invoking eglSwapBuffers.
     * But eglSwapBuffers will not return until Android actually displays the frame.
     * Since we want to proceed as quickly as possible, waiting for the frame to be shown is not acceptable.
     *
     * Start at most one redraw per refresh. Claim the shared byte before drawing so a tick
     * during GPU work remains available when the renderer returns. Keep the byte layout and
     * polarity compatible with X servers and apps built against shared-state version 1.
     */
    volatile uint8_t waitForNextFrame;

    /* Needed to show FPS counter in logcat */
    volatile int renderedFrames;

    struct {
        // We should not allow updating cursor content the same time renderer draws it.
        // locking the mutex protecting the root window can cause waiting for the frame to be drawn which is unacceptable
        pthread_mutex_t lock; // initialized at X server side.
        pid_t lockingPid;
        uint32_t x, y, xhot, yhot, width, height;
        uint32_t bits[512*512]; // 1 megabyte should be enough for any cursor up to 512x512
        // Signals to renderer to update cursor's texture or its coordinates
        volatile uint8_t updated, moved, visible;
    } cursor;
};

#ifdef __cplusplus
}
#endif

#ifdef __cplusplus
#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include "list.h"

struct Renderer {
    EGLDisplay egl_display = EGL_NO_DISPLAY;
    EGLContext ctx = EGL_NO_CONTEXT;
    EGLSurface defaultSfc = EGL_NO_SURFACE, sfc = EGL_NO_SURFACE;
    EGLConfig cfg = nullptr;
    ANativeWindow *defaultWin = nullptr, *win = nullptr;
    struct xorg_list addedBuffers{}, buffers{}, removedBuffers{};
    volatile jint filtering = GL_NEAREST;
    /** The root's upscaler when it is not shown 1:1: 0 the filter above, 1 Catmull-Rom, 2 FSR 1 EASU. */
    volatile jint upscale = 0;
    /** Per upscaler (1, 2) and channel order (RGBA, BGRA); 0 when it did not build (the plain program then). */
    GLuint g_upscale_program[2][2] = {{0, 0}, {0, 0}};

    pthread_t thread = 0;
    volatile bool stopping = false;
    // Under stateLock: the thread has ended (EGL failed, or stopped). Nobody waits for it after that.
    bool threadDone = false;
    volatile bool stateChanged = false, windowChanged = false, viewportChanged = false;
    struct lorie_shared_server_state* pendingState = nullptr;
    ANativeWindow* pendingWin = nullptr;
    // ANATIVEWINDOW_TRANSFORM_* the compositor applies to win's buffers. The picture is drawn turned the other way
    // so it reaches the panel upright without the compositor rotating it. Only rotations, 0 for a view's own surface.
    int pendingTransform = 0, transform = 0;
    // transform while the root and the cursor are drawn, 0 for everything else (GPU copies into pixmaps)
    int ndcTransform = 0;
    volatile int viewportX = 0, viewportY = 0, viewportW = 0, viewportH = 0, expectedW = 0, expectedH = 0;
    volatile int hiddenBottom = 0;
    volatile int zoomPercent = 100;
    // Source point a pinch wants kept at a given viewport fraction. Negative sourceX = no pinch.
    volatile float pinchAnchorSourceX = -1.f, pinchAnchorSourceY = -1.f;
    volatile float pinchAnchorFracX = 0.5f, pinchAnchorFracY = 0.5f;
    volatile bool followCursorPan = true;
    float panSourceLeft = 0.f, panSourceTop = 0.f;
    float hiddenPanSourceTop = -1.f; // the vertical pan of the other keyboard state, negative until there was one
    bool bottomWasHidden = false;
    JNIEnv* rendererEnv = nullptr;
    JavaVM* jvm = nullptr; // Stashed by init() so initThread() can be reached via `this` from a plain (non-capturing) pthread_create callback.
    jclass lorieViewClass = nullptr;
    jobject thiz = nullptr; // global ref to the owning LorieView
    jmethodID setRendererViewportMethod = nullptr, liveCursorFailedMethod = nullptr;
    int reportedViewportX = -1, reportedViewportY = -1, reportedViewportW = -1, reportedViewportH = -1;
    float reportedSourceLeft = -1.f, reportedSourceTop = -1.f, reportedSourceWidth = -1.f, reportedSourceHeight = -1.f;

    pthread_mutex_t stateLock{};
    // Shared with the X server so it can signal us directly. Only this thread ever waits on it, so stateLock
    // (the companion mutex) doesn't need to be shared too.
    pthread_cond_t* stateCond = nullptr;
    pthread_cond_t stateChangeFinishCond{};
    pthread_spinlock_t bufferLock{};
    int stateCondFd = -1;
    struct lorie_shared_server_state* state = nullptr;
    struct {
        GLuint id;
        bool wasVisible;
    } cursor{};

    // Pending handoff is protected by stateLock. Only the renderer uses live.
    struct LiveCursor {
        struct ASurfaceControl *layer = nullptr;
        jlong serial = 0;
        int width = 0, height = 0, hotX = 0, hotY = 0;
        bool shown = false, motion = false, diagnostics = false;
        ARect src{}, dst{};
        unsigned samples = 0;
    } pendingLive{}, live{};
    bool liveChanged = false;

    bool setLiveCursor(jlong serial, bool motion, bool diagnostics);
    bool updateLiveCursor(bool visible, int desktopW, int desktopH);
    void dropLiveCursor(bool notify);

    // FBO used to blit deferred Present "copy" entries (see lorieTryScheduleGpuCopy) into the root texture.
    GLuint gpuCopyFbo = 0;

    GLuint g_texture_program = 0, gv_pos = 0, gv_coords = 0;
    GLuint g_texture_program_bgra = 0, gv_pos_bgra = 0, gv_coords_bgra = 0;

    EGLint configAttribs[13] = {
        EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
        EGL_RED_SIZE, 8,
        EGL_GREEN_SIZE, 8,
        EGL_BLUE_SIZE, 8,
        EGL_ALPHA_SIZE, 0,
        EGL_NONE
    };

    // Formerly function-local statics; moved here for the same reason as everything else above -
    // they are per-instance state, not per-process.
    uint64_t dstSizeLogCount = 0, srcSizeLogCount = 0;
    uint64_t lastRequestedBufferId = 0;
    // gpuCopyQueue.writeIndex the last prefetchGpuCopyBuffers() covered (renderer thread only).
    uint32_t prefetchedWrite = 0;
    // Once a copy was skipped, completedSerial must never pass it: it is a high-water mark, so
    // any later serial would acknowledge the skipped one too (renderer thread only).
    bool gpuCopyAckBlocked = false;

    volatile int* connFdPtr = nullptr;
    int connFd() const { return connFdPtr ? *connFdPtr : -1; }

    void init(JNIEnv* env, jobject thiz);
    void destroy();
    void* initThread();
    void* run();  // initThread once attached: EGL, then the loop
    int getWakeupCondFd() const;
    void setFiltering(jint f);
    void testCapabilities(int* legacy_drawing, int* gpu_present_disabled, int* renderer_relock);
    void setSharedState(struct lorie_shared_server_state* newState);
    void addBuffer(LorieBuffer* buf);
    void removeBuffer(uint64_t id);
    void removeAllBuffers();
    void setWindow(JNIEnv* env, jobject jsfc, int transformHint);
    void setViewport(int x, int y, int w, int h, int ew, int eh, int hidden);
    void setZoom(int percent);
    void setZoomAnchor(float sourceX, float sourceY, float fracX, float fracY);
    void clearZoomAnchor();
    void setFollowCursorPan(bool enabled);
    void releaseWinAndSurface(ANativeWindow** anw, EGLSurface* esfc);
    void refreshContext();
    LorieBuffer* findBuffer(uint64_t id);
    LorieBuffer* findBufferWithRetry(uint64_t id);
    void prefetchGpuCopyBuffers();
    // Returns the highest serial actually applied (0: none, nothing to fence); ackSerial is the
    // highest serial safe to publish as completed (skips pin everything after them).
    uint64_t applyPendingGpuCopiesLocked(uint64_t* ackSerial);
    void applyPendingGpuCopies();
    void redrawLocked(bool* waitingForBuffers);
    bool shouldWait(bool* waitingForBuffers);
    void threadLoop();
    void bindTexture(GLuint id) const;
    void notifyGpuCopyDone() const;
    void reportViewport(int dstX, int dstY, int dstW, int dstH, float left, float top, float width, float height);
    void drawRegion(GLuint id, float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1, uint8_t flip,
                    GLuint program = 0);
    bool drawCursor(float displayWidth, float displayHeight, float sourceLeft, float sourceTop, float cursorX, float cursorY);
};
#endif

#ifdef __cplusplus
extern "C" {
#endif

extern const int android_to_linux_keycode[320];

#ifdef __cplusplus
}
#endif
