/*
 * XDesk's VA-API driver as libva finds it: in libva's own driver directory, under two names.
 *
 *   termuxva_drv_video.so  the driver's name on the X11 display path (mpv, VLC, GStreamer), where libva is told
 *                          which driver by LIBVA_DRIVER_NAME (or by libva's own default when unset);
 *   kgsl_drv_video.so      the name libva asks for on the DRM path, which it takes from drmGetVersion: XDesk's
 *                          libdrm answers "kgsl" for the phone's /dev/kgsl-3d0, so Chrome, Firefox and GStreamer's
 *                          DRM display type need no configuration at all.
 *
 * The real driver is Mesa's termuxva build, which xdesk-gpu installs at the path below: a whole libgallium. libva
 * loads a driver RTLD_GLOBAL, into the process's symbol namespace, where it would collide with the Mesa the
 * application already has (Zink on Vulkan, driving the phone's GPU): two libgalliums defining the same symbols end up
 * with one of them calling the other's. So libva opens this small DSO globally, and this DSO opens the real driver
 * locally: the same driver, its symbols out of everything else's reach.
 *
 * Nothing else lives here. The stream itself, the surfaces and their buffers are the driver's business.
 */

#include <va/va_backend.h>
#include <dlfcn.h>

#ifndef XDESK_VA_INIT
#define XDESK_VA_INIT __vaDriverInit_1_23
#endif
// The same name as a string, for dlsym (two levels: the macro is expanded first, then stringified).
#define XDESK_STR_(x) #x
#define XDESK_STR(x) XDESK_STR_(x)
#define XDESK_VA_INIT_NAME XDESK_STR(XDESK_VA_INIT)

namespace {
const char *const backend = "/usr/local/lib/xdesk-hwvideo/termuxva_drv_video.so";
using Init = VAStatus (*)(VADriverContextP);

// libva asks for the entry point of its own API version (__vaDriverInit_1_<libva's minor>). The backend is a
// separate build whose version xdesk-gpu pins, so the name it exports can be a step behind: try the one this facade
// was built for, then the one that build pinned.
Init backend_init() {
    static void *mesa = dlopen(backend, RTLD_NOW | RTLD_LOCAL);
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
