#pragma clang diagnostic ignored "-Wunknown-pragmas"
#pragma clang diagnostic ignored "-Wstrict-prototypes"
#pragma ide diagnostic ignored "cppcoreguidelines-narrowing-conversions"
#pragma ide diagnostic ignored "cert-err34-c"
#pragma ide diagnostic ignored "ConstantConditionsOC"
#pragma ide diagnostic ignored "ConstantFunctionResult"
#pragma ide diagnostic ignored "bugprone-integer-division"
#pragma clang diagnostic ignored "-Wmissing-noreturn"
#pragma clang diagnostic ignored "-Wformat-nonliteral"

#ifdef HAVE_DIX_CONFIG_H
#include <dix-config.h>
#endif

#include <sys/eventfd.h>
#include <sys/socket.h>
#include <android/hardware_buffer.h>
#include <sys/errno.h>
#include <limits.h>
#include <stdint.h>
#include <libxcvt/libxcvt.h>
#include <X11/X.h>
#include <X11/Xmd.h>
#include <X11/Xatom.h>
#include <sys/wait.h>
#include <sys/syscall.h>
#include <linux/futex.h>
#include <present.h>
#include <sys/mman.h>
#include <fcntl.h>
#include <unistd.h>
#include <dri3.h>
#include <sys/stat.h>
#include <dlfcn.h>
#include "fb.h"
#include "inputstr.h"
#include "mipointer.h"
#include "micmap.h"
#include "miline.h"
#include "shmint.h"
#include "present_priv.h"
#include "misyncshm.h"
#include "glxserver.h"
#include "glxutil.h"
#include "fbconfigs.h"
#include "inpututils.h"
#include "exa.h"
#include "drm_fourcc.h"
#include "opaque.h"
#include "propertyst.h"
#include "extension.h"
#ifdef XF86VIDMODE
#include <X11/extensions/xf86vmproto.h>
#endif

#include "lorie.h"
#include "tick-grid.h"
#include "tick-handoff.h"

Bool todGlamorAttivo(void);   // tod-glamor.c
Bool todGlamorPrepara(ScreenPtr screen);
void todGlamorSpegni(void);
void todGlamorAggiorna(PixmapPtr pixmap, RegionPtr zona);
PixmapPtr todGlamorCreaRadice(ScreenPtr screen, int width, int height, int depth);
int todGlamorMaxLato(void);
struct LorieBuffer *todGlamorVetrina(int i);
Bool todGlamorUnaVetrina(PixmapPtr radice);
Bool todGlamorPubblica(PixmapPtr radice, RegionPtr zona);
int todGlamorDupFence(PixmapPtr radice);
struct LorieBuffer *todGlamorPronta(PixmapPtr radice);
Bool todGlamorInVolo(PixmapPtr radice);
void todGlamorMostrata(PixmapPtr radice);
void *todGlamorStaccaRadice(PixmapPtr pixmap);
void todGlamorLiberaRadice(void *radice);
void todGlamorMisura(uint64_t muro);
PixmapPtr todGlamorPixmapFromFds(ScreenPtr screen, CARD8 num_fds, const int *fds, CARD16 width, CARD16 height,
                                 const CARD32 *strides, const CARD32 *offsets, CARD8 depth, CARD8 bpp, CARD64 modifier);
int todGlamorFdsFromPixmap(ScreenPtr screen, PixmapPtr pixmap, int *fds, uint32_t *strides, uint32_t *offsets,
                           uint64_t *modifier);

#define DRM_FORMAT_MOD_LINEAR 0

#define unused __attribute__((unused))
#define log(prio, ...) __android_log_print(ANDROID_LOG_ ## prio, "LorieNative", __VA_ARGS__)
// Lines that should also land in xdesx.log (the X server's stderr), which can be read without adb.
#define logBoth(prio, fmt, ...) do { log(prio, fmt, ##__VA_ARGS__); dprintf(2, "LorieNative: " fmt "\n", ##__VA_ARGS__); } while (0)

extern DeviceIntPtr lorieMouse, lorieKeyboard;

#define CREATE_PIXMAP_USAGE_LORIEBUFFER_BACKED 5

struct vblank {
    struct xorg_list link;
    uint64_t id, msc;
};

static struct present_screen_info loriePresentInfo;
static dri3_screen_info_rec lorieDri3Info;
static ExaDriverRec lorieExa;

typedef struct {
    DamagePtr damage;
    OsTimerPtr fpsTimer;

    SetWindowPixmapProcPtr SetWindowPixmap;
    CloseScreenProcPtr CloseScreen;

    int eventFd, stateFd;

    struct lorie_shared_server_state* state;
    struct {
        Bool legacyDrawing;
        uint32_t width, height;
        char name[1024];
        uint32_t framerate;
    } root;

    Bool dri3;
    Bool gpuPresentDisabled;
    int rendererRelock;

    uint64_t vblank_interval;
    struct xorg_list vblank_queue;
    // Queued vblanks, for lorieFramesNeeded(): it runs on the Choreographer's thread and must not
    // walk a list the server thread is changing.
    volatile uint32_t vblank_pending;
    uint64_t current_msc;
    // The vsync time current_msc counts (CLOCK_MONOTONIC, microseconds). Present is given the two as one pair,
    // so a client's timebase is the refresh that has happened, not the moment the server read the clock.
    uint64_t msc_ust;

    uint64_t gpuCopySerialCounter;
    uint64_t rootGpuCopyPending;

    Bool requestLockHeld;
    Bool awaitRootDamage;
    Bool frameHeld;   // tod: this refresh's permit, taken from the renderer until the vetrina in flight is shown
} lorieScreenInfo;

ScreenPtr pScreenPtr;
static lorieScreenInfo lorieScreen = {
        .stateFd = -1,
        .root.width = 1280,
        .root.height = 1024,
        .root.framerate = 30,
        .root.name = "screen",
        .dri3 = TRUE,
        .vblank_queue = { &lorieScreen.vblank_queue, &lorieScreen.vblank_queue },
}, *pvfb = &lorieScreen;
static char *xstartup = NULL;
static char **xstartupArgv = NULL;
static char *documentTag = NULL;

// Owned by the activity process, handed to us over the connection socket. Points at a placeholder until
// the first connection so callers don't need a NULL check.
static pthread_cond_t rendererCondPlaceholder = PTHREAD_COND_INITIALIZER;
static pthread_cond_t* volatile rendererCond = &rendererCondPlaceholder;

typedef struct {
    LorieBuffer *buffer;
    bool flipped, wasLocked, imported, gpuOnly;
    // Number of CPU accesses in progress that started a dma-buf sync, and whether one of them writes.
    uint8_t dmaBufAccessDepth;
    bool dmaBufAccessWrite;
    void *locked;
    void *mem;
    AHardwareBuffer *androidFrame;  // EXA only. Consumer owns this handle until pixmap destruction.
} LoriePixmapPriv;

// tod: con glamor EXA non c'è, quindi nessun dato privato di EXA
#define LORIE_PIXMAP_PRIV_FROM_PIXMAP(pixmap) (pixmap && !todGlamorAttivo() ? ((LoriePixmapPriv*) exaGetPixmapDriverPrivate(pixmap)) : NULL)
#define LORIE_BUFFER_FROM_PIXMAP(pixmap) (pixmap && !todGlamorAttivo() ? ((LoriePixmapPriv*) exaGetPixmapDriverPrivate(pixmap))->buffer : NULL)

// tod: the app is given the root's buffer, with glamor its vetrine (tod-glamor.c)
static void lorieRegisterRoot(void) {
    if (!todGlamorAttivo()) {
        lorieRegisterBuffer(LORIE_BUFFER_FROM_PIXMAP((PixmapPtr) pScreenPtr->devPrivate));
        return;
    }
    lorieRegisterBuffer(todGlamorVetrina(0));
    lorieRegisterBuffer(todGlamorVetrina(1));
}

static LorieBuffer *lorieEnsureGpuSampleable(PixmapPtr pixmap, int8_t type) {
    LoriePixmapPriv *priv = LORIE_PIXMAP_PRIV_FROM_PIXMAP(pixmap);
    const LorieBuffer_Desc *desc;
    if (!priv || !priv->buffer || priv->mem)
        return NULL;

    desc = LorieBuffer_description(priv->buffer);
    if (desc->type == LORIEBUFFER_REGULAR) {
        LorieBuffer_convert(priv->buffer, type, AHARDWAREBUFFER_FORMAT_R8G8B8X8_UNORM);
        if (desc->type != LORIEBUFFER_REGULAR) {
            // LorieBuffer_convert does not report status but it does not let the type change in the case of error.
            pScreenPtr->ModifyPixmapHeader(pixmap, 0, 0, 0, 0, desc->stride * 4, NULL);
            LorieBuffer_lock(priv->buffer, &priv->locked);
        }
    }

    return desc->type == type ? priv->buffer : NULL;
}

static Bool lorieServerDebugEnabled = FALSE;

void OsVendorInit(void) {
    pthread_mutexattr_t mutex_attr;

    if (lorieScreen.stateFd != -1) // already initialized
        return;

    lorieServerDebugEnabled = getenv("TERMUX_X11_DEBUG") != NULL;

    if (-1 == (lorieScreen.stateFd = LorieBuffer_createRegion("xserver", sizeof(*lorieScreen.state)))) {
        dprintf(2, "FATAL: Failed to allocate server state.\n");
        _exit(1);
    }

    lorieScreen.state = mmap(NULL, sizeof(*lorieScreen.state), PROT_READ|PROT_WRITE, MAP_SHARED, lorieScreen.stateFd, 0);
    if (!lorieScreen.state || lorieScreen.state == MAP_FAILED) {
        dprintf(2, "FATAL: Failed to map server state.\n");
        _exit(1);
    }
    // Lets an app from another xdesx version see that it can not use this state, see lorie.h.
    lorieScreen.state->magic = LORIE_SHARED_STATE_MAGIC;
    lorieScreen.state->version = LORIE_SHARED_STATE_VERSION;
    lorieScreen.state->size = sizeof(*lorieScreen.state);

    pthread_mutexattr_init(&mutex_attr);
    pthread_mutexattr_setpshared(&mutex_attr, PTHREAD_PROCESS_SHARED);
    pthread_mutexattr_settype(&mutex_attr, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&lorieScreen.state->lock, &mutex_attr);
    pthread_mutex_init(&lorieScreen.state->cursor.lock, &mutex_attr);
    lorieScreen.state->cursor.visible = TRUE;

    lorieListenForKnocks(documentTag ? DOCUMENT_PORT_BASE + atoi(display) : PORT, documentTag);
}

// Queued from handleLorieEvents (input thread) to run on the main thread, i.e. the same thread that
// signals rendererCond from lorieRedraw/lorieMoveCursor - so the swap and the unmap below can never race
// a signal.
static Bool lorieSetRendererWakeupCondWorkProc(__unused ClientPtr client, void* closure) {
    int fd = (int) (intptr_t) closure;
    pthread_cond_t* newCond = mmap(NULL, sizeof(pthread_cond_t), PROT_READ|PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd); // mmap already keeps the region alive.
    if (newCond == MAP_FAILED) {
        log(ERROR, "Failed to map renderer wakeup cond var, keeping the old one");
        return TRUE;
    }

    pthread_cond_t* old = rendererCond;
    rendererCond = newCond;
    pthread_cond_signal(newCond); // in case a signal was sent to `old` right before this swap

    if (old != &rendererCondPlaceholder)
        munmap(old, sizeof(pthread_cond_t));

    return TRUE;
}

void lorieSetRendererWakeupCond(int fd) {
    QueueWorkProc(lorieSetRendererWakeupCondWorkProc, NULL, (void*) (intptr_t) fd);
    lorieWakeServer();
}

static AChoreographer* lorieChoreographer = NULL;
static pthread_mutex_t lorieFrameLock = PTHREAD_MUTEX_INITIALIZER;
static Bool lorieFrameScheduled = FALSE;

static int desktopRefreshPaused;
static Bool desktopRefreshEnabled(void) {
    return !__atomic_load_n(&desktopRefreshPaused, __ATOMIC_ACQUIRE);
}

// Keep a short tail so related damage, fence completions and cursor changes share
// one callback chain. Only the server thread examines the X damage region.
static unsigned desktopTicksLeft;
static int frameClockIdle;
// Ticks the Choreographer's callback took but lorieRedraw has not counted yet. The callback publishes the vsync
// time of each and a running count as one pair, and the server thread counts an MSC for every tick it finds and
// gives Present the last one's time, so a redraw that runs late still reports the refreshes its ticks stood for.
// A count and a stamp published as two words can be read a tick apart, and that is an MSC stamped with a vsync
// it does not count: see tick-handoff.h and the host test (lorie/tests/tick-handoff.c).
static LorieTickHandoff tickHandoff;

// The tick grid (nanoseconds, on the vsync's clock): the vsync time the next tick is meant for. One interval
// apart, so a late or an early callback cannot move it; see lorieTickAt (tick-grid.h).
static uint64_t tickGrid;

// What the frame clock did since lorieFramecounter last printed it: callbacks it saw, ticks it took, and the
// intervals between them. Written on the Choreographer's thread, printed and cleared on the server's.
static uint32_t clockCallbacks, clockTicks;
static uint32_t clockCallbackGaps, clockTickGaps;
static uint64_t clockCallbackSum, clockCallbackMin = ~0ull, clockCallbackMax;
static uint64_t clockTickSum, clockTickMin = ~0ull, clockTickMax;
static uint64_t clockLastCallback, clockLastTick;

static void clockMin(uint64_t *slot, uint64_t value) {
    uint64_t current = __atomic_load_n(slot, __ATOMIC_RELAXED);
    while (value < current &&
           !__atomic_compare_exchange_n(slot, &current, value, 1, __ATOMIC_RELAXED, __ATOMIC_RELAXED))
        ;
}

static void clockMax(uint64_t *slot, uint64_t value) {
    uint64_t current = __atomic_load_n(slot, __ATOMIC_RELAXED);
    while (value > current &&
           !__atomic_compare_exchange_n(slot, &current, value, 1, __ATOMIC_RELAXED, __ATOMIC_RELAXED))
        ;
}

// One callback of the frame clock, for lorieFramecounter's five-second line. A gap over a second is a pause of
// the tick chain (nobody needed a frame) or a stall, not an interval, so it is not counted.
static void clockSawCallback(uint64_t now) {
    uint64_t previous = clockLastCallback;
    clockLastCallback = now;
    __atomic_add_fetch(&clockCallbacks, 1, __ATOMIC_RELAXED);
    if (!previous || now <= previous || now - previous >= 1000000000ull)
        return;
    __atomic_add_fetch(&clockCallbackSum, now - previous, __ATOMIC_RELAXED);
    __atomic_add_fetch(&clockCallbackGaps, 1, __ATOMIC_RELAXED);
    clockMin(&clockCallbackMin, now - previous);
    clockMax(&clockCallbackMax, now - previous);
}

// A tick, with the vsync it was taken for: the interval between ticks is what the X screen's rate really is.
static void clockSawTick(uint64_t vsync) {
    uint64_t previous = clockLastTick;
    clockLastTick = vsync;
    __atomic_add_fetch(&clockTicks, 1, __ATOMIC_RELAXED);
    if (!previous || vsync <= previous || vsync - previous >= 1000000000ull)
        return;
    __atomic_add_fetch(&clockTickSum, vsync - previous, __ATOMIC_RELAXED);
    __atomic_add_fetch(&clockTickGaps, 1, __ATOMIC_RELAXED);
    clockMin(&clockTickMin, vsync - previous);
    clockMax(&clockTickMax, vsync - previous);
}

static Bool lorieFramesNeeded(void) {
    return __atomic_load_n(&pvfb->vblank_pending, __ATOMIC_ACQUIRE) ||
           (conn_fd != -1 && desktopRefreshEnabled() &&
            __atomic_load_n(&desktopTicksLeft, __ATOMIC_ACQUIRE) != 0);
}

// Can be called from any thread: AChoreographer queues the callback on its own looper.
static void lorieScheduleFrame(void) {
    pthread_mutex_lock(&lorieFrameLock);
    if (lorieChoreographer && !lorieFrameScheduled) {
        lorieFrameScheduled = TRUE;
        AChoreographer_postFrameCallback64(lorieChoreographer, lorieChoreographerFrameCallback,
                                           lorieChoreographer);
    }
    pthread_mutex_unlock(&lorieFrameLock);
}

static void lorieRequestDesktopFrame(void) {
    if (conn_fd == -1 || !desktopRefreshEnabled())
        return;
    if (!__atomic_exchange_n(&desktopTicksLeft, 3, __ATOMIC_ACQ_REL))
        lorieScheduleFrame();
}

void lorieSetDesktopRefreshPaused(int paused) {
    __atomic_store_n(&desktopRefreshPaused, paused, __ATOMIC_RELEASE);
    if (!paused) {
        lorieRequestDesktopFrame();
        lorieScheduleFrame(); // a pause can leave ticks pending with the chain stopped
    }
}

void lorieSetChoreographer(AChoreographer* choreographer) {
    pthread_mutex_lock(&lorieFrameLock);
    lorieChoreographer = choreographer;
    pthread_mutex_unlock(&lorieFrameLock);
    lorieScheduleFrame();
}

void lorieActivityConnected(void) {
    pvfb->state->drawRequested = pvfb->state->cursor.updated = true;
    // Glamor publishes this buffer with a GPU blit and waits on its fence.
    // Only EXA's CPU-written root needs the renderer's CPU cache flush.
    pvfb->state->rendererRelock = pvfb->rendererRelock && !todGlamorAttivo();
    logBoth(INFO, "connected root: %s, renderer CPU relock %s",
            todGlamorAttivo() ? "glamor" : "EXA", pvfb->state->rendererRelock ? "on" : "off");
    lorieSendSharedServerState(pvfb->stateFd);
    lorieRegisterRoot();
    lorieRequestDesktopFrame();
    lorieScheduleFrame(); // reconnect even if the previous connection left ticks pending
}

static Bool TrueNoop() { return TRUE; }
static Bool FalseNoop() { return FALSE; }
static void VoidNoop() {}

void ddxGiveUp(unused enum ExitCode error) {
    log(ERROR, "Server stopped (%d)", error);
    CloseWellKnownConnections();
    UnlockServer();
    exit(error);
}

static void* ddxReadyThread(unused void* cookie) {
    if ((xstartup || xstartupArgv) && serverGeneration == 1) {
        pid_t pid = fork();

        if (!pid) {
            char DISPLAY[16] = "";
            sprintf(DISPLAY, ":%s", display);
            setenv("DISPLAY", DISPLAY, 1);

#define INHERIT_VAR(v) char *v = getenv("XSTARTUP_" #v); if (v && strlen(v)) setenv(#v, v, 1); unsetenv("XSTARTUP_" #v);
            INHERIT_VAR(CLASSPATH)
            INHERIT_VAR(LD_LIBRARY_PATH)
            INHERIT_VAR(LD_PRELOAD)
#undef INHERIT_VAR

            if (xstartupArgv) {
                execvp(xstartupArgv[0], xstartupArgv);
                dprintf(2, "Failed to start command `%s`: %s\n", xstartupArgv[0], strerror(errno));
                abort();
            }

            execlp(xstartup, xstartup, NULL);
            execlp("sh", "sh", "-c", xstartup, NULL);
            dprintf(2, "Failed to start command `sh -c \"%s\"`: %s\n", xstartup, strerror(errno));
            abort();
        } else {
            int status;
            do {
                pid_t w = waitpid(pid, &status, 0);
                if (w == -1) {
                    perror("waitpid");
                    GiveUp(SIGKILL);
                }

                if (WIFEXITED(status)) {
                    printf("%d exited, status=%d\n", w, WEXITSTATUS(status));
                } else if (WIFSIGNALED(status)) {
                    printf("%d killed by signal %d\n", w, WTERMSIG(status));
                } else if (WIFSTOPPED(status)) {
                    printf("%d stopped by signal %d\n", w, WSTOPSIG(status));
                } else if (WIFCONTINUED(status)) {
                    printf("%d continued\n", w);
                }
            } while (!WIFEXITED(status) && !WIFSIGNALED(status));
            GiveUp(SIGINT);
        }
    }

    return NULL;
}

Bool drawSquares(unused ClientPtr client, unused void *closure) {
    static const CARD32 colors[] = {0xFF0000, 0x00FF00, 0x0000FF};
    DrawablePtr root = &pScreenPtr->root->drawable;
    GCPtr gc = GetScratchGC(root->depth, pScreenPtr);
    int l = min(root->width, root->height) / 4;

    if (!gc)
        return FALSE;

    for (int i = 0; i < 3; i++) {
        ChangeGCVal foreground = { .val = colors[i] };
        xRectangle rect = { (root->width - l) / 2 + (i - 1) * (l / 3), (root->height - l) / 2 + (i - 1) * (l / 3), l, l };

        ChangeGC(NullClient, gc, GCForeground, &foreground);
        ValidateGC(root, gc);
        gc->ops->PolyFillRect(root, gc, 1, &rect);
    }

    FreeScratchGC(gc);
    return FALSE;
}

void ddxReady(void) {
    CursorVisible = TRUE;
    pScreenPtr->DisplayCursor(lorieMouse, pScreenPtr, rootCursor);
    if (NoListenAll)
        return;
    if (!xstartupArgv) {
        if (xstartup && !strlen(xstartup)) // allow overriding $TERMUX_X11_XSTARTUP with empty xstartup arg
            return;
        if (!xstartup || !strlen(xstartup))
            xstartup = getenv("TERMUX_X11_XSTARTUP");
        if (!xstartup || !strlen(xstartup))
            return;
    }

    pthread_t t;
    pthread_create(&t, NULL, ddxReadyThread, NULL);
}

// The app sends the server's stderr to a file (XdesxRuntime), so a FatalError reaches logcat only from here - and a
// crash's "Caught signal N" comes through here too (OsSigHandler's FatalError).
void OsVendorFatalError(const char *f, va_list args) {
    __android_log_vprint(ANDROID_LOG_ERROR, "LorieNative", f, args);
}

#if defined(DDXBEFORERESET)
void ddxBeforeReset(void) {}
#endif

#if INPUTTHREAD
/** This function is called in Xserver/os/inputthread.c when starting
    the input thread. */
void ddxInputThreadInit(void) {}
#endif

void ddxUseMsg(void) {
    ErrorF("-xstartup \"command\"\n");
    ErrorF("-- command args...     start `command` after server startup\n");
    ErrorF("-legacy-drawing        use legacy drawing, without using AHardwareBuffers\n");
    ErrorF("-force-bgra            force flipping colours (RGBA->BGRA)\n");
    ErrorF("-disable-dri3          disabling DRI3 support (to let lavapipe work)\n");
    ErrorF("-check-drawing         run server only able to draw some test image (for testing if rendering root window works or not),\n");
    ErrorF("-disable-gpu-present   disable offloading Present copies to the GPU, always use the CPU path\n");
    ErrorF("-tag tag               open this display in a separate Android window identified by tag\n");
}

int ddxProcessArgument(unused int argc, unused char *argv[], unused int i) {
    if (strcmp(argv[i], "-xstartup") == 0) {  /* -xstartup "command" */
        CHECK_FOR_REQUIRED_ARGUMENTS(1);
        if (xstartupArgv) {
            UseMsg();
            FatalError("-xstartup and -- are mutually exclusive\n");
        }
        xstartup = argv[++i];
        return 2;
    }

    if (strcmp(argv[i], "--") == 0) {  /* -- command args...: everything after goes verbatim into xstartupArgv */
        CHECK_FOR_REQUIRED_ARGUMENTS(1);
        if (xstartup) {
            UseMsg();
            FatalError("-xstartup and -- are mutually exclusive\n");
        }
        int n = argc - i - 1;
        xstartupArgv = calloc(n + 1, sizeof(char*)); /* argv passed to us isn't guaranteed NULL-terminated past argc */
        memcpy(xstartupArgv, &argv[i + 1], n * sizeof(char*));
        return argc - i;
    }

    if (strcmp(argv[i], "-legacy-drawing") == 0) {
        pvfb->root.legacyDrawing = TRUE;
        return 1;
    }

    if (strcmp(argv[i], "-force-bgra") == 0)
        return 1;

    if (strcmp(argv[i], "-disable-dri3") == 0) {
        pvfb->dri3 = FALSE;
        return 1;
    }

    if (strcmp(argv[i], "-check-drawing") == 0) {
        NoListenAll = TRUE;
        QueueWorkProc(drawSquares, NULL, NULL);
        return 1;
    }

    if (strcmp(argv[i], "-disable-gpu-present") == 0) {
        pvfb->gpuPresentDisabled = TRUE;
        return 1;
    }

    if (strcmp(argv[i], "-tag") == 0) {  /* -tag tag */
        CHECK_FOR_REQUIRED_ARGUMENTS(1);
        documentTag = argv[++i];
        return 2;
    }

    return 0;
}

static RRModePtr lorieCvt(int width, int height, int framerate) {
    struct libxcvt_mode_info *info;
    char name[128];
    xRRModeInfo modeinfo = {0};
    RRModePtr mode;

    info = libxcvt_gen_mode_info(width, height, framerate, 0, 0);

    snprintf(name, sizeof name, "%dx%d", info->hdisplay, info->vdisplay);
    modeinfo.nameLength = strlen(name);
    modeinfo.width      = info->hdisplay;
    modeinfo.height     = info->vdisplay;
    modeinfo.dotClock   = info->dot_clock * 1000.0;
    modeinfo.hSyncStart = info->hsync_start;
    modeinfo.hSyncEnd   = info->hsync_end;
    modeinfo.hTotal     = info->htotal;
    modeinfo.vSyncStart = info->vsync_start;
    modeinfo.vSyncEnd   = info->vsync_end;
    modeinfo.vTotal     = info->vtotal;
    modeinfo.modeFlags  = info->mode_flags;

    mode = RRModeGet(&modeinfo, name);
    free(info);
    return mode;
}

static Bool lorieCursorFromMouse(DeviceIntPtr pDev) {
    return !pDev || GetMaster(pDev, MASTER_POINTER) == inputInfo.pointer;
}

/* Another pointer stands in for this one, a browser's: its cursor would only trail behind that. */
static Bool lorieCursorHidden = FALSE;

void lorieSetCursorHidden(Bool hidden) {
    lorieCursorHidden = hidden;
    lorieSetCursorVisible(!hidden);
}

void lorieSetCursorVisible(Bool visible) {
    Bool now = visible && !lorieCursorHidden;

    // Called for every touch and mouse event: only an actual visibility change needs a redraw,
    // otherwise a finger resting on the screen keeps the renderer drawing every vsync.
    if (__atomic_load_n(&pvfb->state->cursor.visible, __ATOMIC_RELAXED) == now)
        return;

    __atomic_store_n(&pvfb->state->cursor.visible, now, __ATOMIC_RELAXED);
    lorieMarkCursor(&pvfb->state->cursor.moved);
    lorieRequestDesktopFrame();
    pthread_cond_signal(rendererCond);
}

static void loriePositionCursor(int x, int y, Bool newShape) {
    if (lorieStorePosition(&pvfb->state->cursor.x, &pvfb->state->cursor.y, x, y))
        lorieMarkCursor(&pvfb->state->cursor.moved);
    else if (!newShape)
        return;
    lorieRequestDesktopFrame();
    // No need to explicitly lock the mutex, it will cause waiting for rendering to be finished.
    // We are simply signaling the renderer in the case if it sleeps.
    pthread_cond_signal(rendererCond);
}

static void lorieMoveCursor(DeviceIntPtr pDev, unused ScreenPtr pScr, int x, int y) {
    if (lorieCursorFromMouse(pDev))
        loriePositionCursor(x, y, FALSE);
}

static void lorieConvertCursor(CursorPtr pCurs, uint32_t *data) {
    CursorBitsPtr bits = pCurs->bits;
    if (bits->argb) {
        for (int i = 0; i < bits->width * bits->height; i++) {
            /* Convert bgra to rgba */
            CARD32 p = bits->argb[i];
            data[i] = (p & 0xFF000000) | ((p & 0x00FF0000) >> 16) | (p & 0x0000FF00) | ((p & 0x000000FF) << 16);
        }
    } else {
        uint32_t d, fg, bg, *p;
        int x, y, stride, i, bit;

        p = data;
        fg = ((pCurs->foreBlue & 0xff00) << 8) | (pCurs->foreGreen & 0xff00) | (pCurs->foreRed >> 8);
        bg = ((pCurs->backBlue & 0xff00) << 8) | (pCurs->backGreen & 0xff00) | (pCurs->backRed >> 8);
        stride = BitmapBytePad(bits->width);
        for (y = 0; y < bits->height; y++)
            for (x = 0; x < bits->width; x++) {
                i = y * stride + x / 8;
                bit = 1 << (x & 7);
                d = (bits->source[i] & bit) ? fg : bg;
                d = (bits->mask[i] & bit) ? d | 0xff000000 : 0x00000000;
                *p++ = d;
            }
    }
}

static void lorieSetCursor(DeviceIntPtr pDev, unused ScreenPtr pScr, CursorPtr pCurs, int x0, int y0) {
    CursorBitsPtr bits = pCurs ? pCurs->bits : NULL;
    if (!lorieCursorFromMouse(pDev))
        return;

    if (pCurs && (pCurs->bits->width >= 512 || pCurs->bits->height >= 512)) {
        // We do not have enough memory allocated for such a big cursor, let's display default "X" cursor.
        // Its size and hot spot too: the big one's would have the renderer read past the 512x512 pixels
        pCurs = rootCursor;
        bits = pCurs ? pCurs->bits : NULL;
    }
    if (bits && (bits->width > 512 || bits->height > 512))
        bits = NULL;

    lorie_mutex_lock(&pvfb->state->cursor.lock, &pvfb->state->cursor.lockingPid, conn_fd);
    if (pCurs && bits) {
        pvfb->state->cursor.xhot = bits->xhot;
        pvfb->state->cursor.yhot = bits->yhot;
        pvfb->state->cursor.width = bits->width;
        pvfb->state->cursor.height = bits->height;
        lorieConvertCursor(pCurs, pvfb->state->cursor.bits);
    } else {
        pvfb->state->cursor.xhot = pvfb->state->cursor.yhot = 0;
        pvfb->state->cursor.width = pvfb->state->cursor.height = 0;
    }
    pvfb->state->cursor.updated = true;
    lorie_mutex_unlock(&pvfb->state->cursor.lock, &pvfb->state->cursor.lockingPid);

    loriePositionCursor(x0, y0, TRUE);
}

static miPointerSpriteFuncRec loriePointerSpriteFuncs = {
    .RealizeCursor = TrueNoop,
    .UnrealizeCursor = TrueNoop,
    .SetCursor = lorieSetCursor,
    .MoveCursor = lorieMoveCursor,
    .DeviceCursorInitialize = TrueNoop,
    .DeviceCursorCleanup = VoidNoop
};

static miPointerScreenFuncRec loriePointerCursorFuncs = {
    .CursorOffScreen = FalseNoop,
    .CrossScreen = VoidNoop,
    .WarpCursor = miPointerWarpCursor
};

static void loriePerformVblanks(void);

static void lorieRequestLockTake(void) {
    if (pvfb->requestLockHeld)
        return;
    lorie_mutex_lock(&pvfb->state->lock, &pvfb->state->lockingPid, conn_fd);
    pvfb->requestLockHeld = TRUE;
}

static void lorieRequestLockRelease(void) {
    if (!pvfb->requestLockHeld)
        return;
    pvfb->requestLockHeld = FALSE;
    lorie_mutex_unlock(&pvfb->state->lock, &pvfb->state->lockingPid);

    if (!pvfb->state->rendererWaiting)
        return;

    struct timespec deadline;
    clock_gettime(CLOCK_MONOTONIC, &deadline);
    deadline.tv_nsec += 100000000L;
    if (deadline.tv_nsec >= 1000000000L) {
        deadline.tv_sec++;
        deadline.tv_nsec -= 1000000000L;
    }

    for (uint32_t v; (v = __atomic_load_n(&pvfb->state->rendererWaiting, __ATOMIC_ACQUIRE)) && lorieConnectionAlive(conn_fd); )
        if (syscall(SYS_futex, &pvfb->state->rendererWaiting, FUTEX_WAIT_BITSET, v, &deadline, NULL, FUTEX_BITSET_MATCH_ANY) == -1 && errno == ETIMEDOUT)
            break;

    pvfb->state->rendererWaiting = FALSE;
}

void ddxRequestDone(void) {
    if (!pvfb || !pvfb->state)
        return;

    lorieRequestLockRelease();
}

// tod: the vetrina glamor has finished writing becomes the one the app shows. The lock is held only to switch
// rootWindowTextureID: the renderer reads it under the lock, so after this it never samples the other vetrina,
// which the next publish writes. FALSE while the GPU is not done, or the renderer holds the lock for its draw.
static OsTimerPtr lorieShowTimer;
static int lorieShowFd = -1;

static void lorieUnwatchFence(void) {
    if (lorieShowFd < 0)
        return;
    RemoveNotifyFd(lorieShowFd);
    close(lorieShowFd);
    lorieShowFd = -1;
}

static Bool lorieShowRoot(void) {
    PixmapPtr root = pScreenPtr ? pScreenPtr->devPrivate : NULL;
    LorieBuffer *shown = todGlamorPronta(root);

    if (!shown)
        return !todGlamorInVolo(root);
    // The lock is not robust (no EOWNERDEAD in bionic): like lorie_mutex_lock, a lock held by someone else while the
    // renderer's connection is gone means it died holding it, and lorie_mutex_lock reinitialises it (after 33 ms).
    // Otherwise the renderer is drawing: look again 1 ms later.
    if (pthread_mutex_trylock(&pvfb->state->lock)) {
        if (pvfb->state->lockingPid == getpid() || lorieConnectionAlive(conn_fd))
            return FALSE;
        lorie_mutex_lock(&pvfb->state->lock, &pvfb->state->lockingPid, conn_fd);
    } else
        pvfb->state->lockingPid = getpid();
    pvfb->state->rootWindowTextureID = LorieBuffer_description(shown)->id;
    pvfb->state->drawRequested = TRUE;
    lorie_mutex_unlock(&pvfb->state->lock, &pvfb->state->lockingPid);
    todGlamorMostrata(root);
    // A refresh may have completed the handoff before the fd callback.
    if (lorieShowFd >= 0) {
        lorieUnwatchFence();
        TimerCancel(lorieShowTimer);
    }
    if (pvfb->frameHeld) {
        pvfb->frameHeld = FALSE;
        lorieGrantFrame(&pvfb->state->waitForNextFrame);
    }
    pthread_cond_signal(rendererCond);
    return TRUE;
}

static CARD32 lorieShowRootTimer(__unused OsTimerPtr timer, __unused CARD32 time, __unused void *arg) {
    lorieUnwatchFence();
    return lorieShowRoot() ? 0 : 1;
}

static void lorieFenceReady(int fd, unused int ready, unused void *arg) {
    if (fd != lorieShowFd)
        return;
    lorieUnwatchFence();
    // The fd is only a wakeup. Check the EGL sync even on an error notification.
    if (lorieShowRoot())
        TimerCancel(lorieShowTimer);
    else
        lorieShowTimer = TimerSet(lorieShowTimer, 0, 1, lorieShowRootTimer, NULL);
}

static void lorieAwaitRoot(PixmapPtr root) {
    if (lorieShowRoot())
        return;
    int fd = todGlamorDupFence(root);
    if (fd >= 0) {
        if (SetNotifyFd(fd, lorieFenceReady, X_NOTIFY_READ, NULL))
            lorieShowFd = fd;
        else
            close(fd);
    }
    // If the driver misses a notification, resume the original 1 ms checks
    // within 4 ms. Lock contention and non-exportable fences always use 1 ms.
    lorieShowTimer = TimerSet(lorieShowTimer, 0, lorieShowFd >= 0 ? 4 : 1, lorieShowRootTimer, NULL);
}

// tod: the root's damage into the vetrina the app does not show, without waiting for the GPU. With one vetrina
// (TERMUX_X11_GLAMOR_VETRINE=1) it is the shown one: written under the lock, waiting, as before.
// FALSE while the last publish is not shown yet: the damage stays for the next one.
static Bool loriePublishRoot(void) {
    PixmapPtr root = pScreenPtr->devPrivate;
    Bool one = todGlamorUnaVetrina(root), queued;

    if (one)
        lorie_mutex_lock(&pvfb->state->lock, &pvfb->state->lockingPid, conn_fd);
    queued = todGlamorPubblica(root, DamageRegion(pvfb->damage));
    if (one)
        lorie_mutex_unlock(&pvfb->state->lock, &pvfb->state->lockingPid);
    if (!queued)
        return FALSE;
    DamageEmpty(pvfb->damage);
    // A cursor move would have the renderer spend this refresh on the old vetrina, and the new one would wait for the
    // next refresh. The X server takes the permit back until the new one is shown (as the lock held the renderer back
    // while the old publish waited for the GPU); the next tick grants it again in any case.
    if (lorieClaimFrame(&pvfb->state->waitForNextFrame))
        pvfb->frameHeld = TRUE;
    lorieAwaitRoot(root);
    return TRUE;
}

static void lorieBlockHandler(__unused void *data, __unused void *timeout) {
    ddxRequestDone();

    if (pvfb->damage && pvfb->state->surfaceAvailable &&
        RegionNotEmpty(DamageRegion(pvfb->damage)))
        lorieRequestDesktopFrame();

    // A redirected window's Present can run during vblank, with composition
    // reaching the root later in the same refresh. Publish after dispatch,
    // once the root actually has damage, while this refresh is still usable.
    if (!desktopRefreshEnabled() || !pvfb->awaitRootDamage || !RegionNotEmpty(DamageRegion(pvfb->damage)))
        return;
    if (!lorieConnectionAlive(conn_fd) || !pvfb->state->surfaceAvailable ||
        !lorieFrameAvailable(&pvfb->state->waitForNextFrame)) {
        pvfb->awaitRootDamage = FALSE;
        return;
    }
    // tod: while the last publish is not shown this is tried again on later wakes (lorieShowTimer brings them)
    if (loriePublishRoot())
        pvfb->awaitRootDamage = FALSE;
}

// Present's media stream counter continues to describe elapsed refreshes even
// while there are no callbacks. Keep the existing per-tick pacing while active,
// with the timestamp moved on the same grid as the counter: the pair stays a pair.
static uint64_t syncIdleMsc(uint64_t now) {
    if (!__atomic_load_n(&frameClockIdle, __ATOMIC_ACQUIRE) ||
        !pvfb->msc_ust || !pvfb->vblank_interval || now <= pvfb->msc_ust)
        return 0;
    uint64_t elapsed = (now - pvfb->msc_ust) / pvfb->vblank_interval;
    if (!elapsed)
        return 0;
    pvfb->current_msc += elapsed;
    pvfb->msc_ust += elapsed * pvfb->vblank_interval;
    return elapsed;
}

static Bool lorieRedraw(__unused ClientPtr pClient, __unused void *closure) {
    int status, nonEmpty;
    LoriePixmapPriv* priv;
    PixmapPtr root = pScreenPtr && pScreenPtr->root ? pScreenPtr->GetWindowPixmap(pScreenPtr->root) : NULL;

    pvfb->awaitRootDamage = FALSE;
    lorieRequestLockRelease();
    // Present's clock: the ticks this redraw stands for, each stamped with the vsync it was taken at -- not
    // with the moment this work proc finally ran, which is what Present would otherwise time its whole
    // timebase from. One redraw after a stall counts every tick queued behind it.
    uint64_t now = GetTimeInMicros();
    uint64_t ust;
    unsigned ticks = lorieTickTake(&tickHandoff, now, &ust);
    syncIdleMsc(now);
    pvfb->current_msc += ticks;
    pvfb->msc_ust = ust;
    __atomic_store_n(&frameClockIdle, 0, __ATOMIC_RELEASE);
    loriePerformVblanks();

    lorieGrantFrame(&pvfb->state->waitForNextFrame);
    pvfb->frameHeld = FALSE;

    // Keep Present client fences moving without publishing an invisible root.
    if (!desktopRefreshEnabled()) return TRUE;

    // tod: prova sul server senza app (:5): la copia nella vetrina a ogni fotogramma come sul desktop vero
    if (todGlamorAttivo() && getenv("TOD_PUBBLICA_SEMPRE")) {
        lorieShowRoot();
        if (RegionNotEmpty(DamageRegion(pvfb->damage)))
            loriePublishRoot();
        return TRUE;
    }

    if (!lorieConnectionAlive(conn_fd) || !pvfb->state->surfaceAvailable)
        return TRUE;

    nonEmpty = RegionNotEmpty(DamageRegion(pvfb->damage));

    if (todGlamorAttivo()) {
        // tod: con glamor l'app legge una vetrina della radice, aggiornata qui una volta per fotogramma al più.
        // rootWindowTextureID changes only in lorieShowRoot, under the lock. A publish still in flight, or damage
        // arriving later in this refresh, is published from lorieBlockHandler.
        lorieShowRoot();
        if (!nonEmpty || !loriePublishRoot())
            pvfb->awaitRootDamage = TRUE;
        if (pvfb->state->drawRequested || lorieCursorPending(&pvfb->state->cursor.moved) || pvfb->state->cursor.updated)
            pthread_cond_signal(rendererCond);
        return TRUE;
    }

    priv = root ? exaGetPixmapDriverPrivate(root) : NULL;

    if (!priv)
        // Impossible situation, but let's skip this step
        return TRUE;

    if (nonEmpty && priv->buffer) {
        // We should unlock and lock buffer in order to update texture content on some devices
        // In most cases AHardwareBuffer uses DMA memory which is shared between CPU and GPU
        // and this is not needed. But according to docs we should do it for any case.
        // Also according to AHardwareBuffer docs simultaneous reading in rendering thread and
        // locking for writing in other thread is fine. Performing it on renderer side where possible.
        if (!pvfb->rendererRelock && priv->locked) {
            LorieBuffer_unlock(priv->buffer);
            status = LorieBuffer_lock(priv->buffer, &priv->locked);
            if (status)
                FatalError("Failed to lock the surface: %d\n", status);
        }

        DamageEmpty(pvfb->damage);
        pvfb->state->drawRequested = TRUE;
    }

    if (pvfb->state->drawRequested || lorieCursorPending(&pvfb->state->cursor.moved) || pvfb->state->cursor.updated) {
        pvfb->state->rootWindowTextureID = LorieBuffer_description(priv->buffer)->id;

        // Sending signal about pending root window changes to renderer thread.
        // We do not explicitly lock the pvfb->state->lock here because we do not want to wait
        // for all drawing operations to be finished.
        // Renderer thread will check the `drawRequested` flag right before going to sleep.
        pthread_cond_signal(rendererCond);
    }

    return TRUE;
}

static uint64_t gpuCopyAttempts = 0, gpuCopyOffloads = 0;
static uint64_t gpuCopyFallbackRects = 0, gpuCopyFallbackQueueFull = 0, gpuCopyFallbackOther = 0;
// CPU accesses to imported dma-bufs and how long starting them took (waiting for the client's GPU), see loriePrepareAccess.
// Logged every 5 seconds only with TERMUX_X11_DEBUG, long waits are reported by lorieDmaBufSyncWaited.
static uint64_t dmaBufSyncs = 0, dmaBufSyncWaits = 0, dmaBufSyncMaxWaitUs = 0;

// A CPU access that waited 50 ms for the client's GPU, or gave up waiting (the frame may be
// copied half rendered): worth a line without debugging on, but at most one every 10 seconds.
static void lorieDmaBufSyncWaited(CARD64 waitedUs, Bool timedOut) {
    static CARD64 lastWarnUs = 0;
    static uint32_t suppressed = 0;
    CARD64 now;

    if (!timedOut && waitedUs < 50000)
        return;
    now = GetTimeInMicros();
    if (lastWarnUs && now - lastWarnUs < 10000000) {
        suppressed++;
        return;
    }
    logBoth(WARN, "DRI3: a CPU access to a client dma-buf %s %llu ms for the client's GPU%s (%u more since the last warning, %u timeouts in total)",
            timedOut ? "gave up after waiting" : "waited", (unsigned long long) (waitedUs / 1000),
            timedOut ? ", copied it unsynced" : "", suppressed, LorieBuffer_dmaBufSyncTimeouts());
    lastWarnUs = now;
    suppressed = 0;
}

// tod: misura del tempo speso per tipo di richiesta X (TERMUX_X11_MISURA=1), scritta ogni 5 s nel registro
#include "extnsionst.h"
static int (*todOrig[256])(ClientPtr);
static uint64_t todNs[256][64];
static uint32_t todCnt[256][64];
static uint64_t todTot, todInizioThread, todInizioMuro;
static uint64_t todBlocco, todRisveglio;
static ScreenBlockHandlerProcPtr todBlockOrig;
static ScreenWakeupHandlerProcPtr todWakeupOrig;
static uint64_t todOra(clockid_t c);

static void todBlockMisurato(ScreenPtr s, void *timeout) {
    uint64_t a = todOra(CLOCK_THREAD_CPUTIME_ID);
    s->BlockHandler = todBlockOrig;
    s->BlockHandler(s, timeout);
    todBlockOrig = s->BlockHandler;
    s->BlockHandler = todBlockMisurato;
    todBlocco += todOra(CLOCK_THREAD_CPUTIME_ID) - a;
}

static void todWakeupMisurato(ScreenPtr s, int result) {
    uint64_t a = todOra(CLOCK_THREAD_CPUTIME_ID);
    s->WakeupHandler = todWakeupOrig;
    s->WakeupHandler(s, result);
    todWakeupOrig = s->WakeupHandler;
    s->WakeupHandler = todWakeupMisurato;
    todRisveglio += todOra(CLOCK_THREAD_CPUTIME_ID) - a;
}

static uint64_t todOra(clockid_t c) {
    struct timespec t;
    clock_gettime(c, &t);
    return (uint64_t) t.tv_sec * 1000000000ull + t.tv_nsec;
}

static int todMisurata(ClientPtr client) {
    int maj = client->majorOp, min = maj >= EXTENSION_BASE ? client->minorOp & 63 : 0, r;
    uint64_t a = todOra(CLOCK_THREAD_CPUTIME_ID), d;
    r = todOrig[maj](client);
    d = todOra(CLOCK_THREAD_CPUTIME_ID) - a;
    todNs[maj][min] += d;
    todCnt[maj][min]++;
    todTot += d;
    return r;
}

static void todMisuraTick(void) {
    static int attiva = -1;
    if (attiva < 0) {
        const char *e = getenv("TERMUX_X11_MISURA");
        attiva = e && !strcmp(e, "1");
        if (attiva) {
            for (int i = 1; i < 256; i++)
                if (ProcVector[i] && ProcVector[i] != todMisurata) {
                    todOrig[i] = ProcVector[i];
                    ProcVector[i] = todMisurata;
                }
            todBlockOrig = pScreenPtr->BlockHandler;
            pScreenPtr->BlockHandler = todBlockMisurato;
            todWakeupOrig = pScreenPtr->WakeupHandler;
            pScreenPtr->WakeupHandler = todWakeupMisurato;
            todInizioThread = todOra(CLOCK_THREAD_CPUTIME_ID);
            todInizioMuro = todOra(CLOCK_MONOTONIC);
            log(INFO, "tod-misura: attiva");
        }
        return;
    }
    if (!attiva)
        return;
    uint64_t thr = todOra(CLOCK_THREAD_CPUTIME_ID) - todInizioThread, muro = todOra(CLOCK_MONOTONIC) - todInizioMuro;
    log(INFO, "tod-misura: filo del server %.0f%% di un core, richieste X %.0f%%, prima dell'attesa %.0f%%, al risveglio %.0f%%, resto %.0f%%",
        100.0 * thr / muro, 100.0 * todTot / muro, 100.0 * todBlocco / muro, 100.0 * todRisveglio / muro,
        100.0 * (thr > todTot + todBlocco + todRisveglio ? thr - todTot - todBlocco - todRisveglio : 0) / muro);
    todBlocco = todRisveglio = 0;
    for (int n = 0; n < 8; n++) {   // le 8 voci più costose
        int bi = -1, bj = 0;
        for (int i = 0; i < 256; i++)
            for (int j = 0; j < 64; j++)
                if (todNs[i][j] && (bi < 0 || todNs[i][j] > todNs[bi][bj]))
                    bi = i, bj = j;
        if (bi < 0)
            break;
        ExtensionEntry *ext = bi >= EXTENSION_BASE ? GetExtensionEntry(bi) : NULL;
        log(INFO, "tod-misura:   %s %d/%d: %.1f%% di un core, %u volte, %.0f us l'una",
            ext ? ext->name : "core", bi, bj, 100.0 * todNs[bi][bj] / muro, todCnt[bi][bj],
            todNs[bi][bj] / 1000.0 / todCnt[bi][bj]);
        todNs[bi][bj] = 0;   // già scritta: fuori dalla prossima ricerca
    }
    if (todGlamorAttivo())
        todGlamorMisura(muro);
    memset(todNs, 0, sizeof(todNs));
    memset(todCnt, 0, sizeof(todCnt));
    todTot = 0;
    todInizioThread = todOra(CLOCK_THREAD_CPUTIME_ID);
    todInizioMuro = todOra(CLOCK_MONOTONIC);
}

static CARD32 lorieFramecounter(unused OsTimerPtr timer, unused CARD32 time, unused void *arg) {
    todMisuraTick();
    if (dmaBufSyncs && lorieServerDebugEnabled)
        log(INFO, "dma-buf sync: %llu CPU accesses to client buffers in 5.0 seconds, %llu took 1 ms or more (longest %llu us)",
            (unsigned long long) dmaBufSyncs, (unsigned long long) dmaBufSyncWaits, (unsigned long long) dmaBufSyncMaxWaitUs);
    dmaBufSyncs = dmaBufSyncWaits = dmaBufSyncMaxWaitUs = 0;

    // The frame clock as the ticks saw it: what Chrome's rAF clock is made of. A tick interval longer than the
    // screen's own interval is a tick the looper did not deliver a callback for, so these two lines say whether
    // a low frame rate is the panel, the callback chain or the rate the X screen paces at.
    unsigned callbacks = __atomic_exchange_n(&clockCallbacks, 0, __ATOMIC_ACQ_REL);
    unsigned ticks = __atomic_exchange_n(&clockTicks, 0, __ATOMIC_ACQ_REL);
    uint64_t callbackSum = __atomic_exchange_n(&clockCallbackSum, 0, __ATOMIC_ACQ_REL);
    uint64_t callbackMin = __atomic_exchange_n(&clockCallbackMin, ~0ull, __ATOMIC_ACQ_REL);
    uint64_t callbackMax = __atomic_exchange_n(&clockCallbackMax, 0, __ATOMIC_ACQ_REL);
    uint64_t tickSum = __atomic_exchange_n(&clockTickSum, 0, __ATOMIC_ACQ_REL);
    uint64_t tickMin = __atomic_exchange_n(&clockTickMin, ~0ull, __ATOMIC_ACQ_REL);
    uint64_t tickMax = __atomic_exchange_n(&clockTickMax, 0, __ATOMIC_ACQ_REL);
    if (callbacks) {
        unsigned callbackGaps = __atomic_exchange_n(&clockCallbackGaps, 0, __ATOMIC_ACQ_REL);
        unsigned tickGaps = __atomic_exchange_n(&clockTickGaps, 0, __ATOMIC_ACQ_REL);
        log(INFO, "frame clock: %u callbacks in 5.0 seconds, %llu/%llu/%llu us apart (mean/min/max), and "
                  "%u ticks, %llu/%llu/%llu us apart, on a %u Hz screen",
            callbacks,
            (unsigned long long) (callbackGaps ? callbackSum / callbackGaps : 0),
            (unsigned long long) (callbackGaps ? callbackMin : 0),
            (unsigned long long) (callbackGaps ? callbackMax : 0),
            ticks,
            (unsigned long long) (tickGaps ? tickSum / tickGaps : 0),
            (unsigned long long) (tickGaps ? tickMin : 0),
            (unsigned long long) (tickGaps ? tickMax : 0),
            (unsigned) pvfb->root.framerate);
    }

    if (pvfb->state->renderedFrames || gpuCopyAttempts)
        log(INFO, gpuCopyAttempts ? "%d frames in 5.0 seconds = %.1f FPS, %llu/%llu present copies offloaded to GPU (CPU fallback: %llu too many rects, %llu queue full, %llu other)"
                                   : "%d frames in 5.0 seconds = %.1f FPS",
            pvfb->state->renderedFrames, ((float) pvfb->state->renderedFrames) / 5,
            (unsigned long long) gpuCopyOffloads, (unsigned long long) gpuCopyAttempts,
            (unsigned long long) gpuCopyFallbackRects, (unsigned long long) gpuCopyFallbackQueueFull,
            (unsigned long long) gpuCopyFallbackOther);
    pvfb->state->renderedFrames = 0;
    gpuCopyAttempts = gpuCopyOffloads = 0;
    gpuCopyFallbackRects = gpuCopyFallbackQueueFull = gpuCopyFallbackOther = 0;
    return 5000;
}

static CARD32 lorieHeartbeat(unused OsTimerPtr timer, unused CARD32 time, unused void *arg) {
    lorieSendHeartbeat();
    return 1000;
}

static Bool lorieCreateScreenResources(ScreenPtr pScreen) {
    pScreen->devPrivate = todGlamorAttivo()   // tod: con glamor la radice è un AHardwareBuffer in cui disegna la GPU
        ? todGlamorCreaRadice(pScreen, pScreen->width, pScreen->height, pScreen->rootDepth)
        : pScreen->CreatePixmap(pScreen, pScreen->width, pScreen->height, pScreen->rootDepth, CREATE_PIXMAP_USAGE_LORIEBUFFER_BACKED);
    if (!pScreen->devPrivate) {
        // False, not FatalError: dix says "failed to create screen resources", todGlamorCreaRadice already said why.
        return FALSE;
    }

    pvfb->damage = DamageCreate(NULL, NULL, DamageReportNone, TRUE, pScreen, NULL);
    if (!pvfb->damage)
        FatalError("Couldn't setup damage\n");

    DamageRegister(&(*pScreen->GetScreenPixmap)(pScreen)->drawable, pvfb->damage);
    pvfb->fpsTimer = TimerSet(NULL, 0, 5000, lorieFramecounter, pScreen);
    TimerSet(NULL, 0, 1000, lorieHeartbeat, NULL);
    RegisterBlockAndWakeupHandlers(lorieBlockHandler, (ServerWakeupHandlerProcPtr) NoopDDA, NULL);

    lorieRegisterRoot();

    return TRUE;
}

static Bool lorieCloseScreen(ScreenPtr pScreen) {
    struct vblank *vblank, *tmp;

    pvfb->awaitRootDamage = FALSE;
    pScreenPtr = NULL;
    // The pending vblanks belong to this generation: without clearing them the count that keeps
    // the vsync chain alive would never come back to zero.
    xorg_list_for_each_entry_safe(vblank, tmp, &pvfb->vblank_queue, link) {
        xorg_list_del(&vblank->link);
        free(vblank);
    }
    __atomic_store_n(&pvfb->vblank_pending, 0, __ATOMIC_RELEASE);
    lorieUnwatchFence();
    TimerFree(lorieShowTimer);   // tod: a pending show belongs to this generation's root
    lorieShowTimer = NULL;

    if (todGlamorAttivo()) {
        // tod: con glamor la radice la distrugge la chiusura stessa (glamor rimette prima i suoi DestroyPixmap;
        // distruggerla qui passava per quello di MIT-SHM, già liberato). Il suo AHardwareBuffer si libera dopo.
        void *radice = todGlamorStaccaRadice(pScreen->devPrivate);
        Bool r;
        pScreen->CloseScreen = pvfb->CloseScreen;
        r = pScreen->CloseScreen(pScreen);
        todGlamorLiberaRadice(radice);
        return r;
    }
    pScreen->DestroyPixmap(pScreen->devPrivate);
    pScreen->devPrivate = NULL;
    pScreen->CloseScreen = pvfb->CloseScreen;
    return pScreen->CloseScreen(pScreen);
}

void lorieSetWindowPixmap(WindowPtr pWindow, PixmapPtr newPixmap) {
    bool isRoot = pWindow == pScreenPtr->root;
    PixmapPtr oldPixmap = isRoot ? pScreenPtr->GetWindowPixmap(pWindow) : NULL;
    LoriePixmapPriv *old, *new;
    if (isRoot) {
        old = LORIE_PIXMAP_PRIV_FROM_PIXMAP(oldPixmap);
        new = LORIE_PIXMAP_PRIV_FROM_PIXMAP(newPixmap);
        if (old && old->buffer && old->locked) {
            LorieBuffer_unlock(old->buffer);
            old->locked = NULL;
            old->wasLocked = false;
        }
        if (new && new->buffer && !new->locked) {
            LorieBuffer_lock(new->buffer, &new->locked);
            new->wasLocked = false;
        }
    }

    pScreenPtr->SetWindowPixmap = pvfb->SetWindowPixmap;
    (*pScreenPtr->SetWindowPixmap) (pWindow, newPixmap);
    pvfb->SetWindowPixmap = pScreenPtr->SetWindowPixmap;
    pScreenPtr->SetWindowPixmap = lorieSetWindowPixmap;
}

static int lorieSetPixmapVisitWindow(WindowPtr window, void *data) {
    ScreenPtr screen = window->drawable.pScreen;

    if (screen->GetWindowPixmap(window) == data) {
        screen->SetWindowPixmap(window, screen->GetScreenPixmap(screen));
        return WT_WALKCHILDREN;
    }

    return WT_DONTWALKCHILDREN;
}

// The monitor's physical size is the screen's: rrmonitor.c reads it off the output at every query, so the DPI xdpyinfo
// reports is the one a toolkit reads back off the monitor (the XSETTINGS in panel-dpi.h is the other half).
static void lorieSyncOutputSize(ScreenPtr pScreen) {
    RROutputPtr output = RRFirstOutput(pScreen);

    if (output)
        RROutputSetPhysicalSize(output, pScreen->mmWidth, pScreen->mmHeight);
}

static Bool lorieRRScreenSetSize(ScreenPtr pScreen, CARD16 width, CARD16 height, unused CARD32 mmWidth, unused CARD32 mmHeight) {
    PixmapPtr oldPixmap, newPixmap;
    BoxRec box = { 0, 0, width, height };

    pvfb->awaitRootDamage = FALSE;
    // Drain all pending vblanks.
    loriePerformVblanks();

    // Restore root window pixmap.
    present_restore_screen_pixmap(pScreenPtr);

    SetRootClip(pScreen, ROOT_CLIP_NONE);

    // The new root before the screen is resized: a size that glamor or the vetrine can not have (memory, not the
    // texture's limit - RandR's range already stops above that) is FALSE here, which the protocol turns into BadMatch
    // for the client that asked (xrandr --fb), and the screen stays as it was. It used to be a FatalError, and that
    // took every client of this display down with it: they all live in the app's own process.
    newPixmap = todGlamorAttivo()   // tod
        ? todGlamorCreaRadice(pScreen, width, height, pScreen->rootDepth)
        : pScreen->CreatePixmap(pScreen, width, height, pScreen->rootDepth, CREATE_PIXMAP_USAGE_LORIEBUFFER_BACKED);
    if (!newPixmap) {
        log(ERROR, "lorie: la radice %dx%d non si crea: la dimensione resta quella di prima", width, height);
        SetRootClip(pScreen, ROOT_CLIP_FULL);
        return FALSE;
    }

    pScreen->root->drawable.width = pvfb->root.width = pScreen->width = width;
    pScreen->root->drawable.height = pvfb->root.height = pScreen->height = height;
    pScreen->mmWidth = ((double) (width)) * 25.4 / monitorResolution;
    pScreen->mmHeight = ((double) (height)) * 25.4 / monitorResolution;
    lorieSyncOutputSize(pScreen);

    oldPixmap = pScreen->GetScreenPixmap(pScreen);
    lorieUnwatchFence();
    TimerCancel(lorieShowTimer);
    pScreen->SetScreenPixmap(newPixmap);
    if (pvfb->damage) {
        DamageUnregister(pvfb->damage);
        DamageDestroy(pvfb->damage);
    }

    pvfb->damage = DamageCreate(NULL, NULL, DamageReportNone, TRUE, pScreen, NULL);
    if (!pvfb->damage)
        FatalError("Couldn't setup damage\n");

    DamageRegister(&newPixmap->drawable, pvfb->damage);

    if (oldPixmap) {
        GCPtr gc = GetScratchGC(newPixmap->drawable.depth, pScreen);
        if (gc) {
            ValidateGC(&newPixmap->drawable, gc);
            gc->ops->CopyArea(&oldPixmap->drawable, &newPixmap->drawable, gc, 0, 0, min(oldPixmap->drawable.width, newPixmap->drawable.width), min(oldPixmap->drawable.height, newPixmap->drawable.height), 0, 0);
            FreeScratchGC(gc);
        }
        TraverseTree(pScreen->root, lorieSetPixmapVisitWindow, oldPixmap);
        pScreen->DestroyPixmap(oldPixmap);
    }

    lorieRegisterRoot();

    pScreen->ResizeWindow(pScreen->root, 0, 0, width, height, NULL);
    RegionReset(&pScreen->root->winSize, &box);

    SetRootClip(pScreen, ROOT_CLIP_FULL);

    RRScreenSizeNotify(pScreen);
    lorieVidModeUpdate(pScreen, pvfb->root.framerate);
    update_desktop_dimensions();
    pvfb->state->drawRequested = TRUE;
    lorieRequestDesktopFrame();

    // tod: the renderer refuses the old root's vetrina at the new size and waits for another one, which only a
    // shown publish gives. Show the whole new root now: waiting for damage and a refresh tick left the screen frozen
    // or black after a resize under a fullscreen game that did not redraw (phone to HDMI, render scale).
    if (todGlamorAttivo()) {
        RegionRec all;
        RegionInit(&all, &box, 1);
        if (todGlamorPubblica(newPixmap, &all)) {
            DamageEmpty(pvfb->damage);
            lorieAwaitRoot(newPixmap);
        }
        RegionUninit(&all);
    }

    return TRUE;
}

static Bool lorieRRCrtcSet(ScreenPtr pScreen, RRCrtcPtr crtc, RRModePtr mode, int x, int y,
               Rotation rotation, int numOutput, RROutputPtr *outputs) {
    if (!crtc || !mode || !RRCrtcNotify(crtc, mode, x, y, rotation, NULL, numOutput, outputs))
        return FALSE;
    lorieVidModeUpdate(pScreen, pvfb->root.framerate);
    return TRUE;
}

static Bool lorieRRGetInfo(unused ScreenPtr pScreen, Rotation *rotations) {
    *rotations = RR_Rotate_0;
    return TRUE;
}

static Bool lorieRandRInit(ScreenPtr pScreen) {
    rrScrPrivPtr pScrPriv;
    RROutputPtr output;
    RRCrtcPtr crtc;
    RRModePtr mode;

    if (!RRScreenInit(pScreen))
       return FALSE;

    pScrPriv = rrGetScrPriv(pScreen);
    pScrPriv->rrGetInfo = lorieRRGetInfo;
    pScrPriv->rrCrtcSet = lorieRRCrtcSet;
    pScrPriv->rrScreenSetSize = lorieRRScreenSetSize;

    // glamor's root must fit a texture: a bigger size (xrandr --fb) was a FatalError (audit, 17 November)
    RRScreenSetSizeRange(pScreen, 1, 1, todGlamorMaxLato(), todGlamorMaxLato());

    if (FALSE
        || !(mode = lorieCvt(pScreen->width, pScreen->height, pvfb->root.framerate))
        || !(crtc = RRCrtcCreate(pScreen, NULL))
        || !RRCrtcGammaSetSize(crtc, 256)
        || !(output = RROutputCreate(pScreen, pvfb->root.name, sizeof(pvfb->root.name), NULL))
        || (output->nameLength = strlen(output->name), FalseNoop())
        || !RROutputSetClones(output, NULL, 0)
        || !RROutputSetModes(output, &mode, 1, 0)
        || !RROutputSetCrtcs(output, &crtc, 1)
        || !RROutputSetConnection(output, RR_Connected)
        || !RRCrtcNotify(crtc, mode, 0, 0, RR_Rotate_0, NULL, 1, &output))
        return FALSE;

    // One screen, one output, and RandR reports it as the monitor: with no client-defined monitor, rrmonitor.c makes one
    // per active crtc, reading the crtc's current mode and the output's physical size at every query - so it follows a
    // resize and a DPI change with nothing to keep in step here. What it cannot guess is that this one is the primary:
    // without it GTK4/Qt6 see a monitor that is nobody's, and _NET_WM_FULLSCREEN_MONITORS has no screen 0 to name.
    pScrPriv->primaryOutput = output;
    RROutputChanged(output, FALSE);
    lorieSyncOutputSize(pScreen);
    return TRUE;
}

void lorieWakeServer(void) {
    // Wake the server if it sleeps.
    eventfd_write(pvfb->eventFd, 1);
}

static void lorieWorkingQueueCallback(int fd, int __unused ready, void __unused *data) {
    // Upstream needs this only to interrupt ospoll_wait.
    eventfd_t dummy;
    eventfd_read(fd, &dummy);
    // xdesx: requests from Java threads for the X windows (xwindows.c), taken here on the server thread
    lorieDrainWindowsRequests();
}

void lorieChoreographerFrameCallback(int64_t t, __unused void* data) {
    Bool more;

    pthread_mutex_lock(&lorieFrameLock);
    lorieFrameScheduled = FALSE; // this callback consumed its post
    pthread_mutex_unlock(&lorieFrameLock);

    if (!pScreenPtr) {
        // The screen is not up yet: keep the chain alive until it is.
        lorieScheduleFrame();
        return;
    }

    more = lorieFramesNeeded();
    if (more) {
        // These ticks follow the phone's own screen, whatever the X display is. When the phone
        // refreshes faster than the X screen's reported rate, only one tick per X frame is used
        // (this used to be limited to 30 Hz and less); a slower phone can not be sped up here.
        //
        // The grid decides which callback is a tick (tick-grid.h has the reasoning and the host test): it is
        // measured on the vsync's own timestamps (frameTimeNanos, the same clock as GetTimeInMicros), never on
        // when the callback happened to run.
        uint64_t interval = lorieTickIntervalNs(pvfb->root.framerate);
        uint64_t now = t > 0 ? (uint64_t) t : GetTimeInMicros() * 1000;
        uint64_t vsync;

        clockSawCallback(now);
        vsync = lorieTickAt(&tickGrid, interval, now);
        if (vsync) {
            clockSawTick(vsync);
            // The vsync this tick counts is the one the grid names: lorieRedraw hands it to Present unchanged
            // (on the server thread, after this), and advances the counter by the ticks published here.
            lorieTickPublish(&tickHandoff, vsync / 1000);
            if (__atomic_load_n(&desktopTicksLeft, __ATOMIC_ACQUIRE))
                __atomic_sub_fetch(&desktopTicksLeft, 1, __ATOMIC_ACQ_REL);
            QueueWorkProc(lorieRedraw, NULL, NULL);
            lorieWakeServer();
        }
        lorieScheduleFrame();
    } else {
        __atomic_store_n(&frameClockIdle, 1, __ATOMIC_RELEASE);
    }
}

static PixmapPtr loriePixmapFromFds(ScreenPtr screen, CARD8 num_fds, const int *fds, CARD16 width, CARD16 height,
                                    const CARD32 *strides, const CARD32 *offsets, CARD8 depth, CARD8 bpp, CARD64 modifier);
static int lorieFdsFromPixmap(ScreenPtr screen, PixmapPtr pixmap, int *fds, uint32_t *strides, uint32_t *offsets,
                              uint64_t *modifier);
/** What gpuPresentDisabled was before glamor took Present's copies over: EXA gets it back. */
static Bool lorieGpuPresentWasDisabled;

// xdesx: glamor is on by default and EXA was the screen before: when glamor can not start, the screen is EXA's,
// with EXA's DRI3 import and Present copies again (audit, 17 November: glamor's import was left, and crashed)
static Bool lorieWithoutGlamor(ScreenPtr pScreen) {
    log(ERROR, "tod-glamor: glamor could not start, drawing with EXA (the CPU) as before");
    todGlamorSpegni();
    lorieDri3Info.pixmap_from_fds = loriePixmapFromFds;
    lorieDri3Info.fds_from_pixmap = lorieFdsFromPixmap;
    pvfb->gpuPresentDisabled = lorieGpuPresentWasDisabled;
    return exaDriverInit(pScreen, &lorieExa);
}

static Bool lorieScreenInit(ScreenPtr pScreen, unused int argc, unused char **argv) {
    static int eventFd = -1;
    pScreenPtr = pScreen;

    // Legacy drawing (chosen, or the renderer found no AHardwareBuffer root) is EXA's: glamor's root is always one
    if (pvfb->root.legacyDrawing && todGlamorAttivo()) {
        log(INFO, "tod-glamor: legacy drawing, glamor off");
        todGlamorSpegni();
    }
    if (todGlamorAttivo()) {
        lorieGpuPresentWasDisabled = pvfb->gpuPresentDisabled;
        // tod: con glamor niente copie Present sulla GPU dell'app (usano i dati di EXA) e DRI3 importato da glamor
        pvfb->gpuPresentDisabled = TRUE;
        lorieDri3Info.pixmap_from_fds = todGlamorPixmapFromFds;
        lorieDri3Info.fds_from_pixmap = todGlamorFdsFromPixmap;   // answers 0 (BadPixmap) without glamor
    }

    if (eventFd == -1)
        eventFd = eventfd(0, EFD_CLOEXEC);

    pvfb->eventFd = eventFd;
    SetNotifyFd(eventFd, lorieWorkingQueueCallback, X_NOTIFY_READ, NULL);

    miSetZeroLineBias(pScreen, 0);
    pScreen->blackPixel = 0;
    pScreen->whitePixel = 1;

    pvfb->vblank_interval = 1000000 / pvfb->root.framerate;

    if (FALSE
          || !miSetVisualTypesAndMasks(24, ((1 << TrueColor) | (1 << DirectColor)), 8, TrueColor, 0xFF0000, 0x00FF00, 0x0000FF)
          || !miSetPixmapDepths()
          || !fbScreenInit(pScreen, NULL, pvfb->root.width, pvfb->root.height, monitorResolution, monitorResolution, 0, 32)
          || !(pScreen->CreateScreenResources = lorieCreateScreenResources) // Simply replace unneeded function
          || !(!pvfb->dri3 || dri3_screen_init(pScreen, &lorieDri3Info))
          || !fbPictureInit(pScreen, 0, 0)
          || !(todGlamorAttivo() ? todGlamorPrepara(pScreen) || lorieWithoutGlamor(pScreen) : exaDriverInit(pScreen, &lorieExa))   // tod
          || !lorieRandRInit(pScreen)
          || !lorieVidModeInit(pScreen, pvfb->root.framerate)
          || !miPointerInitialize(pScreen, &loriePointerSpriteFuncs, &loriePointerCursorFuncs, TRUE)
          || !fbCreateDefColormap(pScreen)
          || !present_screen_init(pScreen, &loriePresentInfo))
        return FALSE;

    pvfb->CloseScreen = pScreen->CloseScreen;
    pvfb->SetWindowPixmap = pScreenPtr->SetWindowPixmap;
    pScreen->CloseScreen = lorieCloseScreen;
    pScreen->SetWindowPixmap = lorieSetWindowPixmap;

    // Declare the chosen path after glamor initialization (including late fallback).
    if (!todGlamorAttivo()) {
        static const char cpuFrames[] = "_XDESX_CPU_FRAMES";
        MakeAtom(cpuFrames, sizeof(cpuFrames)-1, TRUE);
    }
    ShmRegisterFbFuncs(pScreen);
    miSyncShmScreenInit(pScreen);

    return TRUE;
}                               /* end lorieScreenInit */

// xdesx: the frame rate limit in force (0: none) on the root as _XDESX_FRAME_CAP. The Present/vblank pace only holds
// clients that wait for vblank; xdesx's Vulkan WSI layer reads this to hold the others (Zink with vblank_mode=0,
// MAILBOX/IMMEDIATE). Written on every configure (rare, never per frame), so a server reset gets it back too.
static void lorieSetFrameCap(ScreenPtr pScreen, int cap) {
    static const char atomName[] = "_XDESX_FRAME_CAP";
    static int logged = -1;
    CARD32 value = cap > 0 ? cap : 0;
    Atom atom = MakeAtom(atomName, sizeof(atomName) - 1, TRUE);

    if (!pScreen->root || atom == None)
        return;
    dixChangeWindowProperty(serverClient, pScreen->root, atom, XA_CARDINAL, 32, PropModeReplace, 1, &value, TRUE);
    if ((int) value != logged)
        log(INFO, "X screen frame cap %u", value);
    logged = value;
}

// xdesx: the kind of Android display the desktop is drawn on, on the root as _XDESX_TARGET_DISPLAY ("external", or
// "builtin" for the phone's own screen). The X server has one output whichever display hosts it, so this is the only
// place that says whether the 1.0 bar's external display is what the desktop is on: the app knows (TargetDisplay) and
// names the output, and display-check.sh j) reads it. Written on every configure (rare, never per frame), so a server
// reset gets it back too.
static void lorieSetTargetDisplay(ScreenPtr pScreen, int len, const char *name) {
    static const char atomName[] = "_XDESX_TARGET_DISPLAY";
    static char logged[64];
    Atom atom = MakeAtom(atomName, sizeof(atomName) - 1, TRUE);

    if (!pScreen->root || atom == None || len <= 0)
        return;
    dixChangeWindowProperty(serverClient, pScreen->root, atom, XA_STRING, 8, PropModeReplace, len, (void *) name, TRUE);
    if (strncmp(logged, name, sizeof(logged) - 1) != 0) {
        snprintf(logged, sizeof(logged), "%.*s", (int) sizeof(logged) - 1, name);
        log(INFO, "X screen display %s", logged);
    }
}

void lorieConfigureNotify(int width, int height, int framerate, int frameCap, int dpi, size_t name_size, char* name) {
    ScreenPtr pScreen = pScreenPtr;
    RROutputPtr output = RRFirstOutput(pScreen);
    Bool sizeChanges, rateChanges;
    framerate = framerate ? framerate : 30;

    if (output && name) {
        // We should save this name in pvfb to make sure the name will be restored in the case if the server is being reset.
        memset(pvfb->root.name, 0, 1024);
        memset(output->name, 0, 1024);
        strncpy(pvfb->root.name, name, name_size < 1024 ? name_size : 1024);
        strncpy(output->name, name, name_size < 1024 ? name_size : 1024);
        output->name[1023] = '\0';
        output->nameLength = strlen(output->name);
        lorieSetTargetDisplay(pScreen, output->nameLength, output->name);
    }

    sizeChanges = output && width && height && (pScreen->width != width || pScreen->height != height);
    rateChanges = output && width && height && pvfb->root.framerate != framerate;

    // xdesx: the DPI xdesx worked out for this screen (DISPLAY.md §4.1), 0 from an app that does not send one. It is
    // the physical size X reports (xdpyinfo, toolkits without Xft.dpi); only sent when it changes, never per frame
    if (dpi >= 30 && dpi <= 1000 && dpi != monitorResolution) {
        log(INFO, "X screen DPI %d (was %d)", dpi, monitorResolution);
        monitorResolution = dpi;
        if (!sizeChanges) {
            pScreen->mmWidth = ((double) (pScreen->width)) * 25.4 / monitorResolution;
            pScreen->mmHeight = ((double) (pScreen->height)) * 25.4 / monitorResolution;
            lorieSyncOutputSize(pScreen);
            // Tells clients and updates the size new connections are given
            RRScreenSizeNotify(pScreen);
        }
    }

    // xdesx: a new frame rate alone (the frame rate limit, or another screen at the same size) only changes the
    // mode's refresh and the vblank pace. RRScreenSizeSet would replace the root pixmap for nothing.
    if (sizeChanges || rateChanges) {
        RRModePtr mode = lorieCvt(width, height, framerate);
        RROutputSetModes(output, &mode, 1, 0);
        RRCrtcNotify(RRFirstEnabledCrtc(pScreen), mode, 0, 0, RR_Rotate_0, NULL, 1, &output);
        if (sizeChanges) {
            CARD32 mmWidth = ((double) (mode->mode.width)) * 25.4 / monitorResolution;
            CARD32 mmHeight = ((double) (mode->mode.height)) * 25.4 / monitorResolution;
            RRScreenSizeSet(pScreen, mode->mode.width, mode->mode.height, mmWidth, mmHeight);
        }

        log(INFO, "X screen frame rate %d", framerate);
        uint64_t oldInterval = lorieTickIntervalNs(pvfb->root.framerate);
        pvfb->root.framerate = framerate;
        pvfb->vblank_interval = 1000000 / pvfb->root.framerate;
        // The tick grid moves with the rate: the next tick is one new interval after the last accepted one, so a
        // drop to 30 Hz does not tick a frame early and a rise to 60 does not wait out a 30 Hz frame.
        if (tickGrid)
            tickGrid = tickGrid - oldInterval + lorieTickIntervalNs(pvfb->root.framerate);
        lorieVidModeUpdate(pScreen, pvfb->root.framerate);
    }

    // The cap in force is the paced rate whenever a limit holds (the app sends min(display rate, limit) for both)
    lorieSetFrameCap(pScreen, frameCap > 0 ? framerate : 0);
}

void InitOutput(ScreenInfo * screen_info, int argc, char **argv) {
    int depths[] = { 1, 4, 8, 15, 16, 24, 32 };
    int bpp[] =    { 1, 8, 8, 16, 16, 32, 32 };
    int i;

    if (monitorResolution == 0)
        monitorResolution = 96;

    for(i = 0; i < ARRAY_SIZE(depths); i++) {
        screen_info->formats[i].depth = depths[i];
        screen_info->formats[i].bitsPerPixel = bpp[i];
        screen_info->formats[i].scanlinePad = BITMAP_SCANLINE_PAD;
    }

    screen_info->imageByteOrder = IMAGE_BYTE_ORDER;
    screen_info->bitmapScanlineUnit = BITMAP_SCANLINE_UNIT;
    screen_info->bitmapScanlinePad = BITMAP_SCANLINE_PAD;
    screen_info->bitmapBitOrder = BITMAP_BIT_ORDER;
    screen_info->numPixmapFormats = ARRAY_SIZE(depths);

    rendererTestCapabilities(&pvfb->root.legacyDrawing, &pvfb->gpuPresentDisabled, &pvfb->rendererRelock);
    logBoth(INFO, "root drawing: %s, renderer %s, Present GPU offload %s",
            pvfb->root.legacyDrawing ? "legacy (shared memory, uploaded by the renderer)" : "AHardwareBuffer",
            pvfb->rendererRelock ? "relocks the root under the lock (flushes the CPU caches itself)"
                                 : "fallback path (no relock), X flushes once per vsync",
            pvfb->gpuPresentDisabled ? "off" : "on");
    xorgGlxCreateVendor();
    lorieInitClipboard();
    lorieInitWindows();
#ifdef XF86VIDMODE
    if (serverGeneration == 1) {
        static const ExtensionModule lorieExtensions[] = {
            { lorieVidModeExtensionInit, XF86VIDMODENAME, NULL },
        };
        LoadExtensionList(lorieExtensions, ARRAY_SIZE(lorieExtensions), TRUE);
    }
#endif

    if (-1 == AddScreen(lorieScreenInit, argc, argv)) {
        FatalError("Couldn't add screen\n");
    }
}

// This Present implementation mostly copies the one from `present/present_fake.c`
// The only difference is performing vblanks right before redrawing root window (in lorieRedraw) instead of using timers.
static RRCrtcPtr loriePresentGetCrtc(WindowPtr w) {
    return RRFirstEnabledCrtc(w->drawable.pScreen);
}

static int loriePresentGetUstMsc(__unused RRCrtcPtr crtc, uint64_t *ust, uint64_t *msc) {
    // The pair, unchanged: the vsync time the counter counts, not the moment of this call. A client that
    // samples the clock twice with no tick between gets the same answer, which is what its timebase assumes.
    syncIdleMsc(GetTimeInMicros());
    *ust = pvfb->msc_ust;
    *msc = pvfb->current_msc;
    return Success;
}

static Bool loriePresentQueueVblank(__unused RRCrtcPtr crtc, uint64_t event_id, uint64_t msc) {
#pragma clang diagnostic push
#pragma ide diagnostic ignored "MemoryLeak" // it is not leaked, it is destroyed in lorieRedraw
    struct vblank* vblank = calloc (1, sizeof (*vblank));
    if (!vblank)
        return BadAlloc;

    *vblank = (struct vblank) { .id = event_id, .msc = msc };
    xorg_list_add(&vblank->link, &pvfb->vblank_queue);
    __atomic_add_fetch(&pvfb->vblank_pending, 1, __ATOMIC_RELEASE);
    lorieScheduleFrame(); // the chain may have stopped: a client is now waiting for a frame

    return Success;
#pragma clang diagnostic pop
}

static void loriePresentAbortVblank(__unused RRCrtcPtr crtc, uint64_t id, __unused uint64_t msc) {
    struct vblank *vblank, *tmp;

    xorg_list_for_each_entry_safe(vblank, tmp, &pvfb->vblank_queue, link) {
        if (vblank->id == id) {
            xorg_list_del(&vblank->link);
            free (vblank);
            __atomic_sub_fetch(&pvfb->vblank_pending, 1, __ATOMIC_RELEASE);
            break;
        }
    }
}

static void loriePerformVblanks(void) {
    struct vblank *vblank, *tmp;
    xorg_list_for_each_entry_safe(vblank, tmp, &pvfb->vblank_queue, link) {
        if (vblank->msc <= pvfb->current_msc) {
            present_event_notify(vblank->id, pvfb->msc_ust, pvfb->current_msc);
            xorg_list_del(&vblank->link);
            free (vblank);
            __atomic_sub_fetch(&pvfb->vblank_pending, 1, __ATOMIC_RELEASE);
        }
    }
}

// Whether the renderer currently has a surface to draw into (e.g. false while the activity is
// backgrounded). Unlike lorieConnectionAlive(), this can go false without the socket connection
// itself dropping - the renderer process/thread stays up, it just has nothing to render into.
bool lorieRendererAvailable(void) {
    return pvfb->state->surfaceAvailable;
}

// Tries to offload a Present "copy" operation (present_execute_copy) to the renderer's GPU
// context instead of doing a CPU CopyArea here. dst is whatever GetWindowPixmap(window) is - root
// for a plain window, or a Composite-redirected window's own backing pixmap. Returns FALSE
// (caller falls back to the regular CPU present_copy_region) whenever either buffer isn't
// GPU-sampleable, or the deferred copy queue is currently full.
Bool lorieTryScheduleGpuCopy(PixmapPtr pixmap, PixmapPtr dst, RegionPtr update, int16_t x_off, int16_t y_off,
                              uint64_t *out_serial, void **out_dst_buffer) {
    LorieBuffer *srcBuffer, *dstBuffer;
    LoriePixmapPriv *priv;
    const LorieBuffer_Desc *desc, *dstDesc;
    LorieGpuCopyEntry *entry;
    BoxRec fullBox;
    BoxPtr box;
    int numRects, i;
    uint32_t writeIndex, readIndex;

    if (todGlamorAttivo()) {   // tod: glamor fa la copia da sé; prima si aggiorna l'immagine importata
        todGlamorAggiorna(pixmap, update);
        gpuCopyAttempts++;
        gpuCopyFallbackOther++;
        return FALSE;
    }

    if (pvfb->gpuPresentDisabled || pvfb->root.legacyDrawing) {
        gpuCopyAttempts++;
        gpuCopyFallbackOther++;
        return FALSE;
    }

    if (!lorieConnectionAlive(conn_fd) || !lorieRendererAvailable()) {
        // No renderer to drain the queue, so fall back to CPU copy.
        gpuCopyAttempts++;
        gpuCopyFallbackOther++;
        return FALSE;
    }

    if (!(srcBuffer = lorieEnsureGpuSampleable(pixmap, LORIEBUFFER_AHARDWAREBUFFER)) ||
        !(dstBuffer = lorieEnsureGpuSampleable(dst, LORIEBUFFER_AHARDWAREBUFFER))) {
        gpuCopyAttempts++;
        gpuCopyFallbackOther++;
        return FALSE;
    }
    priv = LORIE_PIXMAP_PRIV_FROM_PIXMAP(pixmap);
    if (priv->locked) {
        int status;
        LorieBuffer_unlock(priv->buffer);
        status = LorieBuffer_lock(priv->buffer, &priv->locked);
        if (status)
            FatalError("Failed to lock the surface: %d\n", status);
    }
    desc = LorieBuffer_description(srcBuffer);
    dstDesc = LorieBuffer_description(dstBuffer);

    if (update) {
        numRects = RegionNumRects(update);
        box = RegionRects(update);
    } else {
        fullBox = (BoxRec) { 0, 0, (short) pixmap->drawable.width, (short) pixmap->drawable.height };
        numRects = 1;
        box = &fullBox;
    }

    if (numRects <= 0 || numRects > LORIE_GPU_COPY_MAX_RECTS) {
        gpuCopyAttempts++;
        gpuCopyFallbackRects++;
        return FALSE;
    }

    writeIndex = pvfb->state->gpuCopyQueue.writeIndex;
    readIndex = pvfb->state->gpuCopyQueue.readIndex;
    if (writeIndex - readIndex >= LORIE_GPU_COPY_QUEUE_CAPACITY) {
        gpuCopyAttempts++;
        gpuCopyFallbackQueueFull++;
        return FALSE;
    }

    // Make sure the renderer has (or will have) this texture. Idempotent if already registered.
    lorieRegisterBuffer(srcBuffer);
    // Extra reference: keeps the LorieBuffer struct alive on this side until lorieGpuCopyAck()
    // releases it, independently from the X pixmap's own lifetime.
    LorieBuffer_acquire(srcBuffer);
    // Read of the client's own pixmap (e.g. another client re-drawing into a buffer it already
    // handed to Present) could otherwise race this copy's GPU read of it.
    LorieBuffer_gpuCopyPendingInc(srcBuffer);
    // Root already has its own lifecycle (recreated on resize, kept alive by pScreenPtr->devPrivate)
    // - an extra reference here would outlive a resize and let the renderer keep finding a stale,
    // already-destroyed root buffer. Redirected-window destinations have no such guarantee, so they
    // still need registering and an extra reference.
    Bool dstIsRoot = dst == pScreenPtr->devPrivate;
    if (!dstIsRoot) {
        lorieRegisterBuffer(dstBuffer);
        LorieBuffer_acquire(dstBuffer);
        // Tracked so CPU reads of this window's pixmap (e.g. a compositor reading it back to
        // paint) only pay for the GPU lock (see lorieNeedsGpuLock) while a GPU write into it can
        // actually be in flight, instead of on every AHardwareBuffer-backed pixmap access.
        LorieBuffer_gpuCopyPendingInc(dstBuffer);
    } else {
        // Tracked so CPU reads of the screen pixmap only pay for the GPU lock (see
        // lorieNeedsGpuLock) while a GPU write into it can actually be in flight.
        pvfb->rootGpuCopyPending++;
    }
    *out_dst_buffer = dstIsRoot ? NULL : dstBuffer;

    entry = &pvfb->state->gpuCopyQueue.entries[writeIndex % LORIE_GPU_COPY_QUEUE_CAPACITY];
    entry->serial = ++pvfb->gpuCopySerialCounter;
    entry->srcBufferId = desc->id;
    entry->dstBufferId = dstDesc->id;
    entry->xOff = x_off;
    entry->yOff = y_off;
    entry->numRects = (uint16_t) numRects;
    for (i = 0; i < numRects; i++)
        entry->rects[i] = (LorieGpuCopyRect) { box[i].x1, box[i].y1, box[i].x2, box[i].y2 };

    __atomic_store_n(&pvfb->state->gpuCopyQueue.writeIndex, writeIndex + 1, __ATOMIC_RELEASE); // release-publish entry writes above
    pthread_cond_signal(rendererCond);

    *out_serial = entry->serial;
    gpuCopyAttempts++;
    gpuCopyOffloads++;
    return TRUE;
}

Bool lorieGpuCopyIsDone(uint64_t serial) {
    return __atomic_load_n(&pvfb->state->gpuCopyQueue.completedSerial, __ATOMIC_ACQUIRE) >= serial;
}

Bool loriePixmapIsGpuOnly(PixmapPtr pixmap) {
    LoriePixmapPriv *priv = LORIE_PIXMAP_PRIV_FROM_PIXMAP(pixmap);
    return priv && priv->gpuOnly;
}

void lorieGpuCopyAck(PixmapPtr pixmap, void *dst_buffer) {
    LoriePixmapPriv *priv = LORIE_PIXMAP_PRIV_FROM_PIXMAP(pixmap);
    if (priv && priv->buffer)
        LorieBuffer_gpuCopyPendingDec(priv->buffer);
    if (dst_buffer)
        LorieBuffer_gpuCopyPendingDec((LorieBuffer *) dst_buffer);
    else
        pvfb->rootGpuCopyPending--;

    if (priv && priv->buffer)
        LorieBuffer_release(priv->buffer);
    if (dst_buffer)
        LorieBuffer_release((LorieBuffer *) dst_buffer);
}

Bool loriePresentFlip(__unused RRCrtcPtr crtc, __unused uint64_t event_id, __unused uint64_t target_msc, PixmapPtr pixmap, __unused Bool sync_flip) {
    // tod: con glamor niente flip (qui non ci sono i dati di EXA: si leggeva memoria a caso, e un flip accettato
    // lasciava la vetrina sulla radice vecchia → fotogrammi vecchi per un attimo). La copia la fa la GPU.
    if (todGlamorAttivo())
        return FALSE;
    LoriePixmapPriv* priv = (LoriePixmapPriv*) exaGetPixmapDriverPrivate(pixmap);
    if (!priv || !priv->buffer || priv->mem || pvfb->root.width != pixmap->drawable.width || pvfb->root.height != pixmap->drawable.height)
        return FALSE;

    const LorieBuffer_Desc *desc = LorieBuffer_description(priv->buffer);
    char *forceFlip = getenv("TERMUX_X11_FORCE_FLIP");
    if (desc->type == LORIEBUFFER_FD && priv->imported && !(forceFlip && strcmp(forceFlip, "1") == 0))
        return FALSE; // For some reason it does not work fine with turnip.

    // Regular buffers can not be shared to activity, we must explicitly convert LorieBuffer to FD or AHardwareBuffer
    lorieEnsureGpuSampleable(pixmap, pvfb->root.legacyDrawing ? LORIEBUFFER_FD : LORIEBUFFER_AHARDWAREBUFFER);

    if (desc->type != LORIEBUFFER_FD && desc->type != LORIEBUFFER_AHARDWAREBUFFER)
        return FALSE;

    lorieRegisterBuffer(priv->buffer);
    return TRUE;
}

void loriePresentAfterFlip(__unused RRCrtcPtr crtc, uint64_t event_id, __unused uint64_t ust, uint64_t target_msc, __unused PixmapPtr pixmap) {
    // X server was patched to call this function right after finishing all present_flip shenanigans
    // Since we do not invoke DRM API or anything similar we do not need to implement this as callback
    // For some reason calling present_event_notify in BlockHandler or as QueueWorkProc/eventfd callback
    // adds some delay which may be easily avoided this way.
    static BoxRec box = { 0, 0, 1, 1 }; // lorieRedraw only checks if it is empty or not.
    RegionReset(DamageRegion(pvfb->damage), &box);
    syncIdleMsc(GetTimeInMicros());
    if (pvfb->current_msc < target_msc) {
        pvfb->current_msc++;
        pvfb->msc_ust += pvfb->vblank_interval;
    }
    present_event_notify(event_id, pvfb->msc_ust, pvfb->current_msc);
}

void loriePresentUnflip(__unused ScreenPtr screen, uint64_t event_id) {
    present_event_notify(event_id, 0, 0);
}

static struct present_screen_info loriePresentInfo = {
        .get_crtc = loriePresentGetCrtc,
        .get_ust_msc = loriePresentGetUstMsc,
        .queue_vblank = loriePresentQueueVblank,
        .abort_vblank = loriePresentAbortVblank,
        // check_flip is called only in present_check_flip_window during window reconfiguration.
        // The function should tell if pixmap can be used for flipping window.
        // Since there are no other drivers involved here we assume it always fits.
        .check_flip = TrueNoop,
        .flip = loriePresentFlip,
        .after_flip = loriePresentAfterFlip,
        .unflip = loriePresentUnflip,
};

void exaDDXDriverInit(__unused ScreenPtr pScreen) {}

void *lorieCreatePixmap(__unused ScreenPtr pScreen, int width, int height, __unused int depth, int usage_hint, __unused int bpp, int *new_fb_pitch) {
    LoriePixmapPriv *priv;
    size_t size = sizeof(LoriePixmapPriv);
    *new_fb_pitch = 0;

    priv = calloc(1, size);
    if (!priv)
        return NULL;

    if (width == 0 || height == 0)
        return priv;

    uint8_t type = usage_hint != CREATE_PIXMAP_USAGE_LORIEBUFFER_BACKED ? LORIEBUFFER_REGULAR : pvfb->root.legacyDrawing ? LORIEBUFFER_FD : LORIEBUFFER_AHARDWAREBUFFER;
    priv->buffer = LorieBuffer_allocate(width, height, AHARDWAREBUFFER_FORMAT_R8G8B8X8_UNORM, type);
    // A window bigger than the GPU or the memory can hold for it: NULL here is BadAlloc for that client, where
    // reading the buffer it does not have took the whole desktop with it (the size it asks for is the client's).
    if (!priv->buffer) {
        free(priv);
        return NULL;
    }
    *new_fb_pitch = LorieBuffer_description(priv->buffer)->stride * 4;

    LorieBuffer_lock(priv->buffer, &priv->locked);

    return priv;
}

void lorieExaDestroyPixmap(__unused ScreenPtr pScreen, void *driverPriv) {
    LoriePixmapPriv *priv = driverPriv;
    if (priv->androidFrame)
        AHardwareBuffer_release(priv->androidFrame);
    if (priv->buffer) {
        if (priv->locked)
            LorieBuffer_unlock(priv->buffer);
        lorieUnregisterBuffer(priv->buffer);
        LorieBuffer_release(priv->buffer);
    }
    free(priv);
}

Bool lorieModifyPixmapHeader(PixmapPtr pPix, __unused int w, __unused int h, __unused int depth, __unused int bitsPerbppPixel, __unused int devKind, __unused void *data) {
    LoriePixmapPriv *priv = exaGetPixmapDriverPrivate(pPix);
    if (priv && data)
        priv->mem = data;
    return FALSE;
}

// Whether a CPU access to pPix could race a GPU write from the renderer, and so needs state->lock.
static inline __always_inline Bool lorieNeedsGpuLock(PixmapPtr pPix, LoriePixmapPriv *priv, int index) {
    if (pScreenPtr->GetScreenPixmap(pScreenPtr) == pPix)
        return index == EXA_PREPARE_DEST || (pvfb->rootGpuCopyPending && !pvfb->root.legacyDrawing);
    return !pvfb->root.legacyDrawing && priv->buffer &&
           LorieBuffer_description(priv->buffer)->type == LORIEBUFFER_AHARDWAREBUFFER &&
           LorieBuffer_hasGpuCopyPending(priv->buffer);
}

// Writes to the screen pixmap keep the lock until the end of the request instead of dropping it in lorieFinishAccess.
static inline __always_inline Bool lorieKeepLockUntilRequestEnd(PixmapPtr pPix, int index) {
    return index == EXA_PREPARE_DEST && pScreenPtr->GetScreenPixmap(pScreenPtr) == pPix;
}

// Android recycles the same handle for new frames. Read it at XCopyArea time,
// never at import time. The ordinary EXA pixmap is also the resize snapshot.
static Bool readAndroidFrame(PixmapPtr pixmap, LoriePixmapPriv *priv) {
    AHardwareBuffer_Desc desc;
    AHardwareBuffer_describe(priv->androidFrame, &desc);
    if (!priv->locked || desc.width != pixmap->drawable.width ||
        desc.height != pixmap->drawable.height || pixmap->devKind < (int)desc.width * 4)
        return FALSE;
    void *pixels = NULL;
    if (AHardwareBuffer_lock(priv->androidFrame, AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN, -1, NULL, &pixels))
        return FALSE;
    for (unsigned y = 0; y < desc.height; ++y) {
        const uint32_t *src = (const uint32_t *)pixels + (size_t)y * desc.stride;
        uint32_t *dst = (uint32_t *)((char *)priv->locked + (size_t)y * pixmap->devKind);
        for (unsigned x = 0; x < desc.width; ++x) {
            // RGBA bytes to X's native BGRX, preserving alpha.
            uint32_t v = __builtin_bswap32(src[x]);
            dst[x] = (v >> 8) | (v << 24);
        }
    }
    return AHardwareBuffer_unlock(priv->androidFrame, NULL) == 0;
}

Bool loriePrepareAccess(PixmapPtr pPix, int index) {
    LoriePixmapPriv *priv = exaGetPixmapDriverPrivate(pPix);
    if (lorieNeedsGpuLock(pPix, priv, index)) {
        if (lorieKeepLockUntilRequestEnd(pPix, index))
            lorieRequestLockTake();
        else
            lorie_mutex_lock(&pvfb->state->lock, &pvfb->state->lockingPid, conn_fd);
    }

    if (!priv->locked && !priv->mem) {
        int err = LorieBuffer_lock(priv->buffer, &priv->locked);
        if (err) {
            dprintf(2, "Failed to lock buffer, err %d\n", err);
            return FALSE;
        }
        priv->wasLocked = FALSE;
    } else
        priv->wasLocked = TRUE;

    if (priv->androidFrame && index == EXA_PREPARE_SRC && !readAndroidFrame(pPix, priv))
        return FALSE;

    // A DRI3 client renders into its dma-buf with the GPU, and Present hands it to us right after
    // the client submitted the work, not after it finished. Wait for it and sync the CPU caches,
    // or the CPU copy reads a half rendered frame or stale rows of an older one (flicker).
    if (priv->buffer && !priv->mem) {
        bool write = index == EXA_PREPARE_DEST || index == EXA_PREPARE_AUX_DEST;
        if (priv->dmaBufAccessDepth) {
            priv->dmaBufAccessDepth++;
            priv->dmaBufAccessWrite |= write;
        } else if (LorieBuffer_description(priv->buffer)->type == LORIEBUFFER_FD) {
            CARD64 start = GetTimeInMicros(), waited;
            uint32_t timeouts = LorieBuffer_dmaBufSyncTimeouts();
            Bool synced = LorieBuffer_cpuAccessBegin(priv->buffer, write);
            waited = GetTimeInMicros() - start;
            lorieDmaBufSyncWaited(waited, LorieBuffer_dmaBufSyncTimeouts() != timeouts);
            if (synced) {
                static Bool announced = FALSE;
                if (!announced) {
                    log(INFO, "DRI3: CPU access to client dma-bufs is synced with DMA_BUF_IOCTL_SYNC");
                    announced = TRUE;
                }
                dmaBufSyncs++;
                if (waited >= 1000)
                    dmaBufSyncWaits++;
                if (waited > dmaBufSyncMaxWaitUs)
                    dmaBufSyncMaxWaitUs = waited;
                priv->dmaBufAccessDepth = 1;
                priv->dmaBufAccessWrite = write;
            }
        }
    }

    pPix->devPrivate.ptr = priv->locked ?: priv->mem;
    return TRUE;
}

void lorieFinishAccess(PixmapPtr pPix, int index) {
    LoriePixmapPriv *priv = exaGetPixmapDriverPrivate(pPix);
    if (lorieNeedsGpuLock(pPix, priv, index) && !lorieKeepLockUntilRequestEnd(pPix, index))
        lorie_mutex_unlock(&pvfb->state->lock, &pvfb->state->lockingPid);

    if (priv->dmaBufAccessDepth && !--priv->dmaBufAccessDepth) {
        LorieBuffer_cpuAccessEnd(priv->buffer, priv->dmaBufAccessWrite);
        priv->dmaBufAccessWrite = false;
    }

    if (!priv->wasLocked) {
        LorieBuffer_unlock(priv->buffer);
        priv->locked = NULL;
        priv->wasLocked = FALSE;
    }
}

static ExaDriverRec lorieExa = {
        .exa_major = EXA_VERSION_MAJOR, .exa_minor = EXA_VERSION_MINOR, .maxX = 32767, .maxY = 32767,
        .flags = EXA_OFFSCREEN_PIXMAPS | EXA_HANDLES_PIXMAPS, .pixmapPitchAlign = 32,
        .PrepareSolid = FalseNoop, .PrepareCopy = FalseNoop, .PrepareComposite = FalseNoop,
        .PixmapIsOffscreen = TrueNoop, .WaitMarker = VoidNoop,
        .PrepareAccess = loriePrepareAccess, .FinishAccess = lorieFinishAccess,
        .CreatePixmap2 = lorieCreatePixmap, .DestroyPixmap = lorieExaDestroyPixmap,
        .ModifyPixmapHeader = lorieModifyPixmapHeader,
};

static PixmapPtr loriePixmapFromFds(ScreenPtr screen, CARD8 num_fds, const int *fds, CARD16 width, CARD16 height,
                                    const CARD32 *strides, const CARD32 *offsets, CARD8 depth, __unused CARD8 bpp, CARD64 modifier) {
#define fail(msg, ...) do { log(ERROR, msg, ##__VA_ARGS__); goto fail; } while(0)
#define check(cond, msg, ...) if ((cond)) fail(msg, ##__VA_ARGS__)
    const CARD64 AHARDWAREBUFFER_SOCKET_FD = 1255;
    const CARD64 AHARDWAREBUFFER_FLIPPED_SOCKET_FD = 1256;
    const CARD64 RAW_MMAPPABLE_FD = 1274;
    AHardwareBuffer_Desc desc = {0};
    AHardwareBuffer* buffer = NULL;
    PixmapPtr pixmap = NullPixmap;
    LoriePixmapPriv *priv = NULL;

    if (modifier == 0x58443333ULL) {
        // Unlike the legacy socket protocol, the producer already sent the handle.
        struct ucred peer;
        socklen_t len = sizeof(peer);
        struct timeval timeout = { .tv_usec = 100000 };
        check(num_fds != 1 || depth != 24 || bpp != 32 || offsets[0] || !width || !height ||
              getsockopt(fds[0], SOL_SOCKET, SO_PEERCRED, &peer, &len) || peer.uid != getuid() ||
              setsockopt(fds[0], SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)),
              "DRI3: invalid EXA Android frame socket or geometry");
        check(AHardwareBuffer_recvHandleFromUnixSocket(fds[0], &buffer) || !buffer,
              "DRI3: missing EXA Android frame");
        AHardwareBuffer_describe(buffer, &desc);
        check(desc.width != width || desc.height != height || desc.layers != 1 ||
              desc.stride < width || desc.stride > SIZE_MAX / 4 / height ||
              desc.format != AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM ||
              (desc.usage & AHARDWAREBUFFER_USAGE_CPU_READ_MASK) != AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN ||
              (desc.usage & AHARDWAREBUFFER_USAGE_PROTECTED_CONTENT),
              "DRI3: invalid EXA Android frame");
        pixmap = screen->CreatePixmap(screen, width, height, depth, 0);
        check(!pixmap || !(priv = exaGetPixmapDriverPrivate(pixmap)) || !priv->locked ||
              pixmap->devKind < (int)width * 4, "DRI3: no EXA Android frame storage");
        priv->androidFrame = buffer;
        return pixmap;
    }
    check(num_fds > 1, "DRI3: More than 1 fd");
    check(modifier != RAW_MMAPPABLE_FD && modifier != AHARDWAREBUFFER_SOCKET_FD && modifier != AHARDWAREBUFFER_FLIPPED_SOCKET_FD &&
          modifier != DRM_FORMAT_MOD_INVALID && modifier != DRM_FORMAT_MOD_LINEAR, "DRI3: Modifier is not RAW_MMAPPABLE_FD or AHARDWAREBUFFER_SOCKET_FD");

    pixmap = screen->CreatePixmap(screen, 0, 0, depth, 0);
    check(!pixmap, "DRI3: failed to create pixmap");

    priv = exaGetPixmapDriverPrivate(pixmap);
    check(!priv, "DRI3: failed to obtain pixmap private");

    priv->imported = true;

    if (modifier == DRM_FORMAT_MOD_INVALID || modifier == DRM_FORMAT_MOD_LINEAR || modifier == RAW_MMAPPABLE_FD) {
        struct stat st;
        uint64_t bytes;

        // The import is a mapping of the client's fd, and the server draws width x height into
        // it: a stride that can not hold a row, or a size that wraps, lands outside the mapping.
        check(strides[0] % 4 != 0 || strides[0] < (CARD32) width * 4,
              "DRI3: stride %u can not hold a row of %u pixels", strides[0], width);
        check(__builtin_mul_overflow((uint64_t) strides[0], (uint64_t) height, &bytes) || bytes > SIZE_MAX / 4,
              "DRI3: %ux%u at stride %u is too big to map", width, height, strides[0]);
        bytes *= 4;
        check(fstat(fds[0], &st) != 0, "DRI3: fstat failed: %s", strerror(errno));
        // dma-bufs usually report no size at all: only a size the kernel does report is checked.
        check(st.st_size > 0 && (uint64_t) st.st_size < (uint64_t) offsets[0] + bytes,
              "DRI3: fd of %lld bytes does not cover offset %u + %llu bytes",
              (long long) st.st_size, offsets[0], (unsigned long long) bytes);

        check(!(priv->buffer = LorieBuffer_wrapFileDescriptor(width, strides[0]/4, height, AHARDWAREBUFFER_FORMAT_B8G8R8A8_UNORM, fds[0], offsets[0])), "DRI3: LorieBuffer_wrapFileDescriptor failed.");
        screen->ModifyPixmapHeader(pixmap, width, height, 0, 0, strides[0], NULL);
        if (lorieServerDebugEnabled)
            log(INFO, "DRI3: imported raw fd, modifier %llu, %ux%u stride %u", (unsigned long long) modifier, width, height, strides[0]);
        return pixmap;
    }

    if (modifier == AHARDWAREBUFFER_SOCKET_FD || modifier == AHARDWAREBUFFER_FLIPPED_SOCKET_FD) {
        struct stat info;
        uint8_t buf = 1;
        int r;

        priv->flipped = modifier == AHARDWAREBUFFER_FLIPPED_SOCKET_FD;
        check(fstat(fds[0], &info) != 0, "DRI3: fstat failed: %s", strerror(errno));
        check(!S_ISSOCK(info.st_mode), "DRI3: modifier is AHARDWAREBUFFER_SOCKET_FD but fd is not a socket");
        // Sending signal to other end of socket to send buffer.
        check(write(fds[0], &buf, 1) != 1, "DRI3: AHARDWAREBUFFER_SOCKET_FD: failed to write to socket: %s", strerror(errno));
        check((r = LorieBuffer_recvAHardwareBufferHandleFromUnixSocket(fds[0], &buffer)) != 0,
              "DRI3: AHARDWAREBUFFER_SOCKET_FD: failed to obtain AHardwareBuffer from socket: %d", r);
        check(!buffer, "DRI3: AHARDWAREBUFFER_SOCKET_FD: did not receive AHardwareSocket from buffer");
        LorieBuffer_describeAHardwareBuffer(buffer, &desc);
        check(desc.format != AHARDWAREBUFFER_FORMAT_R8G8B8X8_UNORM
            && desc.format != AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM
            && desc.format != AHARDWAREBUFFER_FORMAT_B8G8R8A8_UNORM,
            "DRI3: AHARDWAREBUFFER_SOCKET_FD: wrong format of AHardwareBuffer. Must be one of: AHARDWAREBUFFER_FORMAT_R8G8B8X8_UNORM, AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM, AHARDWAREBUFFER_FORMAT_B8G8R8A8_UNORM (stands for 5).");
        // The pixmap is created at the requested size over the buffer's rows: it has to fit
        // inside the AHardwareBuffer, with a stride that covers a row and fits ModifyPixmapHeader.
        check((uint32_t) width > desc.width || (uint32_t) height > desc.height ||
              desc.stride < (uint32_t) width || desc.stride > (uint32_t) (INT_MAX / 4),
              "DRI3: AHardwareBuffer %ux%u stride %u can not hold a %ux%u pixmap",
              desc.width, desc.height, desc.stride, width, height);
        priv->buffer = LorieBuffer_wrapAHardwareBuffer(buffer);
        buffer = NULL;
        check(!priv->buffer, "DRI3: LorieBuffer_wrapAHardwareBuffer failed.");

        void *probe = NULL;
        priv->gpuOnly = LorieBuffer_lock(priv->buffer, &probe) != 0;
        if (!priv->gpuOnly)
            LorieBuffer_unlock(priv->buffer);

        screen->ModifyPixmapHeader(pixmap, width, height, 0, 0, (int) (desc.stride * 4), NULL);
        if (lorieServerDebugEnabled)
            log(INFO, "DRI3: imported AHardwareBuffer, modifier %llu, %ux%u stride %u%s", (unsigned long long) modifier, desc.width, desc.height, desc.stride, priv->gpuOnly ? ", not lockable" : "");
    }

    return pixmap;

    fail:
    if (buffer)
        LorieBuffer_releaseAHardwareBuffer(buffer);
    if (pixmap)
        screen->DestroyPixmap(pixmap);

    return NULL;
}

static int lorieGetFormats(__unused ScreenPtr screen, CARD32 *num_formats, CARD32 **formats) {
    static CARD32 format = DRM_FORMAT_ARGB8888;
    *num_formats = 1;
    *formats = &format;
    return TRUE;
}

static int lorieGetModifiers(__unused ScreenPtr screen, uint32_t format, uint32_t *num_modifiers, uint64_t **modifiers) {
    static uint64_t modifier = DRM_FORMAT_MOD_LINEAR;

    if (format != DRM_FORMAT_ARGB8888 && format != DRM_FORMAT_XRGB8888) {
        *num_modifiers = 0;
        *modifiers = NULL;
        return TRUE;
    }

    *num_modifiers = 1;
    *modifiers = &modifier;
    return TRUE;
}

// DRI3 BuffersFromPixmap (1.2), and through it BufferFromPixmap (1.0): a client that draws into its pixmap on the
// GPU asks the server for the buffer behind it and imports that file descriptor itself, instead of the server handing
// it pixels. Mesa's GLX is the first client of this: without it glXBindTexImageEXT on a pixmap the client created
// from its own dma-buf (a decoded video frame, a camera frame) draws nothing, which is why a client-side shim used to
// upload those frames through the CPU in Chrome only. Only a pixmap imported from a client's file descriptor can be
// named this way: it is the buffer the client handed over, and the pixmap's LorieBuffer holds the reference.
static int lorieFdsFromPixmap(__unused ScreenPtr screen, PixmapPtr pixmap, int *fds, uint32_t *strides,
                              uint32_t *offsets, uint64_t *modifier) {
    LoriePixmapPriv *priv = exaGetPixmapDriverPrivate(pixmap);
    // XCopyArea is synchronous on EXA. Use the same already-signalled
    // release descriptor as glamor's glFinish path, never export the image.
    if (priv && priv->androidFrame) {
        fds[0] = open("/dev/null", O_RDONLY | O_CLOEXEC);
        if (fds[0] < 0) return 0;
        strides[0] = offsets[0] = 0;
        *modifier = 0x58443346ULL;
        return 1;
    }
    if (!priv || !priv->imported)
        return 0;

    int fd = LorieBuffer_dupFileDescriptor(priv->buffer, &strides[0], &offsets[0]);
    if (fd < 0)
        return 0;

    fds[0] = fd;
    // Imported as a raw fd: no modifier came with it, and the mapping is row-major (see loriePixmapFromFds).
    *modifier = DRM_FORMAT_MOD_INVALID;
    return 1;
}

// DRI3 Open: the GPU node a client is to render on. Without it dri3_screen.c answers every DRI3Open with BadMatch
// (lorieDri3Info had no .open), and then Mesa has no device for an X display at all: EGL says "Could not get DRI3
// device", GLX "does not appear to be DRI3 capable", and the client draws with llvmpipe; Chrome's GBMSupportX11 cannot
// create a native pixmap either, so its GPU process ends with "Could not find SharedImageBackingFactory" and is
// restarted, over and over. The X server runs inside the app, so it can open the phone's GPU node by name - the only
// device a phone has - and xdesk-libdrm (linux/hwvideo/libdrm-compat.c) makes it look like a render node to whoever
// gets the descriptor: Mesa's loader names it "kgsl" and finds kgsl_dri.so (freedreno over KGSL) or zink_dri.so (Zink
// over Turnip), never llvmpipe. A fresh open per request, so that a client has its own file description and nothing of
// the server's; both drawing paths (EXA, and glamor's import) take the same node, and nothing here draws on it.
static int lorieDri3Open(__unused ScreenPtr screen, __unused RRProviderPtr provider, int *fd) {
    // A Linux PC has a DRM node and nothing else; a phone has no /dev/dri at all, only the character device its GPU
    // driver is opened by. Mali is not a KGSL phone: it answered "mali" (see libdrm-compat.c) and its own DRI driver.
    static const char *const nodes[] = {"/dev/dri/renderD128", "/dev/kgsl-3d0", "/dev/mali0"};
    for (size_t i = 0; i < ARRAY_SIZE(nodes); i++) {
        int node = open(nodes[i], O_RDWR | O_CLOEXEC);
        if (node < 0)
            continue;
        static Bool announced = FALSE;
        if (!announced) {
            logBoth(INFO, "DRI3: clients get %s as their GPU node", nodes[i]);
            announced = TRUE;
        }
        *fd = node;
        return Success;
    }
    logBoth(WARN, "DRI3: no GPU node could be opened for a client");
    return BadMatch;
}

static dri3_screen_info_rec lorieDri3Info = {
        .version = 2,
        .open = lorieDri3Open,
        .fds_from_pixmap = lorieFdsFromPixmap,
        .pixmap_from_fds = loriePixmapFromFds,
        .get_formats = lorieGetFormats,
        .get_modifiers = lorieGetModifiers,
        .get_drawable_modifiers = FalseNoop
};

static GLboolean drawableSwapBuffers(unused ClientPtr client, unused __GLXdrawable * drawable) { return TRUE; }
static void drawableCopySubBuffer(unused __GLXdrawable * basePrivate, unused int x, unused int y, unused int w, unused int h) {}
static __GLXdrawable * createDrawable(unused ClientPtr client, __GLXscreen * screen, DrawablePtr pDraw,
                                      unused XID drawId, int type, XID glxDrawId, __GLXconfig * glxConfig) {
    __GLXdrawable *private = calloc(1, sizeof *private);
    if (private == NULL)
        return NULL;

    if (!__glXDrawableInit(private, screen, pDraw, type, glxDrawId, glxConfig)) {
        free(private);
        return NULL;
    }

    private->destroy = (void (*)(__GLXdrawable *)) free;
    private->swapBuffers = drawableSwapBuffers;
    private->copySubBuffer = drawableCopySubBuffer;

    return private;
}

static void glXDRIscreenDestroy(__GLXscreen *baseScreen) {
    free(baseScreen->GLXextensions);
    free(baseScreen->GLextensions);
    free(baseScreen->visuals);
    free(baseScreen);
}

static __GLXscreen *glXDRIscreenProbe(ScreenPtr pScreen) {
    __GLXscreen *screen;

    screen = calloc(1, sizeof *screen);
    if (screen == NULL)
        return NULL;

    screen->destroy = glXDRIscreenDestroy;
    screen->createDrawable = createDrawable;
    screen->pScreen = pScreen;
    screen->fbconfigs = configs;
    screen->glvnd = "mesa";

    __glXInitExtensionEnableBits(screen->glx_enable_bits);
    /* There is no real GLX support, but anyways swrast reports it. */
    __glXEnableExtension(screen->glx_enable_bits, "GLX_MESA_copy_sub_buffer");
    __glXEnableExtension(screen->glx_enable_bits, "GLX_EXT_no_config_context");
    __glXEnableExtension(screen->glx_enable_bits, "GLX_ARB_create_context");
    __glXEnableExtension(screen->glx_enable_bits, "GLX_ARB_create_context_no_error");
    __glXEnableExtension(screen->glx_enable_bits, "GLX_ARB_create_context_profile");
    __glXEnableExtension(screen->glx_enable_bits, "GLX_EXT_create_context_es_profile");
    __glXEnableExtension(screen->glx_enable_bits, "GLX_EXT_create_context_es2_profile");
    __glXEnableExtension(screen->glx_enable_bits, "GLX_EXT_framebuffer_sRGB");
    __glXEnableExtension(screen->glx_enable_bits, "GLX_ARB_fbconfig_float");
    __glXEnableExtension(screen->glx_enable_bits, "GLX_EXT_fbconfig_packed_float");
    __glXEnableExtension(screen->glx_enable_bits, "GLX_EXT_texture_from_pixmap");
    __glXScreenInit(screen, pScreen);

    return screen;
}

__GLXprovider __glXDRISWRastProvider = {
        glXDRIscreenProbe,
        "DRISWRAST",
        NULL
};
