#!/usr/bin/env python3
"""Where a decoded frame stops being zero-copy: name the failing step, without guessing.

A phone has no DRM device: a decoded frame reaches the screen as a dma-buf that the client imports itself. Four
parties touch that frame, and each can refuse it for its own reason -

  1. the VA-API driver   - which fourcc, how many planes, which modifier it exports the frame with,
  2. the X server        - DRI3 PixmapFromBuffer (what it takes) and BufferFromPixmap (what a sampling client gets back),
  3. Mesa's EGL on X11   - EGL_LINUX_DMA_BUF_EXT, the import mpv, VLC and GStreamer make,
  4. ANGLE's EGL         - the one Chrome asks. Chrome on X11 cannot use Mesa's EGL: its GL display is ANGLE's, and
                           with ANGLE's OpenGL (GLX) backend that display has no EGL_EXT_image_dma_buf_import, so
                           ui/ozone/platform/x11/x11_surface_factory.cc takes the only other route, kX11Pixmap =
                           NativePixmapEGLX11Binding: DRI3 pixmap, eglCreatePixmapSurface, eglBindTexImage.

Stages 2 and 4 are about a 32bpp frame, because that is what Chrome hands them: with GL it asks VA-API for ARGB
output (media/mojo/services/gpu_mojo_media_client_linux.cc, GetPreferredRenderableFourccs: "1-copy argb textures"),
gets a VA_RT_FORMAT_RGB32 surface filled by the driver's VPP, and its X11 binding takes BGRA/BGRX only
(native_pixmap_egl_x11_binding.cc). An NV12 buffer can never be a 32bpp X pixmap - a row is `stride` bytes and such a
pixmap needs `width * 4` of them - so when the exported frame is NV12 those two stages use a plain 32bpp buffer and
say so. What they test is the calls, not the pixels; linux/hwvideo/va-probe.c exports the driver's own VPP output for
when the pixels are the question.

This runs all four on the frame the phone's decoder actually produces, and prints what each one answered - every line
is the return value or the EGL/X error of the call the client itself makes.

    python3 import-probe.py                       # every stage, 1920x1080
    python3 import-probe.py --width 1280 --height 720
    python3 import-probe.py --only va,egl         # any of: x11,va,egl,dri3,angle
    python3 import-probe.py --angle /opt/google/chrome/libEGL.so

Needs python3 alone (ctypes on libva, libEGL, libxcb, libxcb-dri3, libX11/libGL - all in a desktop Ubuntu). Run it in
the desktop's terminal with the display and the GPU stack a client gets:

    xdesx-gpu-run turnip python3 import-probe.py

Every line is flushed, so a crash leaves the step it crashed in as the last line printed.
"""
import argparse
import ctypes
import ctypes.util
import glob
import os
import sys

# ------------------------------------------------------------------ libva constants (va/va.h, va/va_drmcommon.h)
VA_STATUS = {0: "VA_STATUS_SUCCESS", 1: "VA_STATUS_ERROR_OPERATION_FAILED", 2: "VA_STATUS_ERROR_ALLOCATION_FAILED",
             3: "VA_STATUS_ERROR_INVALID_DISPLAY", 4: "VA_STATUS_ERROR_INVALID_CONFIG",
             5: "VA_STATUS_ERROR_INVALID_CONTEXT", 6: "VA_STATUS_ERROR_INVALID_SURFACE",
             7: "VA_STATUS_ERROR_INVALID_BUFFER", 8: "VA_STATUS_ERROR_INVALID_IMAGE",
             9: "VA_STATUS_ERROR_INVALID_PARAMETER", 10: "VA_STATUS_ERROR_UNSUPPORTED_PROFILE",
             11: "VA_STATUS_ERROR_UNSUPPORTED_ENTRYPOINT", 12: "VA_STATUS_ERROR_UNSUPPORTED_RT_FORMAT",
             13: "VA_STATUS_ERROR_UNSUPPORTED_BUFFERTYPE", 14: "VA_STATUS_ERROR_SURFACE_BUSY",
             16: "VA_STATUS_ERROR_UNIMPLEMENTED"}
VA_PROFILE_NAMES = {5: "H264Baseline", 6: "H264Main", 7: "H264High", 11: "H264ConstrainedBaseline",
                    13: "HEVCMain", 14: "HEVCMain10", 17: "VP8", 18: "VP9Profile0", 19: "VP9Profile1",
                    20: "VP9Profile2", 22: "HEVCMain12", 32: "AV1Profile0", 33: "AV1Profile1"}
VA_RT_FORMAT_YUV420 = 0x01
VA_ENTRYPOINT_VLD = 1
VA_SURFACE_ATTRIB_MEM_TYPE_DRM_PRIME_2 = 0x40000000
VA_EXPORT_SURFACE_READ_ONLY = 0x0001

# ----------------------------------------------------------------------------------- EGL / GL / DRM constants
EGL_NONE = 0x3038
EGL_TRUE = 1
EGL_FALSE = 0
EGL_ALPHA_SIZE = 0x3021
EGL_BLUE_SIZE = 0x3022
EGL_GREEN_SIZE = 0x3023
EGL_RED_SIZE = 0x3024
EGL_BUFFER_SIZE = 0x3020
EGL_SURFACE_TYPE = 0x3033
EGL_PBUFFER_BIT = 0x0001
EGL_PIXMAP_BIT = 0x0002
EGL_RENDERABLE_TYPE = 0x3040
EGL_OPENGL_ES3_BIT = 0x00000040
EGL_WIDTH = 0x3057
EGL_HEIGHT = 0x3056
EGL_VENDOR = 0x3053
EGL_VERSION = 0x3054
EGL_EXTENSIONS = 0x3055
EGL_TEXTURE_FORMAT = 0x3080
EGL_TEXTURE_RGB = 0x3081
EGL_TEXTURE_RGBA = 0x3082
EGL_TEXTURE_TARGET = 0x3086
EGL_TEXTURE_2D = 0x305F
EGL_BACK_BUFFER = 0x3084
EGL_BIND_TO_TEXTURE_RGB = 0x3039
EGL_BIND_TO_TEXTURE_RGBA = 0x303A
EGL_CONTEXT_CLIENT_VERSION = 0x3098
EGL_CONTEXT_MAJOR_VERSION = 0x3098
EGL_CONTEXT_MINOR_VERSION = 0x30FB
EGL_OPENGL_ES_API = 0x30A0
EGL_OPENGL_API = 0x30A2
EGL_OPENGL_BIT = 0x0008
EGL_PLATFORM_ANGLE_ANGLE = 0x3202
EGL_PLATFORM_ANGLE_TYPE_ANGLE = 0x3203
EGL_PLATFORM_ANGLE_TYPE_OPENGL_ANGLE = 0x320E
EGL_PLATFORM_SURFACELESS_MESA = 0x31DD
EGL_LINUX_DMA_BUF_EXT = 0x3270
EGL_LINUX_DRM_FOURCC_EXT = 0x3271
EGL_DMA_BUF_PLANE0_FD_EXT = 0x3272
EGL_DMA_BUF_PLANE0_OFFSET_EXT = 0x3273
EGL_DMA_BUF_PLANE0_PITCH_EXT = 0x3274
EGL_DMA_BUF_PLANE1_FD_EXT = 0x3275
EGL_DMA_BUF_PLANE1_OFFSET_EXT = 0x3276
EGL_DMA_BUF_PLANE1_PITCH_EXT = 0x3277
EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT = 0x3443
EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT = 0x3444
EGL_DMA_BUF_PLANE1_MODIFIER_LO_EXT = 0x3445
EGL_DMA_BUF_PLANE1_MODIFIER_HI_EXT = 0x3446
EGL_TEXTURE_TARGET_EXT = EGL_TEXTURE_TARGET
GL_TEXTURE_2D = 0x0DE1
GL_TEXTURE_EXTERNAL_OES = 0x8D65
DRM_FORMAT_MOD_INVALID = (1 << 56) - 1
DRM_FORMAT_MOD_LINEAR = 0
EGL_ERRORS = {0x3000: "EGL_SUCCESS", 0x3001: "EGL_NOT_INITIALIZED", 0x3002: "EGL_BAD_ACCESS",
              0x3003: "EGL_BAD_ALLOC", 0x3004: "EGL_BAD_ATTRIBUTE", 0x3005: "EGL_BAD_CONFIG",
              0x3006: "EGL_BAD_CONTEXT", 0x3007: "EGL_BAD_CURRENT_SURFACE", 0x3008: "EGL_BAD_DISPLAY",
              0x3009: "EGL_BAD_MATCH", 0x300A: "EGL_BAD_NATIVE_PIXMAP", 0x300B: "EGL_BAD_NATIVE_WINDOW",
              0x300C: "EGL_BAD_PARAMETER", 0x300D: "EGL_BAD_SURFACE", 0x300E: "EGL_CONTEXT_LOST"}
FOURCC = {0x34325241: "ARGB8888", 0x34324241: "ABGR8888", 0x34324258: "XBGR8888", 0x34325258: "XRGB8888",
          0x3231564E: "NV12", 0x32315659: "YV12", 0x3132564E: "NV21", 0x30313050: "P010", 0x3631564E: "NV16"}


def fourcc_name(value):
    return FOURCC.get(value, "0x%08x" % value)


def say(msg, indent=1):
    print(("  " * indent) + msg, flush=True)


def section(name):
    print("\n== " + name, flush=True)


def load(name):
    path = name if os.path.isabs(name) else (ctypes.util.find_library(name) or name)
    try:
        return ctypes.CDLL(path, mode=ctypes.RTLD_LOCAL), path
    except OSError as error:
        say("cannot load %s: %s" % (name, error), 0)
        return None, path


# ---------------------------------------------------------------- structs the API hands back (packed, as the ABIs are)
class VaDrmPrimeObject(ctypes.Structure):
    _fields_ = [("fd", ctypes.c_int), ("size", ctypes.c_uint32), ("drm_format_modifier", ctypes.c_uint64)]


class VaDrmPrimeLayer(ctypes.Structure):
    # va/va_drmcommon.h: three parallel arrays, not one array of per-plane structs - reading them as interleaved
    # gives pitch 0 and offset equal to the next plane's object index.
    _fields_ = [("drm_format", ctypes.c_uint32), ("num_planes", ctypes.c_uint32),
                ("object_index", ctypes.c_uint32 * 4), ("offset", ctypes.c_uint32 * 4),
                ("pitch", ctypes.c_uint32 * 4)]


class VaDrmPrimeDescriptor(ctypes.Structure):
    _fields_ = [("fourcc", ctypes.c_uint32), ("width", ctypes.c_uint32), ("height", ctypes.c_uint32),
                ("num_objects", ctypes.c_uint32), ("objects", VaDrmPrimeObject * 4),
                ("num_layers", ctypes.c_uint32), ("layers", VaDrmPrimeLayer * 4)]


class VaConfigAttrib(ctypes.Structure):
    _fields_ = [("type", ctypes.c_int), ("value", ctypes.c_uint)]


class Dri3BufferFromPixmapReply(ctypes.Structure):
    """dri3proto: BufferFromPixmap (1.0). One fd comes after it."""
    _pack_ = 1
    _fields_ = [("response_type", ctypes.c_uint8), ("pad0", ctypes.c_uint8), ("sequence", ctypes.c_uint16),
                ("length", ctypes.c_uint32), ("width", ctypes.c_uint16), ("height", ctypes.c_uint16),
                ("stride", ctypes.c_uint32), ("depth", ctypes.c_uint8), ("bpp", ctypes.c_uint8),
                ("pad1", ctypes.c_uint8 * 2)]


class Frame:
    """One exported decoded frame: what every importer below is given."""

    def __init__(self):
        self.fourcc = 0
        self.width = 0
        self.height = 0
        self.planes = []            # [(fd, offset, pitch)], one per plane
        self.modifier = None

    def bgra_like(self):
        return self.fourcc in (0x34325241, 0x34324241, 0x34324258, 0x34325258)


def describe_fd(fd):
    """What is behind a descriptor: a dma-buf's pixels, a fence, a socket - the client cannot tell by its number."""
    try:
        where = os.readlink("/proc/self/fd/%d" % fd)
    except OSError:
        where = "?"
    lowered = where.lower()
    if "dmabuf" in lowered:
        return where, "dma-buf"
    if "sync" in lowered:
        return where, "fence (sync_file)"
    if "socket" in lowered:
        return where, "socket"
    return where, "not a dma-buf"


def same_buffer(first, second):
    """Two descriptors onto the same buffer (a dup keeps the inode; a different buffer does not)."""
    try:
        a, b = os.fstat(first), os.fstat(second)
    except OSError:
        return False
    return (a.st_dev, a.st_ino) == (b.st_dev, b.st_ino)


# ------------------------------------------------------------------------------------------------------ stage x11
def stage_x11(facts):
    section("x11 - the display a client draws on")
    x11, _ = load("libX11.so.6")
    if x11 is None:
        return
    x11.XOpenDisplay.argtypes = [ctypes.c_char_p]
    x11.XOpenDisplay.restype = ctypes.c_void_p
    x11.XDefaultRootWindow.argtypes = [ctypes.c_void_p]
    x11.XDefaultRootWindow.restype = ctypes.c_ulong
    x11.XQueryExtension.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.POINTER(ctypes.c_int),
                                    ctypes.POINTER(ctypes.c_int), ctypes.POINTER(ctypes.c_int)]
    x11.XQueryExtension.restype = ctypes.c_int
    display = x11.XOpenDisplay(None)
    if not display:
        say("cannot open $DISPLAY=%s: run this in the desktop's terminal" % os.environ.get("DISPLAY"), 0)
        return
    say("DISPLAY=%s" % os.environ.get("DISPLAY"), 0)
    for name in (b"DRI3", b"Present", b"GLX", b"XFree86-VidModeExtension", b"MIT-SHM"):
        opcode, event, error = ctypes.c_int(), ctypes.c_int(), ctypes.c_int()
        present = x11.XQueryExtension(ctypes.c_void_p(display), name, ctypes.byref(opcode),
                                      ctypes.byref(event), ctypes.byref(error))
        say("%-26s %s%s" % (name.decode(), "yes" if present else "NO",
                            "  (opcode %d)" % opcode.value if present else ""))
    facts["display"] = display
    facts["root"] = x11.XDefaultRootWindow(ctypes.c_void_p(display))


# ------------------------------------------------------------------------------------------------------- stage va
def stage_va(facts, width, height):
    section("va - what the decoder exports for one surface")
    # vaGetDisplay lives in libva-x11, vaGetDisplayDRM in libva-drm: libva.so.2 has neither, and ctypes' lookup on
    # the wrong DSO fails with "undefined symbol: vaGetDisplay".
    va, path = load("libva.so.2")
    if va is None:
        return None

    class Chain:
        """libva splits its display constructors over three DSOs; the earliest one that has the symbol answers."""

        def __init__(self, *libs):
            self.libs = [lib for lib in libs if lib is not None]

        def __getattr__(self, name):
            for lib in self.libs:
                try:
                    return getattr(lib, name)
                except AttributeError:
                    continue
            raise AttributeError(name)

    va_x11, path_x11 = load("libva-x11.so.2")
    va_drm, path_drm = load("libva-drm.so.2")
    va = Chain(va, va_x11, va_drm)
    va.vaInitialize.argtypes = [ctypes.c_void_p, ctypes.POINTER(ctypes.c_int), ctypes.POINTER(ctypes.c_int)]
    va.vaInitialize.restype = ctypes.c_int
    va.vaQueryVendorString.argtypes = [ctypes.c_void_p]
    va.vaQueryVendorString.restype = ctypes.c_char_p
    va.vaQueryConfigProfiles.argtypes = [ctypes.c_void_p, ctypes.POINTER(ctypes.c_int), ctypes.POINTER(ctypes.c_int)]
    va.vaQueryConfigProfiles.restype = ctypes.c_int
    va.vaQueryConfigEntrypoints.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.POINTER(ctypes.c_int),
                                            ctypes.POINTER(ctypes.c_int)]
    va.vaQueryConfigEntrypoints.restype = ctypes.c_int
    va.vaCreateConfig.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_int, ctypes.POINTER(VaConfigAttrib),
                                  ctypes.c_int, ctypes.POINTER(ctypes.c_uint)]
    va.vaCreateConfig.restype = ctypes.c_int
    va.vaCreateSurfaces.argtypes = [ctypes.c_void_p, ctypes.c_uint, ctypes.c_uint, ctypes.c_uint,
                                    ctypes.POINTER(ctypes.c_uint), ctypes.c_uint, ctypes.POINTER(ctypes.c_int),
                                    ctypes.c_uint]
    va.vaCreateSurfaces.restype = ctypes.c_int
    va.vaExportSurfaceHandle.argtypes = [ctypes.c_void_p, ctypes.c_uint, ctypes.c_uint, ctypes.c_uint,
                                         ctypes.POINTER(VaDrmPrimeDescriptor)]
    va.vaExportSurfaceHandle.restype = ctypes.c_int

    drm_fd = None
    if facts.get("display"):
        va.vaGetDisplay.argtypes = [ctypes.c_void_p]
        va.vaGetDisplay.restype = ctypes.c_void_p
        dpy = va.vaGetDisplay(ctypes.c_void_p(facts["display"]))
        if not dpy:
            say("vaGetDisplay failed (LIBVA_DRIVER_NAME=%s)" % os.environ.get("LIBVA_DRIVER_NAME", "<unset>"), 0)
            return None
    else:
        # No X display (SSH, a headless debug run): the DRM constructor reaches the same VA driver and the same
        # surface allocation/export, which is all this stage needs. Chrome and mpv use the X11 one.
        node = os.environ.get("LIBVA_DRM_DEVICE", "/dev/kgsl-3d0")
        try:
            drm_fd = os.open(node, os.O_RDWR | os.O_CLOEXEC)
        except OSError as error:
            say("no X display and cannot open %s: %s" % (node, error), 0)
            return None
        va.vaGetDisplayDRM.argtypes = [ctypes.c_int]
        va.vaGetDisplayDRM.restype = ctypes.c_void_p
        dpy = va.vaGetDisplayDRM(drm_fd)
        if not dpy:
            say("vaGetDisplayDRM(%s) failed (LIBVA_DRIVER_NAME=%s)" % (node,
                                                                     os.environ.get("LIBVA_DRIVER_NAME", "<unset>")), 0)
            return None
        say("no X display: using the DRM constructor on %s (surface allocation and export are the same calls)" % node, 0)
    major, minor = ctypes.c_int(), ctypes.c_int()
    status = va.vaInitialize(ctypes.c_void_p(dpy), ctypes.byref(major), ctypes.byref(minor))
    if status != 0:
        say("vaInitialize: %s (LIBVA_DRIVER_NAME=%s)" % (VA_STATUS.get(status, status),
                                                         os.environ.get("LIBVA_DRIVER_NAME", "<unset>")), 0)
        return None
    say("vaInitialize %d.%d via %s" % (major.value, minor.value, path), 0)
    vendor = va.vaQueryVendorString(ctypes.c_void_p(dpy))
    say("driver: %s" % (vendor.decode() if vendor else "?"), 0)

    profiles = (ctypes.c_int * 64)()
    count = ctypes.c_int(64)
    if va.vaQueryConfigProfiles(ctypes.c_void_p(dpy), profiles, ctypes.byref(count)) == 0:
        say("profiles: %s" % " ".join(VA_PROFILE_NAMES.get(p, str(p)) for p in profiles[:min(count.value, 64)]))

    config = None
    for profile in (7, 6, 5, 13, 19, 32):      # H264High, Main, Baseline, HEVCMain, VP9Profile1, AV1Profile0
        entrypoints = (ctypes.c_int * 32)()
        ne = ctypes.c_int(32)
        if va.vaQueryConfigEntrypoints(ctypes.c_void_p(dpy), profile, entrypoints, ctypes.byref(ne)) != 0:
            continue
        if VA_ENTRYPOINT_VLD not in list(entrypoints[:ne.value]):
            continue
        cid = ctypes.c_uint(0)
        status = va.vaCreateConfig(ctypes.c_void_p(dpy), profile, VA_ENTRYPOINT_VLD, None, 0, ctypes.byref(cid))
        if status != 0:
            say("vaCreateConfig(%s, VLD): %s" % (VA_PROFILE_NAMES.get(profile, profile),
                                                 VA_STATUS.get(status, status)))
            continue
        config = cid.value
        say("config: %s / VLD, id %u" % (VA_PROFILE_NAMES.get(profile, profile), config))
        break
    if config is None:
        say("no decodable config: cannot export a frame", 0)
        return None

    surface = ctypes.c_uint(0)
    status = va.vaCreateSurfaces(ctypes.c_void_p(dpy), VA_RT_FORMAT_YUV420, width, height,
                                 ctypes.byref(surface), 1, None, 0)
    if status != 0:
        say("vaCreateSurfaces(%dx%d): %s" % (width, height, VA_STATUS.get(status, status)), 0)
        return None
    say("surface %u: %dx%d, VA_RT_FORMAT_YUV420" % (surface.value, width, height))

    desc = VaDrmPrimeDescriptor()
    status = va.vaExportSurfaceHandle(ctypes.c_void_p(dpy), surface.value,
                                      VA_SURFACE_ATTRIB_MEM_TYPE_DRM_PRIME_2,
                                      VA_EXPORT_SURFACE_READ_ONLY, ctypes.byref(desc))
    if status != 0:
        say("vaExportSurfaceHandle(DRM_PRIME_2): %s" % VA_STATUS.get(status, status), 0)
        say("an undecoded surface may not export: the clients export after decoding, so this is not a failure of the "
            "stack", 0)
        return None

    frame = Frame()
    frame.fourcc, frame.width, frame.height = desc.fourcc, desc.width, desc.height
    say("export: %ux%u %s (0x%08x), %d layer(s), %d object(s)"
        % (desc.width, desc.height, fourcc_name(desc.fourcc), desc.fourcc, desc.num_layers, desc.num_objects), 0)
    for i in range(min(desc.num_objects, 4)):
        obj = desc.objects[i]
        where, kind = describe_fd(obj.fd)
        modifier = obj.drm_format_modifier
        say("object %d: fd %d, %u bytes, modifier 0x%x (%s), %s -> %s"
            % (i, obj.fd, obj.size, modifier,
               "LINEAR" if modifier == DRM_FORMAT_MOD_LINEAR else
               "INVALID" if modifier == DRM_FORMAT_MOD_INVALID else "tiled/compressed", kind, where))
        frame.modifier = modifier
    for layer_index in range(min(desc.num_layers, 4)):
        layer = desc.layers[layer_index]
        say("layer %d: %s, %d plane(s)" % (layer_index, fourcc_name(layer.drm_format), layer.num_planes))
        for plane_index in range(min(layer.num_planes, 4)):
            object_index, offset, pitch = layer.object_index[plane_index], layer.offset[plane_index], layer.pitch[plane_index]
            fd = desc.objects[object_index].fd
            frame.planes.append((fd, offset, pitch))
            say("  plane %d: object %d, offset %u, pitch %u" % (plane_index, object_index, offset, pitch))
    facts["va"], facts["va_dpy"], facts["surface"] = va, dpy, surface.value
    return frame


# ------------------------------------------------------------------------------------------------------ stage egl
def egl_error_text(egl):
    value = egl.eglGetError()
    return EGL_ERRORS.get(value, "0x%x" % value)


def egl_extension_text(egl, dpy):
    raw = egl.eglQueryString(dpy, EGL_EXTENSIONS)
    return raw.decode() if raw else ""


def egl_query_text(egl, dpy, which):
    raw = egl.eglQueryString(dpy, which)
    return raw.decode() if raw else "?"


def declare_egl(egl):
    egl.eglGetDisplay.argtypes = [ctypes.c_void_p]
    egl.eglGetDisplay.restype = ctypes.c_void_p
    egl.eglGetPlatformDisplay.argtypes = [ctypes.c_uint, ctypes.c_void_p, ctypes.POINTER(ctypes.c_int)]
    egl.eglGetPlatformDisplay.restype = ctypes.c_void_p
    egl.eglGetProcAddress.argtypes = [ctypes.c_char_p]
    egl.eglGetProcAddress.restype = ctypes.c_void_p
    egl.eglInitialize.argtypes = [ctypes.c_void_p, ctypes.POINTER(ctypes.c_int), ctypes.POINTER(ctypes.c_int)]
    egl.eglInitialize.restype = ctypes.c_uint
    egl.eglQueryString.argtypes = [ctypes.c_void_p, ctypes.c_int]
    egl.eglQueryString.restype = ctypes.c_char_p
    egl.eglGetError.restype = ctypes.c_int
    egl.eglBindAPI.argtypes = [ctypes.c_uint]
    egl.eglBindAPI.restype = ctypes.c_uint
    egl.eglChooseConfig.argtypes = [ctypes.c_void_p, ctypes.POINTER(ctypes.c_int), ctypes.POINTER(ctypes.c_void_p),
                                    ctypes.c_int, ctypes.POINTER(ctypes.c_int)]
    egl.eglChooseConfig.restype = ctypes.c_uint
    egl.eglCreateContext.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p, ctypes.POINTER(ctypes.c_int)]
    egl.eglCreateContext.restype = ctypes.c_void_p
    egl.eglDestroyContext.argtypes = [ctypes.c_void_p, ctypes.c_void_p]
    egl.eglCreatePbufferSurface.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.POINTER(ctypes.c_int)]
    egl.eglCreatePbufferSurface.restype = ctypes.c_void_p
    egl.eglMakeCurrent.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p]
    egl.eglMakeCurrent.restype = ctypes.c_uint


def make_current(egl, dpy):
    """A GL context to hold the texture; surfaceless when the platform has it, else a 1x1 pbuffer.

    GLES3 first (what a compositor uses), then desktop GL: on the surfaceless platform zink is happiest with a
    desktop context, and it is the API mpv's vo_gpu asks for.
    """
    extensions = egl_extension_text(egl, dpy)
    surfaceless = "EGL_KHR_surfaceless_context" in extensions
    for api, renderable, version in ((EGL_OPENGL_ES_API, EGL_OPENGL_ES3_BIT, [EGL_CONTEXT_CLIENT_VERSION, 3]),
                                     (EGL_OPENGL_API, EGL_OPENGL_BIT, [EGL_CONTEXT_MAJOR_VERSION, 3,
                                                                       EGL_CONTEXT_MINOR_VERSION, 3])):
        # A config still needs a surface type: surfaceless contexts are made current without one, but the configs
        # are only offered for a surface type that exists (pbuffer). Asking for none finds nothing at all.
        choose = [EGL_RENDERABLE_TYPE, renderable, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_NONE]
        config = ctypes.c_void_p(0)
        count = ctypes.c_int(0)
        if not egl.eglChooseConfig(dpy, (ctypes.c_int * len(choose))(*choose), ctypes.byref(config), 1,
                                   ctypes.byref(count)) or count.value < 1:
            say("eglChooseConfig(%s) found nothing: %s"
                % ("GLES3" if api == EGL_OPENGL_ES_API else "OpenGL", egl_error_text(egl)), 0)
            continue
        egl.eglBindAPI(api)
        context = egl.eglCreateContext(dpy, config, None,
                                       (ctypes.c_int * (len(version) + 1))(*(version + [EGL_NONE])))
        if not context:
            say("eglCreateContext(%s): %s" % ("GLES3" if api == EGL_OPENGL_ES_API else "OpenGL",
                                              egl_error_text(egl)), 0)
            continue
        surface = None
        if not surfaceless:
            surface = egl.eglCreatePbufferSurface(dpy, config,
                                                  (ctypes.c_int * 5)(EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE))
        if not egl.eglMakeCurrent(dpy, surface, surface, context):
            say("eglMakeCurrent: %s" % egl_error_text(egl), 0)
            return None, False
        say("a %s context is current" % ("GLES3" if api == EGL_OPENGL_ES_API else "OpenGL"), 0)
        return context, api == EGL_OPENGL_API
    return None, False


def gl_library(beside=None, desktop=False):
    """The GL a context belongs to. ANGLE ships its own libGLESv2.so next to its libEGL.so: Mesa's would be the wrong
    dispatch table for an ANGLE context."""
    candidates = []
    if beside:
        directory = os.path.dirname(beside)
        candidates += [os.path.join(directory, "libGLESv2.so"), os.path.join(directory, "libGLESv2.so.2")]
    # libGL and libGLESv2 are two dispatch tables: a desktop context goes through libGL, an ES one through
    # libGLESv2 (calling one with the other's symbols reads the wrong dispatch table).
    candidates += ["libGL.so.1", "libGLESv2.so.2", "libGLESv2.so"] if desktop else \
                  ["libGLESv2.so.2", "libGL.so.1", "libGLESv2.so"]
    for name in candidates:
        library, _ = load(name)
        if library is not None:
            library.glGetString.restype = ctypes.c_char_p
            library.glGetError.restype = ctypes.c_uint
            library.glGenTextures.argtypes = [ctypes.c_int, ctypes.POINTER(ctypes.c_uint)]
            library.glBindTexture.argtypes = [ctypes.c_uint, ctypes.c_uint]
            if hasattr(library, "glEGLImageTargetTexture2DOES"):
                library.glEGLImageTargetTexture2DOES.argtypes = [ctypes.c_uint, ctypes.c_void_p]
            return library
    return None


def gl_string(gl, name):
    value = gl.glGetString(ctypes.c_uint(name)) if gl is not None else None
    return value.decode() if value else "?"


def egl_proc(egl, name, restype=None, argtypes=None):
    """An extension function: libEGL exports only the core entry points, so eglGetProcAddress is where
    eglCreateImageKHR/eglQueryDmaBufFormatsEXT live (a plain getattr on the DSO fails with
    "undefined symbol: eglCreateImageKHR", which is what this probe used to do)."""
    restype = restype or ctypes.c_void_p
    address = egl.eglGetProcAddress(name.encode())
    if address:
        return ctypes.CFUNCTYPE(restype, *(argtypes or []))(address)
    if hasattr(egl, name):
        function = getattr(egl, name)
        function.restype = restype
        if argtypes:
            function.argtypes = argtypes
        return function
    return None


def stage_egl(facts, frame):
    """Mesa's EGL imports the frame: EGL_LINUX_DMA_BUF_EXT, the import mpv, VLC and GStreamer make."""
    if facts.get("display"):
        section("egl - Mesa's EGL on X11 imports the frame (mpv's path)")
    else:
        section("egl - Mesa's EGL, surfaceless, imports the frame (mpv's import without a window)")
    if frame is None:
        say("no exported frame (stage va): nothing to import", 0)
        return
    egl, path = load("libEGL.so.1")
    if egl is None:
        return
    declare_egl(egl)
    create_image = egl_proc(egl, "eglCreateImageKHR", ctypes.c_void_p,
                            [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_uint, ctypes.c_void_p,
                             ctypes.POINTER(ctypes.c_int)])
    destroy_image = egl_proc(egl, "eglDestroyImageKHR", ctypes.c_uint, [ctypes.c_void_p, ctypes.c_void_p])
    query_formats = egl_proc(egl, "eglQueryDmaBufFormatsEXT", ctypes.c_uint,
                             [ctypes.c_void_p, ctypes.c_int, ctypes.POINTER(ctypes.c_int),
                              ctypes.POINTER(ctypes.c_int)])
    query_modifiers = egl_proc(egl, "eglQueryDmaBufModifiersEXT", ctypes.c_uint,
                               [ctypes.c_void_p, ctypes.c_int, ctypes.c_int, ctypes.POINTER(ctypes.c_uint64),
                                ctypes.POINTER(ctypes.c_uint32), ctypes.POINTER(ctypes.c_int)])
    if create_image is None:
        say("this libEGL has no eglCreateImageKHR, not even through eglGetProcAddress", 0)
        return

    if facts.get("display"):
        dpy = egl.eglGetDisplay(ctypes.c_void_p(facts["display"]))
    else:
        # No X display (SSH, a headless debug run): the same Mesa EGL and the same dma-buf import on its surfaceless
        # platform. mpv's crash is in this import, and it does not need the window to happen.
        dpy = egl.eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, None, None)
        if not dpy:
            say("eglGetPlatformDisplay(SURFACELESS_MESA) -> none (%s)" % egl_error_text(egl), 0)
            return
    major, minor = ctypes.c_int(), ctypes.c_int()
    if not egl.eglInitialize(dpy, ctypes.byref(major), ctypes.byref(minor)):
        say("eglInitialize: %s" % egl_error_text(egl), 0)
        return
    say("EGL %d.%d from %s" % (major.value, minor.value, path), 0)
    say("EGL_VENDOR  %s" % egl_query_text(egl, dpy, EGL_VENDOR), 0)
    say("EGL_VERSION %s" % egl_query_text(egl, dpy, EGL_VERSION), 0)
    extensions = egl_extension_text(egl, dpy)
    for name in ("EGL_EXT_image_dma_buf_import", "EGL_EXT_image_dma_buf_import_modifiers",
                 "EGL_MESA_image_dma_buf_export", "EGL_KHR_surfaceless_context",
                 "EGL_ANDROID_image_native_buffer", "EGL_EXT_platform_x11"):
        say("%-36s %s" % (name, "yes" if name in extensions else "NO"))

    importable = []
    if "EGL_EXT_image_dma_buf_import_modifiers" in extensions and query_formats is not None:
        count = ctypes.c_int(0)
        query_formats(dpy, 0, None, ctypes.byref(count))
        formats = (ctypes.c_int * max(count.value, 1))()
        query_formats(dpy, count.value, formats, ctypes.byref(count))
        importable = list(formats[:count.value])
        say("importable formats (%d): %s" % (count.value, " ".join(fourcc_name(f) for f in importable)))
        say("the frame's %s is %simportable" % (fourcc_name(frame.fourcc),
                                                "" if frame.fourcc in importable else "NOT "))
        if frame.fourcc in importable and query_modifiers is not None:
            count = ctypes.c_int(0)
            query_modifiers(dpy, frame.fourcc, 0, None, None, ctypes.byref(count))
            modifiers = (ctypes.c_uint64 * max(count.value, 1))()
            external_only = (ctypes.c_uint32 * max(count.value, 1))()
            query_modifiers(dpy, frame.fourcc, count.value, modifiers, external_only,
                            ctypes.byref(count))
            shown = ["0x%x%s" % (modifiers[i], " ext-only" if external_only[i] else "")
                     for i in range(min(count.value, 8))]
            say("modifiers it accepts: %s%s" % (" ".join(shown) or "none", " ..." if count.value > 8 else ""))
            say("the frame's modifier 0x%x is %sin that list"
                % (frame.modifier or 0, "" if (frame.modifier or 0) in list(modifiers[:count.value]) else "NOT "))

    context, desktop = make_current(egl, dpy)
    gl = gl_library(desktop=desktop)
    if context:
        say("GL: %s | %s" % (gl_string(gl, 0x1F01), gl_string(gl, 0x1F02)))

    def import_image(attributes, label, external):
        values = (ctypes.c_int * len(attributes))(*attributes)
        image = create_image(dpy, None, EGL_LINUX_DMA_BUF_EXT, None, values)
        if not image:
            say("%s: eglCreateImageKHR -> NO IMAGE (%s)" % (label, egl_error_text(egl)))
            return
        say("%s: eglCreateImageKHR ok" % label)
        if gl is None or context is None:
            return
        texture = ctypes.c_uint(0)
        target = GL_TEXTURE_EXTERNAL_OES if external else GL_TEXTURE_2D
        gl.glGenTextures(1, ctypes.byref(texture))
        gl.glBindTexture(target, texture.value)
        if hasattr(gl, "glEGLImageTargetTexture2DOES"):
            say("%s: glEGLImageTargetTexture2DOES(%s, %u)"
                % (label, "GL_TEXTURE_EXTERNAL_OES" if external else "GL_TEXTURE_2D", texture.value))
            gl.glEGLImageTargetTexture2DOES(target, ctypes.c_void_p(image))
            error = gl.glGetError()
            say("%s: glGetError 0x%x%s" % (label, error, "" if error == 0 else "   <-- FAILED"))
        (destroy_image or egl.eglDestroyImageKHR)(dpy, ctypes.c_void_p(image))

    if frame.planes:
        fd, offset, pitch = frame.planes[0]
        modifiers = []
        low = high = 0
        if frame.modifier not in (None, DRM_FORMAT_MOD_INVALID):
            low, high = frame.modifier & 0xffffffff, (frame.modifier >> 32) & 0xffffffff
            modifiers = [EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT, low, EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT, high]
        base = [EGL_LINUX_DRM_FOURCC_EXT, frame.fourcc, EGL_WIDTH, frame.width, EGL_HEIGHT, frame.height,
                EGL_DMA_BUF_PLANE0_FD_EXT, fd, EGL_DMA_BUF_PLANE0_OFFSET_EXT, offset,
                EGL_DMA_BUF_PLANE0_PITCH_EXT, pitch]
        import_image(base + modifiers + [EGL_NONE], "plane 0 on its own", False)
        if len(frame.planes) > 1:
            fd1, offset1, pitch1 = frame.planes[1]
            two = base + modifiers + [EGL_DMA_BUF_PLANE1_FD_EXT, fd1,
                                      EGL_DMA_BUF_PLANE1_OFFSET_EXT, offset1,
                                      EGL_DMA_BUF_PLANE1_PITCH_EXT, pitch1]
            if modifiers:
                # Every plane carries its own modifier attributes; plane 1 without them is EGL_BAD_MATCH even when
                # plane 0 has them - and this two-plane import is exactly what mpv makes.
                two += [EGL_DMA_BUF_PLANE1_MODIFIER_LO_EXT, low,
                        EGL_DMA_BUF_PLANE1_MODIFIER_HI_EXT, high]
            import_image(two + [EGL_NONE], "both planes as one image", True)
    if context:
        egl.eglMakeCurrent(dpy, None, None, None)
        egl.eglDestroyContext(dpy, ctypes.c_void_p(context))


# ----------------------------------------------------------------------------------------------------- stage dri3
def xcb_connection():
    xcb, _ = load("libxcb.so.1")
    if xcb is None:
        return None
    xcb.xcb_connect.argtypes = [ctypes.c_char_p, ctypes.POINTER(ctypes.c_int)]
    xcb.xcb_connect.restype = ctypes.c_void_p
    xcb.xcb_connection_has_error.argtypes = [ctypes.c_void_p]
    xcb.xcb_connection_has_error.restype = ctypes.c_int
    xcb.xcb_generate_id.argtypes = [ctypes.c_void_p]
    xcb.xcb_generate_id.restype = ctypes.c_uint
    xcb.xcb_request_check.argtypes = [ctypes.c_void_p, ctypes.c_void_p]
    xcb.xcb_request_check.restype = ctypes.c_void_p
    screen = ctypes.c_int()
    connection = xcb.xcb_connect(None, ctypes.byref(screen))
    if not connection or xcb.xcb_connection_has_error(ctypes.c_void_p(connection)):
        say("cannot connect with libxcb", 0)
        return None
    return xcb, connection


def dri3_pixmap_from_frame(facts, frame, depth):
    """DRI3 PixmapFromBuffer, exactly as gl::XPixmapFromNativePixmap does it. Returns the X pixmap id or None."""
    loaded = xcb_connection()
    if loaded is None or not frame.planes:
        return None
    xcb, connection = loaded
    dri3, _ = load("libxcb-dri3.so.0")
    if dri3 is None:
        return None
    dri3.xcb_dri3_pixmap_from_buffer_checked.argtypes = [
        ctypes.c_void_p, ctypes.c_uint, ctypes.c_uint, ctypes.c_uint32, ctypes.c_uint16, ctypes.c_uint16,
        ctypes.c_uint16, ctypes.c_uint8, ctypes.c_uint8, ctypes.c_int]
    dri3.xcb_dri3_pixmap_from_buffer_checked.restype = ctypes.c_void_p
    fd, offset, pitch = frame.planes[0]
    pixmap = xcb.xcb_generate_id(ctypes.c_void_p(connection))
    cookie = dri3.xcb_dri3_pixmap_from_buffer_checked(ctypes.c_void_p(connection), pixmap,
                                                      ctypes.c_uint(facts.get("root", 0)), pitch * frame.height,
                                                      frame.width, frame.height, pitch, depth, 32, fd)
    error = xcb.xcb_request_check(ctypes.c_void_p(connection), cookie)
    if error:
        code = ctypes.cast(error, ctypes.POINTER(ctypes.c_ubyte))[1]
        say("PixmapFromBuffer(%ux%u %s, depth %d, pitch %u) -> X error %d   <-- the X server refused the frame"
            % (frame.width, frame.height, fourcc_name(frame.fourcc), depth, pitch, code), 0)
        return None
    say("PixmapFromBuffer(%ux%u %s, depth %d, pitch %u) -> accepted, pixmap %u"
        % (frame.width, frame.height, fourcc_name(frame.fourcc), depth, pitch, pixmap), 0)
    return pixmap


def stage_dri3(facts, frame):
    section("dri3 - this X server's side of the same frame")
    if frame is None:
        say("no exported frame (stage va): nothing to import", 0)
        return
    frame = pixmap_frame(frame)
    if frame is None:
        return
    depth = 32 if frame.bgra_like() else 24
    pixmap = dri3_pixmap_from_frame(facts, frame, depth)
    if pixmap is None:
        return

    loaded = xcb_connection()
    if loaded is None:
        return
    xcb, connection = loaded
    dri3, _ = load("libxcb-dri3.so.0")
    if dri3 is None:
        say("libxcb-dri3 is not there (sudo apt install libxcb-dri3-0)", 0)
        return
    dri3.xcb_dri3_buffer_from_pixmap.argtypes = [ctypes.c_void_p, ctypes.c_uint]
    dri3.xcb_dri3_buffer_from_pixmap.restype = ctypes.c_void_p
    dri3.xcb_dri3_buffer_from_pixmap_reply.argtypes = [ctypes.c_void_p, ctypes.c_void_p,
                                                       ctypes.POINTER(ctypes.c_void_p)]
    dri3.xcb_dri3_buffer_from_pixmap_reply.restype = ctypes.c_void_p
    dri3.xcb_dri3_buffer_from_pixmap_reply_fds.argtypes = [ctypes.c_void_p, ctypes.c_void_p]
    dri3.xcb_dri3_buffer_from_pixmap_reply_fds.restype = ctypes.POINTER(ctypes.c_int)

    raw = ctypes.c_void_p()
    cookie = dri3.xcb_dri3_buffer_from_pixmap(ctypes.c_void_p(connection), pixmap)
    reply = dri3.xcb_dri3_buffer_from_pixmap_reply(ctypes.c_void_p(connection), cookie, ctypes.byref(raw))
    if not reply:
        say("BufferFromPixmap -> no reply: a client sampling this pixmap gets nothing", 0)
        return
    header = ctypes.cast(ctypes.c_void_p(reply), ctypes.POINTER(Dri3BufferFromPixmapReply)).contents
    fds = dri3.xcb_dri3_buffer_from_pixmap_reply_fds(ctypes.c_void_p(connection), ctypes.c_void_p(reply))
    where, kind = describe_fd(fds[0])
    original = frame.planes[0][0]
    say("BufferFromPixmap -> %ux%u, stride %u, depth %u, bpp %u, fd %d (%s)"
        % (header.width, header.height, header.stride, header.depth, header.bpp, fds[0], kind), 0)
    say("fd -> %s" % where)
    if kind != "dma-buf":
        say("that is not the frame's pixels: a client importing it (glXBindTexImageEXT) gets a %s and fails" % kind)
    elif same_buffer(fds[0], original):
        say("the frame's own dma-buf (a dup): a sampling client imports exactly the decoded buffer")
    else:
        say("a dma-buf, but not the one the frame came in as: a sampling client would read a copy")


# ---------------------------------------------------------------------------------------------------- stage angle
def find_angle():
    for pattern in ("/opt/google/chrome*/libEGL.so*", "/opt/google/chrome*/libEGL.so",
                    "/usr/lib/chromium*/libEGL.so", "/usr/lib/chromium-browser/libEGL.so"):
        matches = [p for p in sorted(glob.glob(pattern)) if not p.endswith(".1")]
        if matches:
            return matches[0]
    return None


def stage_angle(facts, frame, angle_path):
    """ANGLE's EGL, in Chrome's own order: the three calls of NativePixmapEGLX11Binding."""
    section("angle - Chrome's own EGL, in Chrome's own order")
    if frame is None:
        say("no exported frame (stage va): nothing to import", 0)
        return
    frame = pixmap_frame(frame)
    if frame is None:
        return
    path = angle_path or find_angle()
    if not path:
        say("no ANGLE libEGL.so found (install Chrome, or pass --angle /path/to/libEGL.so)", 0)
        return
    say("ANGLE: %s" % path, 0)
    egl, _ = load(path)
    if egl is None:
        return
    declare_egl(egl)
    egl.eglGetPlatformDisplayEXT.argtypes = [ctypes.c_uint, ctypes.c_void_p, ctypes.POINTER(ctypes.c_int)]
    egl.eglGetPlatformDisplayEXT.restype = ctypes.c_void_p
    egl.eglCreatePixmapSurface.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p,
                                           ctypes.POINTER(ctypes.c_int)]
    egl.eglCreatePixmapSurface.restype = ctypes.c_void_p
    egl.eglBindTexImage.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_int]
    egl.eglBindTexImage.restype = ctypes.c_uint

    attributes = (ctypes.c_int * 5)(EGL_PLATFORM_ANGLE_TYPE_ANGLE, EGL_PLATFORM_ANGLE_TYPE_OPENGL_ANGLE,
                                    EGL_NONE, 0, 0)
    dpy = egl.eglGetPlatformDisplayEXT(EGL_PLATFORM_ANGLE_ANGLE, ctypes.c_void_p(facts["display"]), attributes)
    if not dpy:
        say("eglGetPlatformDisplayEXT(ANGLE, OpenGL backend): no display (%s)" % egl_error_text(egl), 0)
        return
    major, minor = ctypes.c_int(), ctypes.c_int()
    if not egl.eglInitialize(dpy, ctypes.byref(major), ctypes.byref(minor)):
        say("eglInitialize: %s" % egl_error_text(egl), 0)
        return
    say("ANGLE EGL %d.%d, version %s" % (major.value, minor.value, egl_query_text(egl, dpy, EGL_VERSION)), 0)
    extensions = egl_extension_text(egl, dpy)
    has_dmabuf = "EGL_EXT_image_dma_buf_import" in extensions
    say("EGL_EXT_image_dma_buf_import %s  <- what would make Chrome take the dma-buf path instead of this one"
        % ("present" if has_dmabuf else "ABSENT"), 0)

    context, _desktop = make_current(egl, dpy)
    say("context is current" if context else "no context: eglBindTexImage needs one", 0)

    has_alpha = frame.bgra_like()
    depth = 32 if has_alpha else 24
    choose = [EGL_BUFFER_SIZE, 32 if has_alpha else 24,
              EGL_ALPHA_SIZE, 8 if has_alpha else 0,
              EGL_BLUE_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_RED_SIZE, 8,
              EGL_SURFACE_TYPE, EGL_PIXMAP_BIT,
              EGL_BIND_TO_TEXTURE_RGBA if has_alpha else EGL_BIND_TO_TEXTURE_RGB, EGL_TRUE,
              EGL_NONE]
    config = ctypes.c_void_p(0)
    count = ctypes.c_int(0)
    chosen = egl.eglChooseConfig(dpy, (ctypes.c_int * len(choose))(*choose), ctypes.byref(config), 1,
                                 ctypes.byref(count))
    if not chosen or count.value < 1:
        say("1/3 eglChooseConfig(EGL_PIXMAP_BIT, EGL_BIND_TO_TEXTURE_%s=TRUE): nothing   <-- STEP 1 FAILS (%s)"
            % ("RGBA" if has_alpha else "RGB", egl_error_text(egl)), 0)
        return
    say("1/3 eglChooseConfig(EGL_PIXMAP_BIT, EGL_BIND_TO_TEXTURE_%s=TRUE): a config" % (
        "RGBA" if has_alpha else "RGB"), 0)

    pixmap = dri3_pixmap_from_frame(facts, frame, depth)
    if pixmap is None:
        say("2/3 skipped: no X pixmap to make a surface from", 0)
        return
    texture_format = EGL_TEXTURE_RGBA if has_alpha else EGL_TEXTURE_RGB
    surface = egl.eglCreatePixmapSurface(dpy, config, ctypes.c_void_p(pixmap),
                                         (ctypes.c_int * 5)(EGL_TEXTURE_FORMAT, texture_format,
                                                            EGL_TEXTURE_TARGET_EXT, EGL_TEXTURE_2D, EGL_NONE))
    if not surface:
        say("2/3 eglCreatePixmapSurface(X pixmap %u): NO surface   <-- STEP 2 FAILS (%s)"
            % (pixmap, egl_error_text(egl)), 0)
        return
    say("2/3 eglCreatePixmapSurface(X pixmap %u): ok" % pixmap, 0)

    gl = gl_library(path)
    texture = ctypes.c_uint(0)
    if gl is not None:
        gl.glGenTextures(1, ctypes.byref(texture))
        gl.glBindTexture(GL_TEXTURE_2D, texture.value)
    if not egl.eglBindTexImage(dpy, surface, EGL_BACK_BUFFER):
        say("3/3 eglBindTexImage: EGL_FALSE   <-- STEP 3 FAILS (%s)" % egl_error_text(egl), 0)
        return
    say("3/3 eglBindTexImage: ok, texture %u holds the frame   <-- Chrome's X11 import works"
        % texture.value, 0)


def synthetic_frame(width, height, why=None):
    """A plain BGRA buffer in memory, for when no decoded frame can be exported.

    It is not a dma-buf: only the X server's side of the import can be tested with it (it maps and copies whatever
    descriptor it is given), which is still the half a log cannot show. The EGL stages need a real one.
    """
    if not hasattr(os, "memfd_create"):
        return None
    try:
        fd = os.memfd_create("xdesk-import-probe", 0)
    except OSError:
        return None
    pitch = width * 4
    os.ftruncate(fd, pitch * height)     # sparse: reads as zeros, and the server copies it once
    frame = Frame()
    frame.fourcc = 0x34325241          # ARGB8888: BGRA bytes, what the server copies a row at a time
    frame.width, frame.height = width, height
    frame.planes = [(fd, 0, pitch)]
    frame.modifier = DRM_FORMAT_MOD_INVALID
    say(why or "no decoded frame: using a plain memory buffer at %dx%u - the X server's side can be tested, EGL's "
        "cannot" % (width, height), 0)
    return frame


def pixmap_frame(frame):
    """The frame to hand to a 32bpp X pixmap, and a line to print when it is not the decoder's own.

    An X pixmap from a dma-buf is 32 bits a pixel (tod-glamor.c: bpp 32, stride at least width*4) because the server
    copies rows of it; an NV12 frame's rows are 1.5 bytes a pixel, so the server's BadAlloc is the correct answer for
    that frame and not something to work around. Chrome never asks the X server to hold one: it asks the decoder for
    ARGB and gets BGRA rows. The steps below test calls, not pixels, so any 32bpp buffer answers them.
    """
    if frame is None or frame.bgra_like():
        return frame
    row = "stride %u B against width*4 = %u B" % (frame.planes[0][2] if frame.planes else 0, frame.width * 4)
    stand = synthetic_frame(frame.width, frame.height,
                            "the exported frame is %s (%s): no 32bpp X pixmap can hold it, so this step uses a plain "
                            "32bpp buffer in its place - Chrome's frame here is the driver's VA_RT_FORMAT_RGB32 VPP "
                            "output (BGRA), which linux/hwvideo/va-probe.c exports"
                            % (fourcc_name(frame.fourcc), row))
    return stand


def main():
    parser = argparse.ArgumentParser(description="name the failing step of a zero-copy dma-buf import")
    parser.add_argument("--only", default="x11,va,dri3,egl,angle",
                        help="stages to run, comma separated: x11,va,dri3,egl,angle")
    parser.add_argument("--width", type=int, default=1920)
    parser.add_argument("--height", type=int, default=1080)
    parser.add_argument("--angle", default=None, help="path to ANGLE's libEGL.so (default: find Chrome's)")
    arguments = parser.parse_args()
    stages = [s.strip() for s in arguments.only.split(",") if s.strip()]

    facts = {}
    if "x11" in stages or "va" in stages or "dri3" in stages or "angle" in stages:
        stage_x11(facts)
    decoded = stage_va(facts, arguments.width, arguments.height) if "va" in stages else None
    if not facts.get("display"):
        # The frame, its export and Mesa's EGL dma-buf import need no X (EGL's surfaceless platform is the same
        # import mpv makes); only the X server's side and ANGLE's need the display.
        for stage in ("dri3", "angle"):
            if stage in stages:
                say("\n%s: skipped, there is no X display to ask (the VA stage above needs none)" % stage, 0)
        stages = [s for s in stages if s not in ("dri3", "angle")]
    # The X server's and ANGLE's steps need a 32bpp frame, which they make for themselves when the decoder exported
    # something else (pixmap_frame). Mesa's EGL needs the decoder's own dma-buf: a memory buffer is not one.
    frame = decoded
    if frame is None and stages:
        frame = synthetic_frame(arguments.width, arguments.height)
    if "dri3" in stages:
        stage_dri3(facts, frame)
    if "egl" in stages and decoded is not None:
        stage_egl(facts, decoded)
    elif "egl" in stages:
        say("\nthe egl stage needs the frame the driver exported: play a video (/dev/kgsl-3d0) and run this again", 0)
    if "angle" in stages:
        stage_angle(facts, frame, arguments.angle)
    print("\n== done", flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
