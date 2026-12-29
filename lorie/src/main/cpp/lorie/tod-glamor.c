// From termux_on_dex by PietroCav501 (GPL-3.0, github.com/PietroCav501/termux_on_dex, x11/patch/termux-x11.patch),
// taken over unchanged into xdesx; see recipes/glamor.cmake. Its comments are in Italian.
// tod: collegamento tra glamor (composizione X con la GPU) e Android.
// Acceso solo con TERMUX_X11_GLAMOR=1: il server apre un suo contesto GLES 3 (EGL di Android, senza superficie)
// e glamor prende il posto di EXA, cioè del disegno con la CPU. Senza la variabile non cambia niente.
// Tappa 2a: la radice è una texture di glamor (non ancora l'AHardwareBuffer che l'app mostra).
// DRI3: le immagini dei client (Turnip: dma-buf LINEAR) sono mappate in memoria; da lì glamor le carica sulla GPU
// quando servono. Android non ha EGL_EXT_image_dma_buf_import, quindi una copia in un AHardwareBuffer resta
// l'unico modo di averle su una texture dell'EGL di Android (Adreno) - ma si fa solo per le immagini da cui
// qualcosa disegna davvero (todAggiungiCopie), non per ogni pixmap che un client crea.

#include <epoxy/egl.h>
#include <epoxy/gl.h>
#include <dix-config.h>
#include <android/log.h>
#include <errno.h>
#include <poll.h>
#include <stdlib.h>
#include <time.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/ioctl.h>
#include <sys/system_properties.h>
#include <fcntl.h>
#include <linux/dma-buf.h>
#include <android/hardware_buffer.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/time.h>
#ifndef DRM_FORMAT_MOD_LINEAR
#define DRM_FORMAT_MOD_LINEAR 0ULL
#endif
#ifndef DRM_FORMAT_MOD_INVALID
#define DRM_FORMAT_MOD_INVALID 0x00ffffffffffffffULL
#endif
#include "glamor_priv.h"
#include "buffer.h"
#include "gpu-guard.h"

void lorieUnregisterBuffer(LorieBuffer* buffer);

#define log(prio, ...) __android_log_print(ANDROID_LOG_ ## prio, "LorieNative", __VA_ARGS__)

// Attese della GPU con un limite: girano sotto il lucchetto condiviso con l'app, una GPU che non
// risponde non deve fermare tutto il server X (come il renderer, 100 ms e si prosegue).
#define TOD_ATTESA_GPU_NS 100000000LL

// xdesx: how long todScrivi waits for the client's GPU to be done with its dma-buf before reading it.
// DMA_BUF_IOCTL_SYNC waits for the writer's fences without a limit and this copy runs in the X server,
// under the lock it shares with the app: a client GPU that never signals must not stop the whole server
// (buffer.c bounds the same wait with the same number; past it the copy goes ahead, see todScrivi).
#define TOD_DMA_BUF_WAIT_MS 50

// xdesx: where a Present of a client's image spends its time (TERMUX_X11_MISURA=1, written with tod-misura):
// wall time of each step of todGlamorAggiorna, and of todGlamorPubblica, summed over 5 s
enum { TOD_ATTESA, TOD_SYNC, TOD_MEMCPY, TOD_FINE, TOD_COPIA_CPU, TOD_PUBBLICA, TOD_PUBBLICA_CPU, TOD_MOSTRA, TOD_PASSI };
static Bool todMisuraAttiva;
static uint64_t todPassoNs[TOD_PASSI], todPassoN[TOD_PASSI];
static uint64_t todAdesso(clockid_t c) {
    struct timespec t;
    clock_gettime(c, &t);
    return (uint64_t) t.tv_sec * 1000000000ull + t.tv_nsec;
}
#include "xdesx-idle.h"

static XdesxIdle desktopIdle;
static Bool desktopKeys, desktopSparse;
Bool xdesxBlit;

void xdesxDesktopKeyDown(void);
void xdesxDesktopKeyDown(void) {
    if (desktopKeys)
        xdesxKeyDown(&desktopIdle, todAdesso(CLOCK_MONOTONIC), desktopSparse);
}

void xdesxGraphicsFault(Bool copyFailure) {
    gpuTrip(copyFailure);
    desktopKeys = desktopSparse = FALSE;
    desktopIdle = (XdesxIdle){0};
    if (copyFailure) xdesxBlit = FALSE;
    log(WARN, "gpu3: %s failed, protected reads, blit=%d",
        copyFailure ? "copy" : "fence", xdesxBlit);
}

Bool xdesxIdleFence(void) {
    if (!desktopIdle.armed || !xdesxTakeIdle(&desktopIdle, todAdesso(CLOCK_MONOTONIC)))
        return FALSE;
    /* Do not attribute an earlier GL error to this fence. */
    if (glGetError() != GL_NO_ERROR) return FALSE;
    GLsync fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    if (fence) {
        glFlush();
        glWaitSync(fence, 0, GL_TIMEOUT_IGNORED);
        glDeleteSync(fence);
        if (glGetError() == GL_NO_ERROR) return TRUE;
    }
    xdesxGraphicsFault(FALSE);
    return FALSE;
}

static void configureDesktopSync(void) {
    const char *renderer = (const char *)glGetString(GL_RENDERER);
    const char *version = (const char *)glGetString(GL_VERSION);
    const char *mode = getenv("XDESX_GLAMOR_SYNC");
    int caps = gpuStart(renderer, version, epoxy_gl_version());
    Bool idle = mode && !strcmp(mode, "idle");
    Bool sparse = mode && !strcmp(mode, "sparse");
    desktopIdle = (XdesxIdle){0};
    xdesxBlit = (caps & 1) && (idle || sparse || (mode && !strcmp(mode, "copy")));
    desktopKeys = xdesxBlit && (caps & 2) && (idle || sparse);
    desktopSparse = desktopKeys && sparse;
    log(INFO, "xdesx: blit=%d idle-fence=%d sparse=%d", xdesxBlit, desktopKeys, desktopSparse);
}

// Keep profiling clocks off the normal Present path. The GPU timeout still uses todAdesso directly.
static uint64_t todInizioPasso(clockid_t clock) {
    return todMisuraAttiva ? todAdesso(clock) : 0;
}

static uint64_t todFinePasso(int i, uint64_t inizio, clockid_t clock) {
    if (!todMisuraAttiva)
        return 0;
    uint64_t fine = todAdesso(clock);
    todPassoNs[i] += fine - inizio;
    todPassoN[i]++;
    return fine;
}

void todGlamorMisura(uint64_t muro) {
    static const char *nomi[TOD_PASSI] = { "waiting for the GPU to be done with the copy", "dma-buf sync start", "memcpy",
                                           "sync end + swap", "the whole step, CPU time",
                                           "root to a vetrina, X thread wall time (queue the blit; one vetrina: also the wait)",
                                           "root to a vetrina, X thread CPU time",
                                           "root to a vetrina, blit queued to shown (GPU done)" };
    for (int i = 0; i < TOD_PASSI; i++) {
        if (todPassoN[i])
            log(INFO, "tod-misura:   present step %s: %.1f%% of the time, %llu times, %.0f us each", nomi[i],
                100.0 * todPassoNs[i] / muro, (unsigned long long) todPassoN[i], todPassoNs[i] / 1000.0 / todPassoN[i]);
        todPassoNs[i] = todPassoN[i] = 0;
    }
}

static EGLDisplay todDpy = EGL_NO_DISPLAY;
static EGLContext todCtx = EGL_NO_CONTEXT;
static Bool todNativeFence;
/** Il lato più grande che glamor può disegnare in un fbo: oltre, la radice non si crea (FatalError). */
static GLint todMaxLato = 0;

Bool todGlamorAttivo(void);

int todGlamorMaxLato(void) {
    return todGlamorAttivo() && todMaxLato > 0 ? todMaxLato : 32767;
}

// DRI3: ogni immagine importata (dma-buf lineare di Turnip) è mappata in memoria. Con glamor:
//  - le copie in AHardwareBuffer si creano quando qualcosa disegna dall'immagine (todAggiungiCopie: al primo
//    Present della pixmap), non quando la pixmap nasce: un client che la crea solo per legarla come texture
//    (Chrome: una pixmap per fotogramma decodificato, mai compositata dal server) non ne paga nessuna;
//  - ripiego, o con TERMUX_X11_GLAMOR_COPIA=1: immagine in memoria per tutta la sua vita, che glamor carica da sé
//    a ogni uso (lento se poi la si disegna davvero).
// (Android non ha EGL_EXT_image_dma_buf_import, e Adreno rifiuta texture su memoria di Turnip importata con
// GL_EXT_memory_object_fd: provato il 29 ottobre, and again by xdesx on 17 November.)
// xdesx: the copy is in two AHardwareBuffers, written in turn. They are uncached (CPU_WRITE_RARELY) and stay
// locked from allocation to the end, so a Present costs no lock, unlock or cache maintenance; the GPU may
// still be reading the buffer about to be written, so each one gets a fence when the image moves to the
// other, and the next write into it waits for that fence, not for the whole GPU (glFinish). Measured on
// 17 November, glmark2 in a window: 316 with lock, unlock and glFinish each frame, EXA 381, about 650 like
// this. One buffer, if the second can not be had: written after a glFinish.
typedef struct {
    AHardwareBuffer *ahb;
    EGLImageKHR img;
    GLuint tex;             // owned by glamor's fbo while this copy is the one shown, by us otherwise
    char *dati;             // the AHardwareBuffer, locked for writing all its life
    uint32_t passo;         // its pixels per row
    EGLSyncKHR fine;        // signalled when the GPU is done with what was queued while this copy was shown
} TodCopia;

// xdesx: a vetrina, the root as the app shows it (see todGlamorCreaRadice)
typedef struct {
    LorieBuffer *lorie;     // owns its AHardwareBuffer, registered with the app under its id
    EGLImageKHR img;
    GLuint tex, fb;
    RegionRec manca;        // the root's damage this vetrina has not received yet (buffer age)
} TodVetrina;

typedef struct {
    TodVetrina v[2];
    int n;                  // 2, or 1 (TERMUX_X11_GLAMOR_VETRINE=1, or the second could not be had)
    int mostrata;           // the one the app is told to show (rootWindowTextureID), -1 none yet
    int inVolo;             // -1, or the one blitted into and not shown yet
    EGLSyncKHR fine;        // signalled when the blit into inVolo is done (EGL_NO_SYNC_KHR: done)
    uint64_t blitNs;        // when that blit was queued
} TodRadice;

typedef struct {
    void *mappa;
    size_t lunghezza;
    char *dati;             // inizio dell'immagine nella mappa
    CARD32 passo;           // byte per riga nel dma-buf
    int fd;                 // il dma-buf (per DMA_BUF_IOCTL_SYNC), -1 se non c'è
    Bool syncScaduto;       // xdesx: the bounded wait for the client's GPU expired once, and was logged
    TodCopia copia[2];      // xdesx: the GPU's copies of a client's image
    int copie, mostrata;    // how many copies (0: none, the image is in memory), which one glamor uses
    AHardwareBuffer *ahb;   // an Android producer's frame (importAndroidFrame)
    EGLImageKHR img;
    TodRadice *radice;      // solo la radice: le sue vetrine
} TodMappa;
static DevPrivateKeyRec todMappaKey;
static TodRadice *todRadiceAttuale;   // the newest root's, registered with the app
static DestroyPixmapProcPtr todDestroyPixmapOrig;

static TodMappa *todMappa(PixmapPtr pixmap) {
    return dixGetPrivateAddr(&pixmap->devPrivates, &todMappaKey);
}

// GL names only with the server's context current (conGl)
static void todLiberaRadice(TodRadice *r, int conGl) {
    if (todRadiceAttuale == r)
        todRadiceAttuale = NULL;
    if (r->fine != EGL_NO_SYNC_KHR)
        eglDestroySyncKHR(todDpy, r->fine);
    for (int i = 0; i < r->n; i++) {
        TodVetrina *v = &r->v[i];
        if (conGl) {
            glDeleteFramebuffers(1, &v->fb);
            glDeleteTextures(1, &v->tex);
        }
        eglDestroyImageKHR(todDpy, v->img);
        // Come la distruzione di EXA: l'app lascia il buffer della radice vecchia (audit: uno per ogni ridimensionamento)
        lorieUnregisterBuffer(v->lorie);
        LorieBuffer_release(v->lorie);
        RegionUninit(&v->manca);
    }
    free(r);
}

// Frees a copy; its texture too unless glamor has it (conTex 0)
static void todLiberaCopia(TodCopia *c, int conTex) {
    if (c->fine != EGL_NO_SYNC_KHR)
        eglDestroySyncKHR(todDpy, c->fine);
    if (conTex && c->tex)
        glDeleteTextures(1, &c->tex);
    if (c->img)
        eglDestroyImageKHR(todDpy, c->img);
    if (c->ahb) {
        if (c->dati)
            AHardwareBuffer_unlock(c->ahb, NULL);
        AHardwareBuffer_release(c->ahb);
    }
    memset(c, 0, sizeof(*c));
    c->fine = EGL_NO_SYNC_KHR;
}

static Bool todDestroyPixmap(PixmapPtr pixmap) {
    ScreenPtr screen = pixmap->drawable.pScreen;
    TodMappa m = *todMappa(pixmap);
    Bool ultima = pixmap->refcnt == 1, r;
    // No glFinish for an Android frame: the EGLImage keeps its buffer alive while the GPU still reads it, and
    // the producer learns when it may write again from todGlamorFdsFromPixmap
    screen->DestroyPixmap = todDestroyPixmapOrig;
    r = screen->DestroyPixmap(pixmap);
    todDestroyPixmapOrig = screen->DestroyPixmap;
    screen->DestroyPixmap = todDestroyPixmap;
    if (!ultima)
        return r;
    if (m.radice || m.copie)
        glamor_make_current(glamor_get_screen_private(screen));
    if (m.radice)
        todLiberaRadice(m.radice, 1);
    // glamor has just deleted the shown copy's texture with its fbo
    for (int i = 0; i < m.copie; i++)
        todLiberaCopia(&m.copia[i], i != m.mostrata);
    if (m.img)
        eglDestroyImageKHR(todDpy, m.img);
    if (m.ahb)
        AHardwareBuffer_release(m.ahb);
    if (m.mappa)
        munmap(m.mappa, m.lunghezza);
    if (m.fd > 0)
        close(m.fd);
    return r;
}

// An uncached AHardwareBuffer the size of the image, locked for writing, with its texture
static Bool todNuovaCopia(TodCopia *c, int larghezza, int altezza) {
    static const EGLint attr[] = { EGL_IMAGE_PRESERVED_KHR, EGL_TRUE, EGL_NONE };
    AHardwareBuffer_Desc d = { .width = larghezza, .height = altezza, .layers = 1,
                               .format = AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM,
                               .usage = AHARDWAREBUFFER_USAGE_CPU_WRITE_RARELY | AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE };
    GLint err;

    memset(c, 0, sizeof(*c));
    c->fine = EGL_NO_SYNC_KHR;
    // l'immagine del client è BGRA in memoria: AHardwareBuffer RGBA8 e canali B/R scambiati in lettura
    if (AHardwareBuffer_allocate(&d, &c->ahb) || !c->ahb) {
        log(ERROR, "tod-glamor: AHardwareBuffer %ux%u non allocato", larghezza, altezza);
        c->ahb = NULL;
        return FALSE;
    }
    AHardwareBuffer_describe(c->ahb, &d);
    c->passo = d.stride;
    if (AHardwareBuffer_lock(c->ahb, AHARDWAREBUFFER_USAGE_CPU_WRITE_RARELY, -1, NULL, (void **) &c->dati) || !c->dati) {
        log(ERROR, "tod-glamor: AHardwareBuffer %ux%u non bloccato", larghezza, altezza);
        c->dati = NULL;
        goto fallito;
    }
    while (glGetError() != GL_NO_ERROR) ;
    c->img = eglCreateImageKHR(todDpy, EGL_NO_CONTEXT, EGL_NATIVE_BUFFER_ANDROID, eglGetNativeClientBufferANDROID(c->ahb), attr);
    if (!c->img) {
        log(ERROR, "tod-glamor: EGLImage non creata (0x%x)", eglGetError());
        goto fallito;
    }
    glGenTextures(1, &c->tex);
    glBindTexture(GL_TEXTURE_2D, c->tex);
    glEGLImageTargetTexture2DOES(GL_TEXTURE_2D, c->img);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_R, GL_BLUE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_B, GL_RED);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    if ((err = glGetError()) != GL_NO_ERROR) {
        log(ERROR, "tod-glamor: texture sull'AHardwareBuffer non riuscita (0x%x)", err);
        goto fallito;
    }
    return TRUE;

fallito:
    todLiberaCopia(c, 1);
    return FALSE;
}

// Waits, but not without a limit, for the client's GPU: poll() on the dma-buf tells whether its writers are done
// (POLLIN), and the ioctl that would wait for the same fences itself has no bound. False: still busy after
// TOD_DMA_BUF_WAIT_MS, and the caller reads anyway - the frame may be one that is still being drawn (a torn frame,
// as before the sync was added) rather than the server stopped for good.
static Bool todAspettaDmaBuf(int fd) {
    struct pollfd pfd = { .fd = fd, .events = POLLIN };
    int ret;
    do {
        ret = poll(&pfd, 1, TOD_DMA_BUF_WAIT_MS);
    } while (ret == -1 && errno == EINTR);
    return ret > 0;
}

// The client's image into a copy, all of it (see todGlamorAggiorna)
static void todScrivi(TodMappa *m, TodCopia *c, int larghezza, int altezza, uint64_t *t) {
    struct dma_buf_sync s = { DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ };
    // la GPU del client potrebbe non aver finito di disegnare nel dma-buf: si aspetta (sincronizzazione implicita)
    Bool sync = m->fd > 0;
    if (sync && !todAspettaDmaBuf(m->fd)) {
        if (!m->syncScaduto) {
            m->syncScaduto = TRUE;
            log(ERROR, "tod-glamor: la GPU del client non ha finito con il dma-buf entro %d ms, si copia lo stesso "
                       "(senza DMA_BUF_SYNC: il fotogramma può essere a metà)", TOD_DMA_BUF_WAIT_MS);
        }
        sync = FALSE;
    }
    if (sync)
        ioctl(m->fd, DMA_BUF_IOCTL_SYNC, &s);
    *t = todFinePasso(TOD_SYNC, *t, CLOCK_MONOTONIC);
    for (int y = 0; y < altezza; y++)
        memcpy(c->dati + (size_t) y * c->passo * 4, m->dati + (size_t) y * m->passo, (size_t) larghezza * 4);
    *t = todFinePasso(TOD_MEMCPY, *t, CLOCK_MONOTONIC);
    if (sync) {
        s.flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ;
        ioctl(m->fd, DMA_BUF_IOCTL_SYNC, &s);
    }
}

// Dal gancio di Present (lorieTryScheduleGpuCopy), prima che il contenuto dell'immagine venga usato.
// Si copia sempre l'immagine intera, non solo la zona dichiarata nel Present: i client (Chromium/Electron,
// Mesa) usano 2-3 buffer a turno e in ognuno ridisegnano ciò che è cambiato dall'ultima volta che hanno usato
// QUEL buffer, più di quanto dichiarano (29 ottobre: in un'app Electron ricomparivano pezzi di fotogrammi vecchi).
// xdesx: written into the copy glamor is not using, which then becomes the one it uses.
static Bool todAggiungiCopie(PixmapPtr pixmap);   // defined below: the copies an image gets when it is first drawn
void todGlamorAggiorna(PixmapPtr pixmap, RegionPtr zona) {
    TodMappa *m = todMappa(pixmap);
    glamor_pixmap_private *priv;
    int w = pixmap->drawable.width, h = pixmap->drawable.height;
    uint64_t t, cpu;
    TodCopia *vecchia, *nuova;
    (void) zona;

    // xdesx: an image imported from a client's dma-buf carries no copies until something draws from it (see
    // todImportaAhb). This is that moment - a Present copies out of it - and from here on it is an ordinarily
    // imported image whose copies todGlamorAggiorna keeps up to date. An image nothing ever draws from (Chrome's
    // per-frame video pixmaps) never gets here, and its 8 MB a frame are never copied. The copy just written is
    // already the one glamor's fbo points at, so this Present needs no second one.
    if (!m->copie) {
        todAggiungiCopie(pixmap);
        return;
    }
    priv = glamor_get_pixmap_private(pixmap);
    if (!m->copie || !priv || !priv->fbo)
        return;
    t = todInizioPasso(CLOCK_MONOTONIC);
    cpu = todInizioPasso(CLOCK_THREAD_CPUTIME_ID);
    glamor_make_current(glamor_get_screen_private(pixmap->drawable.pScreen));
    vecchia = &m->copia[m->mostrata];
    if (m->copie == 1) {
        // one copy: the GPU may still be reading it
        glFinish();
        t = todFinePasso(TOD_ATTESA, t, CLOCK_MONOTONIC);
        todScrivi(m, vecchia, w, h, &t);
        todFinePasso(TOD_FINE, t, CLOCK_MONOTONIC);
    } else {
        nuova = &m->copia[1 - m->mostrata];
        if (nuova->fine != EGL_NO_SYNC_KHR) {
            // Il tempo è limitato: questa attesa avviene sotto il lucchetto del server, una GPU
            // bloccata lo fermerebbe per sempre. Scaduto il tempo si scrive lo stesso, come fa il
            // percorso di ripiego senza fence.
            static int scadute;
            if (eglClientWaitSyncKHR(todDpy, nuova->fine, EGL_SYNC_FLUSH_COMMANDS_BIT_KHR, TOD_ATTESA_GPU_NS) == EGL_TIMEOUT_EXPIRED_KHR &&
                scadute++ < 5)
                log(ERROR, "tod-glamor: la GPU non ha finito con la copia entro 100 ms, si scrive lo stesso");
            eglDestroySyncKHR(todDpy, nuova->fine);
            nuova->fine = EGL_NO_SYNC_KHR;
        } else
            glFinish();   // no fence was had: the old way
        t = todFinePasso(TOD_ATTESA, t, CLOCK_MONOTONIC);
        todScrivi(m, nuova, w, h, &t);
        // what glamor queued so far may read the old copy: a fence for it, before it is written again
        vecchia->fine = eglCreateSyncKHR(todDpy, EGL_SYNC_FENCE_KHR, NULL);
        glFlush();
        priv->fbo->tex = nuova->tex;
        if (priv->fbo->fb) {
            glBindFramebuffer(GL_FRAMEBUFFER, priv->fbo->fb);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, nuova->tex, 0);
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
        }
        m->mostrata = 1 - m->mostrata;
        todFinePasso(TOD_FINE, t, CLOCK_MONOTONIC);
    }
    todFinePasso(TOD_COPIA_CPU, cpu, CLOCK_THREAD_CPUTIME_ID);
}

// Whether the copies in AHardwareBuffer can be had on this device: -1 to be tried, 0 no (once refused, every later
// image stays in memory and glamor uploads it - the slow path - with one line in the log, not one per frame)
static int todCopiaStato = -1;

// The copies an image is given the first time something draws from it: two AHardwareBuffers of its size, each with
// its EGLImage and texture, alternating. FALSE: none (the pixmap keeps glamor's own upload path).
static Bool todNuoveCopie(TodMappa *m, int larghezza, int altezza) {
    if (todCopiaStato == 0)
        return FALSE;
    if (!todNuovaCopia(&m->copia[0], larghezza, altezza)) {
        todCopiaStato = 0;
        log(ERROR, "tod-glamor: AHardwareBuffer per una copia non avuto: le immagini dei client restano in memoria "
                   "(glamor le carica da sé, più lento) per questo server");
        return FALSE;
    }
    m->copie = 1;
    if (todNuovaCopia(&m->copia[1], larghezza, altezza))
        m->copie = 2;
    m->mostrata = 0;
    return TRUE;
}

// xdesx 0.6.0-beta.15: an image imported from a client's dma-buf is imported *when it is drawn*, not when the pixmap
// is created. Chrome asks for a pixmap for every frame it decodes (49 VA surfaces, one X pixmap per dma-buf) and
// only ever binds it as a texture in its own process; this server never composites from it. Importing it eagerly
// cost two AHardwareBuffers, two EGLImages and a full-frame memcpy (8 MB at 1080p) per frame, in the app's process,
// for pixels nothing here read - and 16 MB of GPU memory per pixmap alive. The pixmap is now the client's own
// mapped memory (glamor's CPU path, as good as an unimported image) and todAggiungiCopie gives it the copies the
// first time a Present actually copies out of it. TERMUX_X11_GLAMOR_EAGER=1 imports at creation, as before, to
// compare the two on one build.
static Bool todCopiaSubito(void) {
    const char *e = getenv("TERMUX_X11_GLAMOR_EAGER");
    return e && !strcmp(e, "1");
}

static PixmapPtr todImportaAhb(ScreenPtr screen, TodMappa *m, CARD16 width, CARD16 height, CARD8 depth) {
    PixmapPtr pixmap = NullPixmap;
    glamor_pixmap_fbo *fbo;
    uint64_t t;

    if (!todCopiaSubito())
        return NullPixmap;
    glamor_make_current(glamor_get_screen_private(screen));
    if (!todNuoveCopie(m, width, height))
        goto fallito;
    t = todInizioPasso(CLOCK_MONOTONIC);
    todScrivi(m, &m->copia[0], width, height, &t);
    pixmap = glamor_create_pixmap(screen, width, height, depth, GLAMOR_CREATE_PIXMAP_NO_TEXTURE);
    if (!pixmap) {
        log(ERROR, "tod-glamor: glamor non crea un pixmap %ux%u a %d bit", width, height, depth);
        goto fallito;
    }
    glamor_set_pixmap_type(pixmap, GLAMOR_TEXTURE_DRM);
    if (!(fbo = glamor_create_fbo_from_tex(glamor_get_screen_private(screen), pixmap, width, height, m->copia[0].tex, 0))) {
        log(ERROR, "tod-glamor: glamor non accetta la texture");
        goto fallito;
    }
    glamor_pixmap_attach_fbo(pixmap, fbo);   // copia[0].tex is now glamor's, as mostrata says
    *todMappa(pixmap) = *m;
    return pixmap;

fallito:
    if (pixmap)
        screen->DestroyPixmap(pixmap);   // la mappa resta al chiamante: qui m non è ancora dell'immagine
    for (int i = 0; i < 2; i++)
        todLiberaCopia(&m->copia[i], 1);
    m->copie = 0;
    return NullPixmap;
}

// xdesx: the first draw out of a client's image gives it the GPU copies (see todImportaAhb's comment). It is called
// from the Present hook, before glamor copies from the pixmap, so from here on the pixmap's texture is an
// AHardwareBuffer holding the frame, exactly as an eagerly imported one. FALSE: nothing changed, the pixmap keeps
// the memory glamor uploads from - correct, just slower - and todGlamorAggiorna does nothing.
static Bool todAggiungiCopie(PixmapPtr pixmap) {
    static int subito = -1;   // -1 da leggere, 0 copie mai, 1 copie al primo disegno
    ScreenPtr screen = pixmap->drawable.pScreen;
    TodMappa *m = todMappa(pixmap);
    glamor_pixmap_fbo *fbo = NULL;
    int w = pixmap->drawable.width, h = pixmap->drawable.height;
    uint64_t t;
    static unsigned fatte;

    if (subito < 0) {
        const char *e = getenv("TERMUX_X11_GLAMOR_COPIA");
        subito = e && !strcmp(e, "1");
    }
    if (subito || m->copie || !m->mappa || m->radice || m->ahb)
        return FALSE;
    if (todCopiaStato == 0)
        return FALSE;
    glamor_make_current(glamor_get_screen_private(screen));
    if (!todNuoveCopie(m, w, h))
        return FALSE;
    t = todInizioPasso(CLOCK_MONOTONIC);
    todScrivi(m, &m->copia[0], w, h, &t);
    // The fbo first: if it can not be made, the pixmap keeps the one it has and nothing is lost
    if (!(fbo = glamor_create_fbo_from_tex(glamor_get_screen_private(screen), pixmap, w, h, m->copia[0].tex, 0))) {
        log(ERROR, "tod-glamor: glamor non accetta la texture della copia, l'immagine resta in memoria");
        goto fallito;
    }
    glamor_pixmap_destroy_fbo(pixmap);   // glamor's own upload of the image, not needed any more
    glamor_set_pixmap_type(pixmap, GLAMOR_TEXTURE_DRM);
    glamor_pixmap_attach_fbo(pixmap, fbo);   // copia[0].tex is now glamor's
    if (fatte++ < 3)
        log(INFO, "tod-glamor: copie GPU di un'immagine del client create al primo disegno (%dx%d, %d copie)", w, h, m->copie);
    return TRUE;

fallito:
    if (fbo)
        glamor_destroy_fbo(glamor_get_screen_private(screen), fbo);
    for (int i = 0; i < 2; i++)
        todLiberaCopia(&m->copia[i], fbo == NULL);   // fbo NULL: their textures are still ours
    m->copie = 0;
    m->mostrata = 0;
    return FALSE;
}

// An Android producer sends a complete AHardwareBuffer handle on this connected Unix socket.
static PixmapPtr importAndroidFrame(ScreenPtr screen, int fd, CARD16 w, CARD16 h, CARD8 depth, uint64_t modifier) {
    struct ucred peer;
    socklen_t length = sizeof(peer);
    struct timeval timeout = { .tv_usec = 100000 };
    if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &peer, &length) || peer.uid != getuid() ||
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)))
        return NullPixmap;
    AHardwareBuffer *buffer = NULL;
    if (AHardwareBuffer_recvHandleFromUnixSocket(fd, &buffer) || !buffer)
        return NullPixmap;
    AHardwareBuffer_Desc desc;
    AHardwareBuffer_describe(buffer, &desc);
    EGLImageKHR image = EGL_NO_IMAGE_KHR;
    GLuint texture = 0;
    PixmapPtr pixmap = NullPixmap;
    // 0x58443335 carries native HAL_PIXEL_FORMAT_BGRA_8888. EGL imports
    // both native formats with their logical channel order already applied.
    const uint32_t expected_format = modifier == 0x58443335ULL ? 5 : AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM;
    if (desc.width != w || desc.height != h || desc.layers != 1 ||
        desc.format != expected_format ||
        !(desc.usage & AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE) ||
        (desc.usage & AHARDWAREBUFFER_USAGE_PROTECTED_CONTENT))
        goto fail;

    glamor_make_current(glamor_get_screen_private(screen));
    const EGLint attrs[] = { EGL_IMAGE_PRESERVED_KHR, EGL_TRUE, EGL_NONE };
    image = eglCreateImageKHR(todDpy, EGL_NO_CONTEXT, EGL_NATIVE_BUFFER_ANDROID,
                              eglGetNativeClientBufferANDROID(buffer), attrs);
    if (!image) goto fail;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glEGLImageTargetTexture2DOES(GL_TEXTURE_2D, image);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    if (modifier == 0x58443334ULL) {
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_R, GL_BLUE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_B, GL_RED);
    }
    if (glGetError() != GL_NO_ERROR) goto fail;
    pixmap = glamor_create_pixmap(screen, w, h, depth, GLAMOR_CREATE_PIXMAP_NO_TEXTURE);
    if (!pixmap) goto fail;
    glamor_set_pixmap_type(pixmap, GLAMOR_TEXTURE_DRM);
    glamor_pixmap_fbo *fbo = glamor_create_fbo_from_tex(glamor_get_screen_private(screen), pixmap, w, h, texture, 0);
    if (!fbo) goto fail;
    glamor_pixmap_attach_fbo(pixmap, fbo);
    todMappa(pixmap)->img = image;
    todMappa(pixmap)->ahb = buffer;
    static unsigned imports;
    if ((++imports % 120) == 1)
        log(INFO, "android-window: direct EGLImage import #%u (%ux%u)", imports, w, h);
    return pixmap;
fail:
    if (pixmap) screen->DestroyPixmap(pixmap);
    if (texture) glDeleteTextures(1, &texture);
    if (image) eglDestroyImageKHR(todDpy, image);
    AHardwareBuffer_release(buffer);
    return NullPixmap;
}

// xdesx: DRI3 BuffersFromPixmap, which with glamor is asked for two different things.
//  - an Android producer's frame answers a sync_file (modifier XD3F) instead of the buffer. It signals when the GPU
//    has done everything queued so far, so the window client gives the frame back to ImageReader only after X's reads
//    of it, and the X thread does not wait (it used to glFinish);
//  - any other image a client handed the server (a decoded video frame, a camera frame: a dma-buf in linear memory)
//    answers that dma-buf, the one the client drew. Its buffer is what the client imports to sample it on its own
//    GPU - Mesa's GLX does that for glXBindTexImageEXT - and it is not the copies glamor composites with (todScrivi).
int todGlamorFdsFromPixmap(ScreenPtr screen, PixmapPtr pixmap, int *fds, uint32_t *strides, uint32_t *offsets,
                           uint64_t *modifier) {
    static const EGLint attr[] = { EGL_SYNC_NATIVE_FENCE_FD_ANDROID, EGL_NO_NATIVE_FENCE_FD_ANDROID, EGL_NONE };
    EGLSyncKHR sync;
    TodMappa *m;
    int fd = -1;

    if (!todGlamorAttivo())
        return 0;
    m = todMappa(pixmap);
    if (!m->ahb) {
        if (m->fd < 0 || m->radice || m->passo < (uint32_t) pixmap->drawable.width * 4)
            return 0;
        if ((fd = fcntl(m->fd, F_DUPFD_CLOEXEC, 3)) < 0)
            return 0;
        fds[0] = fd;
        strides[0] = m->passo;
        offsets[0] = (uint32_t) (m->dati - (char *) m->mappa);
        *modifier = DRM_FORMAT_MOD_INVALID;   // a raw fd came in with no modifier, in row order
        return 1;
    }
    glamor_make_current(glamor_get_screen_private(screen));
    sync = eglCreateSyncKHR(todDpy, EGL_SYNC_NATIVE_FENCE_ANDROID, attr);
    glFlush();   // the fence's fd exists once it is flushed
    if (sync != EGL_NO_SYNC_KHR) {
        fd = eglDupNativeFenceFDANDROID(todDpy, sync);
        eglDestroySyncKHR(todDpy, sync);
    }
    if (fd < 0) {
        if (desktopKeys) xdesxGraphicsFault(FALSE);
        log(ERROR, "android-window: no native fence (0x%x), glFinish", eglGetError());
        glFinish();
        fd = open("/dev/null", O_RDONLY | O_CLOEXEC);   // always readable: already done
        if (fd < 0)
            return 0;
    }
    fds[0] = fd;
    strides[0] = offsets[0] = 0;
    if (gpuBootPending) gpuReady();
    if (desktopKeys) xdesxExported(&desktopIdle, todAdesso(CLOCK_MONOTONIC));
    *modifier = 0x58443346ULL;
    return 1;
}

PixmapPtr todGlamorPixmapFromFds(ScreenPtr screen, CARD8 num_fds, const int *fds, CARD16 width, CARD16 height,
                                 const CARD32 *strides, const CARD32 *offsets, CARD8 depth, CARD8 bpp, CARD64 modifier) {
    const CARD64 RAW_MMAPPABLE_FD = 1274;
    // Chrome's native pixmap handle has no modifier to give and fills the field with ones
    // (gl::NativePixmapHandle::kInvalidModifier, ANGLE's and Chrome's), which is not DRM's 56-bit
    // DRM_FORMAT_MOD_INVALID: a frame that names no modifier is a linear one, which is what the rest of this function
    // assumes anyway. Chrome asks for a pixmap of every frame it decodes, so refusing this refused the whole path.
    const CARD64 NO_MODIFIER = ~0ULL;
    TodMappa m = { 0 };
    PixmapPtr pixmap;

    if (modifier == 0x58443333ULL || modifier == 0x58443334ULL || modifier == 0x58443335ULL) {
        if (num_fds != 1 || (depth != 24 && depth != 32) || bpp != 32 || offsets[0] || !width || !height) {
            log(ERROR, "tod-glamor: DRI3 rifiutato (frame Android: %d fd, %d bit, bpp %d, offset %u, %ux%u)",
                num_fds, depth, bpp, offsets[0], width, height);
            return NullPixmap;
        }
        return importAndroidFrame(screen, fds[0], width, height, depth, modifier);
    }
    if (modifier == NO_MODIFIER)
        modifier = DRM_FORMAT_MOD_LINEAR;
    if (num_fds != 1 || (modifier != DRM_FORMAT_MOD_INVALID && modifier != DRM_FORMAT_MOD_LINEAR &&
                         modifier != RAW_MMAPPABLE_FD)) {
        // One line for the refusal, with everything the caller did send: a client asking again is not readable
        // otherwise, and this is the line that was missing when every import was refused and nothing said why.
        log(ERROR, "tod-glamor: DRI3 rifiutato (%d fd, modifier %llu, %ux%u a %d bit, bpp %d, passo %u, offset %u)",
            num_fds, (unsigned long long) modifier, width, height, depth, bpp, strides[0], offsets[0]);
        return NullPixmap;
    }
    // todScrivi copia width*4 byte per riga: un'immagine a 16 bit o un passo più corto leggerebbe
    // oltre la mappa, e una dimensione che va in overflow darebbe una mappa più corta delle righe.
    if (bpp != 32 || strides[0] < (CARD32) width * 4 ||
        __builtin_mul_overflow((size_t) strides[0], (size_t) height, &m.lunghezza) ||
        __builtin_add_overflow(m.lunghezza, (size_t) offsets[0], &m.lunghezza)) {
        log(ERROR, "tod-glamor: DRI3 rifiutato (bpp %d, passo %u per larghezza %d, %u righe, offset %u)",
            bpp, strides[0], width, height, offsets[0]);
        return NullPixmap;
    }
    m.mappa = mmap(NULL, m.lunghezza, PROT_READ | PROT_WRITE, MAP_SHARED, fds[0], 0);
    if (m.mappa == MAP_FAILED) {
        log(ERROR, "tod-glamor: DRI3 mmap non riuscito: %s", strerror(errno));
        return NullPixmap;
    }
    m.dati = (char *) m.mappa + offsets[0];
    m.passo = strides[0];
    m.fd = fcntl(fds[0], F_DUPFD_CLOEXEC, 3);
    if ((pixmap = todImportaAhb(screen, &m, width, height, depth)))
        return pixmap;
    // xdesx 0.6.0-beta.15: this is the ordinary import, not a fallback. The pixmap is the client's own mapped
    // dma-buf; the AHardwareBuffer copies are built the first time something draws from it (todAggiungiCopie), so a
    // client that only binds the pixmap as a texture - Chrome's video frames - never makes the server copy it at all.
    pixmap = screen->CreatePixmap(screen, 0, 0, depth, GLAMOR_CREATE_PIXMAP_CPU);
    if (!pixmap || !screen->ModifyPixmapHeader(pixmap, width, height, depth, bpp, strides[0], m.dati)) {
        log(ERROR, "tod-glamor: DRI3 rifiutato (nessun pixmap per l'immagine in memoria, %ux%u a %d bit)",
            width, height, depth);
        if (pixmap)
            screen->DestroyPixmap(pixmap);
        if (m.fd > 0)
            close(m.fd);
        munmap(m.mappa, m.lunghezza);
        return NullPixmap;
    }
    {
        static unsigned inMemoria;
        if (!inMemoria++)
            log(INFO, "tod-glamor: DRI3: un'immagine del client resta nella sua memoria finché qualcosa non la disegna "
                      "(%ux%u; le copie AHardwareBuffer arrivano al primo Present)", width, height);
    }
    *todMappa(pixmap) = m;
    return pixmap;
}

// The newest root's vetrina i, NULL if it has none: the app is given both
struct LorieBuffer *todGlamorVetrina(int i) {
    return todRadiceAttuale && i < todRadiceAttuale->n ? todRadiceAttuale->v[i].lorie : NULL;
}

// What a vetrina is allocated for: the GPU draws the root into it (glamor's fbo blitted in) and samples it back as a
// texture (the app's renderer). Nothing reads it through the CPU - no lock, no map: a lock asks for the usage bits the
// buffer was allocated with, and no path asks for these. The two CPU bits that used to be here are what keeps gralloc
// from giving a buffer a compressed layout (UBWC on Adreno), so they cost the two full-screen passes at 2560x1600 a
// linear buffer's bandwidth for nothing (round 113's item 4). TERMUX_X11_VETRINA_CPU=1 allocates them as before, the
// A/B on one build; TERMUX_X11_MISURA=1's "root to a vetrina" lines are where the difference would show.
static uint64_t todUsoVetrina(void) {
    static int cpu = -1;
    if (cpu < 0) {
        const char *e = getenv("TERMUX_X11_VETRINA_CPU");
        cpu = e && !strcmp(e, "1");
        log(INFO, "tod-glamor: vetrina %s", cpu ? "with the CPU usage bits (TERMUX_X11_VETRINA_CPU=1)"
                                                : "GPU only: gralloc may give it a compressed layout");
    }
    return AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE | AHARDWAREBUFFER_USAGE_GPU_COLOR_OUTPUT |
           (cpu ? AHARDWAREBUFFER_USAGE_CPU_READ_RARELY | AHARDWAREBUFFER_USAGE_CPU_WRITE_RARELY : 0);
}

// A BGRA AHardwareBuffer the size of the root that the GPU draws into, with its EGLImage, texture and framebuffer
static Bool todNuovaVetrina(TodVetrina *v, int width, int height) {
    static const EGLint attr[] = { EGL_IMAGE_PRESERVED_KHR, EGL_TRUE, EGL_NONE };
    AHardwareBuffer_Desc d = { .width = width, .height = height, .layers = 1,
                               .format = AHARDWAREBUFFER_FORMAT_B8G8R8A8_UNORM,
                               .usage = todUsoVetrina() };
    AHardwareBuffer *ahb = NULL;
    BoxRec box = { 0, 0, width, height };
    Bool ok;

    memset(v, 0, sizeof(*v));
    // LorieBuffer_wrapAHardwareBuffer owns the buffer, and releases it when it fails
    if (AHardwareBuffer_allocate(&d, &ahb) || !ahb || !(v->lorie = LorieBuffer_wrapAHardwareBuffer(ahb))) {
        log(ERROR, "tod-glamor: vetrina %dx%d: AHardwareBuffer BGRA non allocato", width, height);
        return FALSE;
    }
    while (glGetError() != GL_NO_ERROR) ;
    v->img = eglCreateImageKHR(todDpy, EGL_NO_CONTEXT, EGL_NATIVE_BUFFER_ANDROID, eglGetNativeClientBufferANDROID(ahb), attr);
    if (!v->img) {
        log(ERROR, "tod-glamor: vetrina: EGLImage non creata (0x%x)", eglGetError());
        LorieBuffer_release(v->lorie);
        return FALSE;
    }
    glGenTextures(1, &v->tex);
    glBindTexture(GL_TEXTURE_2D, v->tex);
    glEGLImageTargetTexture2DOES(GL_TEXTURE_2D, v->img);
    glGenFramebuffers(1, &v->fb);
    glBindFramebuffer(GL_FRAMEBUFFER, v->fb);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, v->tex, 0);
    ok = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE && glGetError() == GL_NO_ERROR;
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (!ok) {
        log(ERROR, "tod-glamor: vetrina %dx%d non utilizzabile", width, height);
        glDeleteFramebuffers(1, &v->fb);
        glDeleteTextures(1, &v->tex);
        eglDestroyImageKHR(todDpy, v->img);
        LorieBuffer_release(v->lorie);
        return FALSE;
    }
    RegionInit(&v->manca, &box, 0);   // its content is undefined: it misses all of the root
    return TRUE;
}

// La radice in più copie ("doppio buffer", come i compositori): glamor disegna in una sua immagine normale;
// la "vetrina" è un AHardwareBuffer BGRA (come i pixel di X: l'app lo mostra senza scambiare i canali) che l'app
// legge con il suo id (29 ottobre: con una sola copia, scritta mentre l'app la leggeva, c'erano glitch).
// xdesx: two vetrine. todGlamorPubblica copies into the one the app does not show, without the lock and without
// waiting for the GPU; once the GPU is done (todGlamorPronta) the X server makes it the shown one under the
// lock (lorieShowRoot). The renderer reads rootWindowTextureID under that lock and waits for its own reads before
// letting go, so by then it is done with the other one, the next to be written. With TERMUX_X11_GLAMOR_VETRINE=1,
// or when the second can not be had, one vetrina, written under the lock waiting for the GPU, as before.
PixmapPtr todGlamorCreaRadice(ScreenPtr screen, int width, int height, int depth) {
    const char *e = getenv("TERMUX_X11_GLAMOR_VETRINE");
    PixmapPtr pixmap;
    TodRadice *r;

    // Not FatalError: a root this big comes from a client (RandR's range is the texture's limit, memory is not), and the
    // app has every client of this display in its own process - the answer to it is "no", not the end of the desktop.
    pixmap = glamor_create_pixmap(screen, width, height, depth, 0);
    if (!pixmap || !glamor_get_pixmap_private(pixmap)->fbo) {
        log(ERROR, "tod-glamor: radice %dx%d: immagine di glamor non creata", width, height);
        if (pixmap)
            screen->DestroyPixmap(pixmap);
        return NULL;
    }
    if (!(r = calloc(1, sizeof(*r)))) {
        log(ERROR, "tod-glamor: radice: memoria esaurita");
        screen->DestroyPixmap(pixmap);
        return NULL;
    }
    glamor_make_current(glamor_get_screen_private(screen));
    if (!todNuovaVetrina(&r->v[0], width, height)) {
        log(ERROR, "tod-glamor: radice %dx%d: vetrina non utilizzabile", width, height);
        free(r);
        screen->DestroyPixmap(pixmap);
        return NULL;
    }
    r->n = 1;
    if (!(e && !strcmp(e, "1"))) {
        if (todNuovaVetrina(&r->v[1], width, height))
            r->n = 2;
        else
            log(ERROR, "tod-glamor: radice: seconda vetrina non avuta, una sola (scritta sotto il lucchetto aspettando la GPU)");
    }
    r->mostrata = r->inVolo = -1;
    r->fine = EGL_NO_SYNC_KHR;
    todMappa(pixmap)->radice = r;
    todRadiceAttuale = r;
    log(INFO, "tod-glamor: radice %dx%d con %d vetrine AHardwareBuffer BGRA (id %llu, %llu)", width, height, r->n,
        (unsigned long long) LorieBuffer_description(r->v[0].lorie)->id,
        (unsigned long long) LorieBuffer_description(r->v[r->n - 1].lorie)->id);
    return pixmap;
}

// One vetrina: todGlamorPubblica writes the one the app reads, and its caller holds the lock around it
Bool todGlamorUnaVetrina(PixmapPtr radice) {
    TodRadice *r = radice ? todMappa(radice)->radice : NULL;
    return r && r->n == 1;
}

// Da lorieRedraw e lorieBlockHandler, una volta per fotogramma al più: copia con la GPU tutta la radice nella vetrina
// che l'app non mostra, poi una fence e glFlush, senza aspettare (misurato: costa l'attesa, non la copia).
// Si copia tutta la radice, non solo le zone segnate come cambiate (29 ottobre: con le sole zone, passando il fuoco
// dal desktop a un'app Electron, l'app mostrava per un fotogramma la finestra a bande spostate).
// TERMUX_X11_GLAMOR_ZONE=1: solo le zone che mancano alla vetrina (il danno della radice da quando ci si è scritto
// l'ultima volta: ogni vetrina riceve anche il danno dei fotogrammi andati nell'altra).
// FALSE, senza copiare, se la copia di prima non è ancora mostrata: il danno resta al chiamante.
Bool todGlamorPubblica(PixmapPtr radice, RegionPtr zona) {
    static int errori, scadute, intera = -1;
    uint64_t t = todInizioPasso(CLOCK_MONOTONIC), cpu = todInizioPasso(CLOCK_THREAD_CPUTIME_ID);
    glamor_pixmap_private *priv;
    TodRadice *r;
    TodVetrina *v;
    BoxPtr b;
    int n;
    GLint err;

    if (!radice || !(r = todMappa(radice)->radice) || r->inVolo >= 0 ||
        !(priv = glamor_get_pixmap_private(radice)) || !priv->fbo)
        return FALSE;
    if (intera < 0) {
        const char *e = getenv("TERMUX_X11_GLAMOR_ZONE");
        intera = !(e && !strcmp(e, "1"));
    }
    for (int i = 0; i < r->n; i++)
        RegionUnion(&r->v[i].manca, &r->v[i].manca, zona);
    v = &r->v[r->n == 2 && r->mostrata == 0 ? 1 : 0];
    if (intera) {
        BoxRec box = { 0, 0, radice->drawable.width, radice->drawable.height };
        RegionReset(&v->manca, &box);
    }
    glamor_make_current(glamor_get_screen_private(radice->drawable.pScreen));
    glBindFramebuffer(GL_READ_FRAMEBUFFER, priv->fbo->fb);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, v->fb);
    b = RegionRects(&v->manca);
    n = RegionNumRects(&v->manca);
    for (int i = 0; i < n; i++)
        glBlitFramebuffer(b[i].x1, b[i].y1, b[i].x2, b[i].y2, b[i].x1, b[i].y1, b[i].x2, b[i].y2,
                          GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    RegionEmpty(&v->manca);
    r->inVolo = v - r->v;
    // Let the X event loop wake on the GPU's sync_file. Keep the EGL sync for the
    // actual readiness test, including when a driver cannot export its fence.
    if (r->n == 2 && todNativeFence) {
        r->fine = eglCreateSyncKHR(todDpy, EGL_SYNC_NATIVE_FENCE_ANDROID, NULL);
        if (r->fine == EGL_NO_SYNC_KHR) {
            log(ERROR, "tod-glamor: root fence creation failed (0x%x), using EGL polling", eglGetError());
            todNativeFence = FALSE;
        }
    }
    if (r->fine == EGL_NO_SYNC_KHR)
        r->fine = eglCreateSyncKHR(todDpy, EGL_SYNC_FENCE_KHR, NULL);
    glFlush();
    r->blitNs = todAdesso(CLOCK_MONOTONIC);
    if (r->fine == EGL_NO_SYNC_KHR) {
        if (scadute++ < 5)
            log(ERROR, "tod-glamor: fence non creata, non si aspetta la GPU");
    } else if (r->n == 1) {
        // Una sola vetrina, che l'app legge: si aspetta qui, sotto il lucchetto, con un limite (una GPU bloccata non
        // deve fermare tutto il server X). Scaduto il tempo si prosegue, come il percorso di ripiego.
        if (eglClientWaitSyncKHR(todDpy, r->fine, EGL_SYNC_FLUSH_COMMANDS_BIT_KHR, TOD_ATTESA_GPU_NS) == EGL_TIMEOUT_EXPIRED_KHR &&
            scadute++ < 5)
            log(ERROR, "tod-glamor: la GPU non ha finito la copia nella vetrina entro 100 ms, si prosegue");
        eglDestroySyncKHR(todDpy, r->fine);
        r->fine = EGL_NO_SYNC_KHR;
    }
    todFinePasso(TOD_PUBBLICA, t, CLOCK_MONOTONIC);
    todFinePasso(TOD_PUBBLICA_CPU, cpu, CLOCK_THREAD_CPUTIME_ID);
    if ((err = glGetError()) != GL_NO_ERROR && errori++ < 5)
        log(ERROR, "tod-glamor: copia nella vetrina non riuscita (0x%x)", err);
    return TRUE;
}

// Caller owns the duplicate. An already complete blit waiting for the renderer
// lock has no sync left and goes through the normal 1 ms lock retry instead.
int todGlamorDupFence(PixmapPtr radice) {
    TodRadice *r = radice ? todMappa(radice)->radice : NULL;
    if (!todNativeFence || !r || r->n != 2 || r->fine == EGL_NO_SYNC_KHR)
        return -1;
    int fd = eglDupNativeFenceFDANDROID(todDpy, r->fine);
    if (fd < 0) {
        log(ERROR, "tod-glamor: root fence export failed (0x%x), using EGL polling", eglGetError());
        todNativeFence = FALSE;
    }
    return fd;
}

// The vetrina the GPU has finished copying into, to be shown; NULL if there is none or the GPU is not done yet.
// It does not wait, it only looks at the fence. It becomes the shown one with todGlamorMostrata, once the app is told.
struct LorieBuffer *todGlamorPronta(PixmapPtr radice) {
    TodRadice *r = radice ? todMappa(radice)->radice : NULL;
    static int scadute;

    if (!r || r->inVolo < 0)
        return NULL;
    if (r->fine != EGL_NO_SYNC_KHR) {
        EGLint ready = eglClientWaitSyncKHR(todDpy, r->fine, 0, 0);
        if (ready != EGL_CONDITION_SATISFIED_KHR) {
            if (ready == EGL_FALSE && todNativeFence) {
                log(ERROR, "tod-glamor: root fence check failed (0x%x), using EGL polling", eglGetError());
                todNativeFence = FALSE;
            }
            // as the old wait: a GPU that does not answer must not stop the screen for good
            if (todAdesso(CLOCK_MONOTONIC) - r->blitNs < TOD_ATTESA_GPU_NS)
                return NULL;
            if (scadute++ < 5)
                log(ERROR, "tod-glamor: la GPU non ha finito la copia nella vetrina entro 100 ms, la si mostra lo stesso");
        }
        eglDestroySyncKHR(todDpy, r->fine);
        r->fine = EGL_NO_SYNC_KHR;
    }
    return r->v[r->inVolo].lorie;
}

Bool todGlamorInVolo(PixmapPtr radice) {
    TodRadice *r = radice ? todMappa(radice)->radice : NULL;
    return r && r->inVolo >= 0;
}

// The app now shows what todGlamorPronta gave: the other vetrina is the next to be written
void todGlamorMostrata(PixmapPtr radice) {
    TodRadice *r = radice ? todMappa(radice)->radice : NULL;
    if (!r || r->inVolo < 0)
        return;
    r->mostrata = r->inVolo;
    r->inVolo = -1;
    todFinePasso(TOD_MOSTRA, r->blitNs, CLOCK_MONOTONIC);
}

// Chiusura dello schermo: le risorse della radice escono dalla sua immagine (che distruggerà la chiusura stessa)
// e si liberano dopo, con todGlamorLiberaRadice.
void *todGlamorStaccaRadice(PixmapPtr pixmap) {
    TodRadice *r;
    if (!pixmap)
        return NULL;
    r = todMappa(pixmap)->radice;
    todMappa(pixmap)->radice = NULL;
    return r;
}

// anche la radice dell'ultima generazione: l'app la lascia (audit)
void todGlamorLiberaRadice(void *radice) {
    if (radice)
        todLiberaRadice(radice, eglGetCurrentContext() == todCtx);
}

// xdesx: on unless TERMUX_X11_GLAMOR=0 (from 0.6.0-beta.7; in xdesx the X server inherits its environment from
// lorie-app/src/main/assets/xdesx/session.sh, where the TERMUX_X11_* switches go),
// and off again when it can not start (todGlamorSpegni): the screen is then EXA's, as before.
static int todAttivo = -1;
Bool todGlamorAttivo(void) {
    if (todAttivo < 0) {
        const char *e = getenv("TERMUX_X11_GLAMOR");
        todAttivo = !(e && !strcmp(e, "0"));
        e = getenv("TERMUX_X11_MISURA");
        todMisuraAttiva = e && !strcmp(e, "1");
    }
    return todAttivo;
}

void todGlamorSpegni(void) {
    todAttivo = 0;
}

static void todMakeCurrent(struct glamor_context *c) {
    if (eglGetCurrentContext() != c->ctx)
        eglMakeCurrent(c->display, EGL_NO_SURFACE, EGL_NO_SURFACE, c->ctx);
}

// Chiamata da glamor_init (GLAMOR_USE_EGL_SCREEN): gli diamo il nostro contesto.
void glamor_egl_screen_init(ScreenPtr screen, struct glamor_context *glamor_ctx) {
    glamor_ctx->display = todDpy;
    glamor_ctx->ctx = todCtx;
    glamor_ctx->drawable = EGL_NO_SURFACE;
    glamor_ctx->make_current = todMakeCurrent;
}

static EGLContext todCreaContesto(EGLDisplay dpy) {
    static const EGLint attr[] = { EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE };
    static const EGLint scelta[] = { EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT_KHR, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_NONE };
    EGLConfig cfg = NULL;
    EGLint n = 0;
    EGLContext ctx;

    if (epoxy_has_egl_extension(dpy, "EGL_KHR_no_config_context") &&
        (ctx = eglCreateContext(dpy, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, attr)) != EGL_NO_CONTEXT)
        return ctx;
    if (!eglChooseConfig(dpy, scelta, &cfg, 1, &n) || n < 1)
        return EGL_NO_CONTEXT;
    return eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, attr);
}

// Una vetrina 64x64 come quella della radice: AHB BGRA da GPU, EGLImage, texture, framebuffer completo. Poi tutto via.
static Bool todProvaVetrina(void) {
    static const EGLint attr[] = { EGL_IMAGE_PRESERVED_KHR, EGL_TRUE, EGL_NONE };
    AHardwareBuffer_Desc d = { .width = 64, .height = 64, .layers = 1,
                               .format = AHARDWAREBUFFER_FORMAT_B8G8R8A8_UNORM,
                               .usage = todUsoVetrina() };
    AHardwareBuffer *ahb = NULL;
    EGLImageKHR img;
    GLuint tex = 0, fb = 0;
    Bool ok;

    if (!epoxy_has_egl_extension(todDpy, "EGL_ANDROID_image_native_buffer") ||
        !epoxy_has_egl_extension(todDpy, "EGL_ANDROID_get_native_client_buffer") ||
        !epoxy_has_egl_extension(todDpy, "EGL_KHR_image_base") || !epoxy_has_gl_extension("GL_OES_EGL_image"))
        return FALSE;
    if (AHardwareBuffer_allocate(&d, &ahb) || !ahb)
        return FALSE;
    while (glGetError() != GL_NO_ERROR) ;
    img = eglCreateImageKHR(todDpy, EGL_NO_CONTEXT, EGL_NATIVE_BUFFER_ANDROID, eglGetNativeClientBufferANDROID(ahb), attr);
    if (!img) {
        AHardwareBuffer_release(ahb);
        return FALSE;
    }
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glEGLImageTargetTexture2DOES(GL_TEXTURE_2D, img);
    glGenFramebuffers(1, &fb);
    glBindFramebuffer(GL_FRAMEBUFFER, fb);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
    ok = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE && glGetError() == GL_NO_ERROR;
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDeleteFramebuffers(1, &fb);
    glDeleteTextures(1, &tex);
    eglDestroyImageKHR(todDpy, img);
    AHardwareBuffer_release(ahb);
    return ok;
}

// Al posto di exaDriverInit, dopo fbScreenInit e fbPictureInit.
Bool todGlamorPrepara(ScreenPtr screen) {
    EGLint maj = 0, min = 0;

    todDpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (todDpy == EGL_NO_DISPLAY || !eglInitialize(todDpy, &maj, &min)) {
        log(ERROR, "tod-glamor: eglInitialize non riuscito (0x%x)", eglGetError());
        return FALSE;
    }
    eglBindAPI(EGL_OPENGL_ES_API);
    if (!epoxy_has_egl_extension(todDpy, "EGL_KHR_surfaceless_context")) {
        log(ERROR, "tod-glamor: manca EGL_KHR_surfaceless_context");
        return FALSE;
    }
    // Lo stesso contesto per ogni generazione del server: uno nuovo a ogni reset restava lì (audit)
    if ((todCtx == EGL_NO_CONTEXT && (todCtx = todCreaContesto(todDpy)) == EGL_NO_CONTEXT) ||
        !eglMakeCurrent(todDpy, EGL_NO_SURFACE, EGL_NO_SURFACE, todCtx)) {
        log(ERROR, "tod-glamor: contesto GLES 3 non creato (0x%x)", eglGetError());
        return FALSE;
    }
    log(INFO, "tod-glamor: EGL %d.%d, %s, %s", maj, min, glGetString(GL_RENDERER), glGetString(GL_VERSION));
    // xdesx 0.6.0: di serie solo su Adreno, l'unica GPU su cui è stato provato. Mali e PowerVR: le immagini DRI3 via
    // socket AHB (il wrapper Vulkan), la coerenza CPU/GPU degli AHB tenuti bloccati, i compilatori di shader più
    // severi sono rischi non verificati (audit). TERMUX_X11_GLAMOR=1 lo accende lo stesso
    {
        const char *e = getenv("TERMUX_X11_GLAMOR"), *r = (const char *) glGetString(GL_RENDERER);
        if (!(e && !strcmp(e, "1")) && !(r && strstr(r, "Adreno"))) {
            log(INFO, "tod-glamor: GPU %s non Adreno, EXA (TERMUX_X11_GLAMOR=1 per glamor)", r ? r : "?");
            return FALSE;
        }
    }
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &todMaxLato);
    char prop[PROP_VALUE_MAX] = "";
    __system_property_get("debug.xdesx.fencefd", prop);
    todNativeFence = strcmp(prop, "0") && epoxy_has_egl_extension(todDpy, "EGL_ANDROID_native_fence_sync");
    log(INFO, "tod-glamor: root fence %s", todNativeFence ? "sync_file for double buffering" : "EGL polling");
    {
        static const char *egl[] = { "EGL_EXT_image_dma_buf_import", "EGL_EXT_image_dma_buf_import_modifiers",
                                     "EGL_ANDROID_image_native_buffer", "EGL_ANDROID_get_native_client_buffer",
                                     "EGL_KHR_image_base", "EGL_KHR_fence_sync", "EGL_ANDROID_native_fence_sync" };
        static const char *gl[] = { "GL_OES_EGL_image", "GL_OES_EGL_image_external", "GL_EXT_memory_object",
                                    "GL_EXT_memory_object_fd", "GL_EXT_semaphore_fd", "GL_EXT_EGL_image_storage" };
        for (unsigned i = 0; i < sizeof(egl) / sizeof(*egl); i++)
            log(INFO, "tod-glamor: %s %s", egl[i], epoxy_has_egl_extension(todDpy, egl[i]) ? "sì" : "no");
        for (unsigned i = 0; i < sizeof(gl) / sizeof(*gl); i++)
            log(INFO, "tod-glamor: %s %s", gl[i], epoxy_has_gl_extension(gl[i]) ? "sì" : "no");
    }
    // La radice (todGlamorCreaRadice) arriva dopo il punto in cui si può ripiegare su EXA, e lì un errore è fatale:
    // la si prova qui in piccolo, con le stesse estensioni e lo stesso AHardwareBuffer (audit, 17 novembre)
    if (!todProvaVetrina()) {
        log(ERROR, "tod-glamor: la vetrina AHardwareBuffer non funziona su questo dispositivo");
        return FALSE;
    }
    configureDesktopSync();
    if (!glamor_init(screen, GLAMOR_USE_EGL_SCREEN)) {
        log(ERROR, "tod-glamor: glamor_init non riuscito (estensioni in logcat: %s)",
            (const char *) glGetString(GL_EXTENSIONS));
        return FALSE;
    }
    if (!dixRegisterPrivateKey(&todMappaKey, PRIVATE_PIXMAP, sizeof(TodMappa)))
        return FALSE;
    todDestroyPixmapOrig = screen->DestroyPixmap;
    screen->DestroyPixmap = todDestroyPixmap;
    log(INFO, "tod-glamor: glamor attivo");
    return TRUE;
}

// Le altre funzioni che glamor si aspetta dal suo backend EGL di Xorg (qui non servono ancora).
int glamor_egl_fd_name_from_pixmap(ScreenPtr screen, PixmapPtr pixmap, CARD16 *stride, CARD32 *size) {
    return -1;
}

int glamor_egl_fds_from_pixmap(ScreenPtr screen, PixmapPtr pixmap, int *fds, uint32_t *offsets, uint32_t *strides,
                               uint64_t *modifier) {
    return 0;
}

int glamor_egl_fd_from_pixmap(ScreenPtr screen, PixmapPtr pixmap, CARD16 *stride, CARD32 *size) {
    return -1;
}

// glamor sui PC può prendere il contesto da GLX; qui il contesto è sempre EGL di Android.
Bool glamor_glx_screen_init(struct glamor_context *glamor_ctx) {
    return FALSE;
}
