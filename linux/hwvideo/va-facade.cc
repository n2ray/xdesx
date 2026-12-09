/*
 * XDesk's VA-API driver as libva finds it: in libva's own driver directory, under two names.
 *
 *   termuxva_drv_video.so  the driver's name on the X11 display path (mpv, VLC, GStreamer), where libva is told
 *                          which driver by LIBVA_DRIVER_NAME (or by libva's own default when unset);
 *   kgsl_drv_video.so      the name libva asks for on the DRM path, which it takes from drmGetVersion: XDesk's
 *                          libdrm answers "kgsl" for the phone's /dev/kgsl-3d0, so Chrome, Firefox and GStreamer's
 *                          DRM display type need no configuration at all.
 *
 * The real driver is Mesa's termuxva build: a whole libgallium. libva loads a driver RTLD_GLOBAL, into the process's
 * symbol namespace, where it would collide with the Mesa the application already has (Zink on Vulkan, driving the
 * phone's GPU): two libgalliums defining the same symbols end up with one of them calling the other's. So libva opens
 * this small DSO globally, and this DSO opens the real driver locally: the same driver, its symbols out of everything
 * else's reach.
 *
 * The real driver is in one of two places, and the first that opens is used:
 *   $XDESX_GPU_DIR/video/backend/termuxva_drv_video.so   the GPU bundle this app ships and unpacks at every start
 *                                                       (xdesx-gpu-env names the directory) - the pinned Mesa of the
 *                                                       release that installed this facade, whatever Vulkan driver the
 *                                                       session runs on;
 *   /usr/local/lib/xdesx-gpu/<id>/video/backend/...      the same bundle, found from the id the app writes to
 *                                                       /usr/local/bin/xdesx-gpu.id at every start - for the programs
 *                                                       no session environment reaches (the desktop's launcher:
 *                                                       xfce4-panel starts programs through xdesk-launch, not
 *                                                       through xdesk-session's shell); whether the two are the same
 *                                                       build does not matter: they are the same directory.
 * Neither: the entry point below fails and libva reports it, which is the whole extent of it - nothing else in the
 * process is affected. There is no third, system-wide install: xdesk-gpu used to download the driver into
 * /usr/local/lib/xdesk-hwvideo/, and xdesk-core 26 both stopped doing that and removes what an older one left
 * (postinst) - a copy nothing refreshes, older than the app's own, was the one thing worse than none.
 *
 * Nothing else lives here. The stream itself, the surfaces and their buffers are the driver's business.
 */

#include <va/va_backend.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>

#ifndef XDESK_VA_INIT
#define XDESK_VA_INIT __vaDriverInit_1_23
#endif
// The same name as a string, for dlsym (two levels: the macro is expanded first, then stringified).
#define XDESK_STR_(x) #x
#define XDESK_STR(x) XDESK_STR_(x)
#define XDESK_VA_INIT_NAME XDESK_STR(XDESK_VA_INIT)

namespace {
const char *const bundled = "/video/backend/termuxva_drv_video.so";
// Where the app keeps the GPU bundle it unpacks, and the id that names this release's directory in it.
const char *const gpu_base = "/usr/local/lib/xdesx-gpu/";
const char *const gpu_id_file = "/usr/local/bin/xdesx-gpu.id";
using Init = VAStatus (*)(VADriverContextP);

// $1/video/backend/termuxva_drv_video.so, if this process can open it.
void *open_in(const char *dir) {
    static char path[4096];
    int n = snprintf(path, sizeof path, "%s%s", dir, bundled);
    if (n <= 0 || n >= (int) sizeof path) return nullptr;
    return dlopen(path, RTLD_NOW | RTLD_LOCAL);
}

// The directory the app writes its bundle id into: /usr/local/lib/xdesx-gpu/<64 hex>, when the file names one.
// No environment needed, which is the point: the desktop's own launcher and the panel start programs from the app
// (xfce4-panel -> xdesk-launch -> the session), not from xdesk-session's shell, so nothing exported there reaches
// them; the id file is the app's own record of what it unpacked, and it is written before any of them starts.
bool bundle_id_dir(char *out, size_t size) {
    FILE *file = fopen(gpu_id_file, "r");
    if (!file) return false;
    char id[80] = {0};
    bool ok = fgets(id, sizeof id, file) != nullptr;
    fclose(file);
    if (!ok) return false;
    size_t len = strcspn(id, "\r\n");
    id[len] = '\0';
    if (len != 64) return false;
    for (size_t i = 0; i < len; i++)
        if (!((id[i] >= '0' && id[i] <= '9') || (id[i] >= 'a' && id[i] <= 'f'))) return false;
    int n = snprintf(out, size, "%s%s", gpu_base, id);
    return n > 0 && n < (int) size;
}

void *open_backend() {
    // The bundle first: it is the build of the release that installed this facade, on every session (a Turnip
    // session unpacks it too - xdesk-session sources xdesx-gpu-env for that file alone). An install under /usr/local
    // is only a fallback: nothing refreshes it with the app, and an old one there must not win over the app's own.
    const char *dir = getenv("XDESX_GPU_DIR");
    bool named = dir && *dir;
    if (named) {
        if (void *mesa = open_in(dir)) return mesa;
    }
    // Second, and always: the bundle the app says it unpacked, found without the variable.
    char id_dir[4096];
    bool have_id = bundle_id_dir(id_dir, sizeof id_dir);
    if (have_id) {
        if (void *mesa = open_in(id_dir)) return mesa;
    }
    // The fallback, said out loud - once, and only when it happens: no bundle opened, so nothing decodes, and a
    // session that runs without a driver (or with one of its own, named by LIBVA_DRIVERS_PATH) would otherwise be
    // silent about why.
    const char *why = named ? "not in the GPU bundle"
                            : have_id ? "XDESX_GPU_DIR unset and the bundle it names is gone"
                                      : "XDESX_GPU_DIR unset and no bundle id at /usr/local/bin/xdesk-gpu.id";
    fprintf(stderr, "xdesk-va: backend %s: no VA-API driver\n", why);
    return nullptr;
}

// libva asks for the entry point of its own API version (__vaDriverInit_1_<libva's minor>). The backend is a
// separate build whose version xdesk-gpu pins, so the name it exports can be a step behind: try the one this facade
// was built for, then the one that build pinned.
Init backend_init() {
    static void *mesa = open_backend();
    if (!mesa) return nullptr;
    if (auto init = reinterpret_cast<Init>(dlsym(mesa, XDESK_VA_INIT_NAME))) return init;
    return reinterpret_cast<Init>(dlsym(mesa, "__vaDriverInit_1_23"));
}
}

extern "C" VAStatus XDESK_VA_INIT(VADriverContextP context) {
    static Init init = backend_init();
    if (!init) return VA_STATUS_ERROR_OPERATION_FAILED;
    return init(context);
}
