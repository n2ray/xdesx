# Hardware video decoding in the built-in Ubuntu

Everything that decodes video in the built-in Ubuntu - Chrome, Firefox, mpv, VLC, GStreamer, anything else that speaks
VA-API - decodes on the phone's decoder, with no flags, no wrapper and no `LD_PRELOAD` of its own. Three things make
that happen, and all three are the system's:

| Piece | Where | What it does |
|---|---|---|
| `libdrm.so.2` (`libdrm-compat.c`) | `/usr/lib/xdesk/libdrm/`, first in the loader's search order | makes the phone's GPU node (`/dev/kgsl-3d0`) a DRM render node: `drmGetVersion` says `kgsl`, `drmGetNodeTypeFromFd` says render node, `drmGetDevices2` lists it as PCI, and `drmIoctl` answers `DRM_IOCTL_VERSION`/`DRM_IOCTL_GET_CAP` |
| the VA-API driver (`va-facade.cc`) | `/usr/lib/aarch64-linux-gnu/dri/termuxva_drv_video.so` and `kgsl_drv_video.so` | what libva finds on its own; opens the real driver (the GPU bundle's `video/backend/` copy first - the build the app that installed this facade ships, on every session whatever Vulkan driver is chosen - then `xdesk-gpu`'s install under `/usr/local/lib/xdesk-hwvideo/`) `RTLD_LOCAL`, so it does not collide with the application's own Mesa |
| DRI3 `Open` and `BuffersFromPixmap` | the X server (`lorie/InitOutput.c`, `lorie/tod-glamor.c`) | `Open` hands a client the GPU node it is to render on - without it Mesa has no device on an X display at all; `BuffersFromPixmap` hands a client the dma-buf behind a pixmap it drew, so the client samples a decoded frame on the GPU instead of through the CPU |

## Why each one is needed

A phone has a GPU but no DRM device. Under Android the GPU is a character device that the GPU driver opens by name
(`/dev/kgsl-3d0` on Qualcomm), and every Linux program that wants a GPU asks libdrm for one instead: libva opens a
display on a render node, GBM probes the node's capabilities, Mesa's loader takes the driver name from
`drmGetVersion`, and Chromium's VA-API discovery skips every device that is not on a PCI bus. libdrm will not accept
the KGSL node (no `renderD*` name, no DRM subsystem in sysfs, no PCI identity), so nothing would find the GPU at all.

`libdrm-compat.c` answers those few lookups for that node and passes every other page through to the distribution's
own libdrm, which it loads underneath itself - an absolute `NEEDED` entry, `/usr/lib/aarch64-linux-gnu/libdrm.so.2`. It
is installed in a directory that `/etc/ld.so.conf.d/00-xdesk-hwvideo.conf` names first, which makes it the
`libdrm.so.2` that every process gets: no `LD_PRELOAD` (which glibc honours in set-user-ID programs too, and which any
process can drop), no per-application wrapper, no environment variable. `apt` still keeps the real libdrm up to date
underneath; removing that one file (or the package) puts the distribution's libdrm back.

That absolute entry is what makes `libdrm2` a dependency of `xdesk-core` (a fresh Ubuntu does not have it until
something asks), and what keeps the search-order entry conditional: `xdesk-core`'s postinst writes
`/etc/ld.so.conf.d/00-xdesk-hwvideo.conf` only while `/usr/lib/aarch64-linux-gnu/libdrm.so.2` is there. Without that
file our libdrm cannot load, and because it would be the libdrm of the whole system, *nothing* that links libdrm could
start - not only the programs that decode video. Missing, the override is simply absent and hardware decoding is off.

libva, then, has two ways to name a driver. On a DRM display it asks `drmGetVersion` - `kgsl` - and looks for
`kgsl_drv_video.so` in its own driver directory; on an X11 display it cannot ask the server anything, so the session's
`LIBVA_DRIVER_NAME=termuxva` names it. Both names are the same file here.

The real driver is a whole libgallium, and libva loads drivers `RTLD_GLOBAL`: into the same namespace as the
application's own Mesa (Zink on Vulkan, which is what draws the desktop). Two libgalliums in one namespace call each
other's symbols. The small DSO libva opens instead opens the real one `RTLD_LOCAL`, and that is over.

The two names in libva's directory are this package's, and nothing else's. lfdevs' Mesa tarball - which `xdesk-gpu`
unpacks over the whole system - carries a `dri/termuxva_drv_video.so` of its own, a symlink into its libgallium, and
unpacked there it stood in for the facade: libva then loaded that gallium globally, the very collision above, and the
phone decoded with a driver that was not even XDesk's build. `xdesk-gpu` unpacks everything in that tarball except these
two names; the package keeps its own copy at `/usr/lib/xdesk/hwvideo/va-facade.so`, and its postinst - and its trigger
on `/usr/lib/aarch64-linux-gnu/dri`, for what a version up to 16 left, or a package that put the directory back - restores
both files from it.

A decoded frame then has to reach the screen without a copy. The client (Chrome, mpv, anyone) exports the VA surface as
a dma-buf and creates an X pixmap from it with DRI3; the X server imports it as a `LorieBuffer` and composites from
there. For the client to *sample* that pixmap on the GPU it asks the server for the buffer behind it - DRI3
`BuffersFromPixmap` - and imports the file descriptor itself. The server used to refuse (Mesa's GLX then drew nothing,
which is why a client-side shim in Chrome used to upload the frames through the CPU); it now answers with the client's
own dma-buf, so the server is no longer what stands in the way - what a client then does with that descriptor is the
client's own import path, and those are the next things to fix (Chrome's is refused, mpv's crashes: see "Where a
decoded frame stops being zero-copy"). Under glamor that hook also
carries the fence protocol for Android's producer frames; those keep it, a client's own dma-buf gets its buffer.

Before any of that, a client has to find the GPU at all, and on an X display it asks the server for it. Mesa's EGL
(`dri3_x11_connect`) and GLX (`dri3_create_screen`) both start with `x11_dri3_open`: a DRI3 `Open` that the server
answers BadMatch leaves them without a device - EGL says "Could not get DRI3 device", GLX "screen 0 does not appear to
be DRI3 capable", and the client draws with llvmpipe. Chrome's GBM on X11 cannot make a native pixmap from such a
server either, which is where "Could not find SharedImageBackingFactory" and the restarting GPU process came from. The
X server now opens the node it is drawing on for each client that asks: `/dev/dri/renderD128` where there is one (a
Linux PC), else `/dev/kgsl-3d0`, else `/dev/mali0`, and BadMatch only when none of them opens. What Mesa does with
that descriptor is the lookup it does everywhere else: `drmGetVersion` answers `kgsl` (the libdrm above), so the DRI
driver is `kgsl_dri.so`, the freedreno driver Ubuntu ships next to `zink_dri.so`; the session's
`MESA_LOADER_DRIVER_OVERRIDE=zink` makes it Zink on Turnip, which is what draws the desktop. Neither choice is llvmpipe,
so no `drirc` entry or driver mapping is needed - with or without the session's override, an X client lands on the GPU.

## Where a decoded frame stops being zero-copy

Decoding on the phone is solved; sampling the decoded frame on the GPU is not, for Chrome. The frame is a dma-buf, and
a client samples it by importing that dma-buf as a texture. Chrome on X11 has exactly two ways to do that, and both are
chosen from what its EGL display says, not from what the X server can do
(`ui/ozone/platform/x11/x11_surface_factory.cc`, `GetNativePixmapSupportType`):

| Chrome's route | Chosen when | What it does | State here |
|---|---|---|---|
| dma-buf straight into EGL (`NativePixmapEGLBinding`) | the EGL display has `EGL_EXT_image_dma_buf_import` | `eglCreateImageKHR(EGL_LINUX_DMA_BUF_EXT)`, `glEGLImageTargetTexture2DOES` | never taken with the session as it is: Chrome's GL display is ANGLE's, and ANGLE's OpenGL (GLX) backend does not advertise that extension - only its Vulkan backend does (`src/libANGLE/renderer/vulkan/linux/DisplayVkLinux.cpp`, `generateExtensions`: it needs `VK_EXT_external_memory_dma_buf` **and** `VK_EXT_image_drm_format_modifier` on the device) |
| an X pixmap (`NativePixmapEGLX11Binding`) | DRI3 and GLX are both present | DRI3 `PixmapFromBuffer`, `eglCreatePixmapSurface`, `eglBindTexImage` | what runs, and what fails - below |

Which *pixel format* Chrome asks the decoder for follows from that, and it is why the driver log of that run is full of
RGB32 surfaces: `media/mojo/services/gpu_mojo_media_client_linux.cc`, `GetPreferredRenderableFourccs` offers NV12 and
P010 to the decoder only when the GL stack says it can import them (`gpu_feature_info.supports_nv12_gl_native_pixmap`,
i.e. `EGL_EXT_image_dma_buf_import`), and always offers AR24 and BGR4 ("Support 1-copy argb textures"). On this X11
server it picks AR24, so `VaapiVideoDecoder` allocates `VA_RT_FORMAT_RGB32` surfaces
(`media/gpu/vaapi/vaapi_video_decoder.cc`, `AllocateCustomFrame`, `PIXEL_FORMAT_ARGB`) and our driver's VideoProc
pipeline fills them from NV12 (`format=0x20000` in `tva-va: create surfaces`, `format=111` in `allocate surface` =
PIPE_FORMAT_A8R8G8B8; the decoder's own frames stay `format=134`, NV12). `native_pixmap_egl_x11_binding.cc` takes
BGRA/BGRX only, so a BGRA frame from the VPP is exactly what the X11 route needs - ARGB, not NV12, is the format this
server has to be good at.

On every composited frame Chrome is refused a GL representation of the frame it just decoded
(`gpu/command_buffer/service/shared_image/ozone_image_backing.cc`, `ProduceSkiaGanesh`, once per frame: 1145 in the
19 s Turnip run, and `shared_image_manager.cc` reports the backing as incompatible right after), and it composites
that frame through the CPU instead. That is the 94 % of a core and the 2.8 % dropped frames. All three of the X11
binding's refusals - the pixmap, the EGL config, the EGL surface, the texture bind - are `VLOG(1)`, so the reason is
invisible at `--log-level=0`; `--vmodule=native_pixmap_egl_x11_binding=1` prints it, and `hwvideo-debug.sh` runs it.
So do the two drivers' own logs in the same run (`DMD_VA_PROBE=1 DMD_VA_LOG=1`: what Chrome asked VA-API for, and what
the export produced), which is what pairs the frame with the refusal.

Neither side of the pixmap route is refused by this repository's code before it reaches ANGLE:
`todGlamorPixmapFromFds` (`lorie/tod-glamor.c`) takes one fd, `bpp` 32, a stride that holds a row and a linear or
unspecified modifier, and `todGlamorFdsFromPixmap` answers `BuffersFromPixmap` with the client's own dma-buf, so
`glXBindTexImageEXT` (Mesa: `src/glx/glxcmds.c`, `dri_bind_tex_image`, then
`src/gallium/frontends/dri/loader_dri3_helper.c`, `loader_dri3_get_pixmap_buffer`) has something to import. What is
left over is on the other side: whether ANGLE can make a pixmap surface out of a DRI3 pixmap on this server at all,
whether `eglBindTexImage` on it reaches the client's own context, and whether Zink can import what comes back. The
probe answers each of those three with the call's own return value - that, and not another log, is what says which one
to fix.

Two consequences worth knowing before the next round:

- The only route that avoids all of this is ANGLE's Vulkan backend, which advertises `EGL_EXT_image_dma_buf_import`
  when Turnip has both Vulkan extensions - it does. ANGLE also takes a default backend from the environment
  (`ANGLE_DEFAULT_PLATFORM=vulkan`, `src/libANGLE/Display.cpp`, `GetDisplayTypeFromEnvironment`), and Chrome passes no
  backend attribute unless told to, so that variable is the one way to give every Chromium-based application the
  Vulkan route without a flag. It has not been run on the phone yet, so it is a one-line experiment in
  `hwvideo-debug.sh`, not a change to the session.
- Until the frame is imported, a decoded frame costs more than a software one: the server's own import of a foreign
  pixmap is eager (`tod-glamor.c`, `todImportaAhb`: two AHardwareBuffers, two EGL images, two textures and a
  full-frame copy per pixmap), so a client that creates a pixmap from every frame and then throws it away pays for all
  of that in the X server as well. That is measured by `xdesx-gpu-run` runs, not assumed.

`glxgears` at 2557 fps on Turnip (60 on the vendor Vulkan) is not Zink ignoring the swap interval nor this server's
Present: the session exports `vblank_mode=0` (`lorie-app/src/main/assets/linux/xdesk-session`), so no client swaps in
step with anything unless it asks, and the frame-rate cap that holds the others lives in `linux/vendor-wsi`'s layer
reading the root's `_XDESX_FRAME_CAP` - a layer only the vendor Vulkan path loads. Mesa's WSI on Turnip never sees it.
The check is `vblank_mode=1 glxgears`: at the screen's rate the server paces correctly and the rest is the session's
choice.

## What is left for a program, if anything

- Chrome: `--no-sandbox` (the container has no user namespaces, so its sandbox cannot run; no file of Chrome's carries
  a flag). That is all - `linux/packages/xdesk-core/usr/bin/google-chrome-stable` adds it.
- Chromium: `--no-sandbox` in `/etc/chromium.d/xdesk`, which `xdesk-session` writes.
- Firefox: `MOZ_DRM_DEVICE=/dev/kgsl-3d0` (its decode device normally comes from the EGL device string, and there is
  no EGL device to name here). `xdesk-session` exports it; `xdesk-core`'s postinst adds it to `/etc/environment` for
  sessions started outside the desktop (SSH).
- mpv, VLC, GStreamer on an X display: `LIBVA_DRIVER_NAME=termuxva`, from the same two places.
- Qualcomm's Vulkan driver (**Global Settings → Linux → Linux graphics driver**, `XDESX_VENDOR_VULKAN=1`) cannot carry
  video: it has no `VK_EXT_external_memory_dma_buf`, so a decoded frame cannot be imported as an image - no zero-copy,
  and Zink on it reports no dma-buf support at all. Hardware video needs Mesa Turnip.

Everything else (`TERMUX_VA_*`, `XDESK_VA_*`, `DMD_AV1_*` in `xdesk-session`) are switches of XDesk's build of the
driver itself (`linux/chrome-va`), and are in the session environment so that every program gets the same ones.

## Verifying on a phone

```
sudo apt install vainfo mpv gstreamer1.0-tools gstreamer1.0-va gstreamer1.0-gl mesa-utils-extra x11-utils
linux/hwvideo/phone-check.sh                       # a) EGL renderer, b) DRI3 + DRI3Open, c) mpv, d) e) Chrome, PASS/FAIL
linux/hwvideo/hwvideo-debug.sh                     # why a frame is not zero-copy: the frame, each import of it, Chrome's
                                                   # backends, mpv's backtrace, the vblank pacing (run it when d) fails)
vainfo                                             # the phone's profiles, no LIBVA_*, no --device
vainfo --display drm --device /dev/kgsl-3d0         # the same through the node
drm_info | head -20                                # one device, /dev/kgsl-3d0, bus PCI
mpv --hwdec=vaapi --vo=gpu clip1080p.mp4 --msg-level=vd=v   # "Using hardware decoding (vaapi)"
gst-launch-1.0 filesrc location=clip1080p.mp4 ! qtdemux ! h264parse ! vah264dec ! glimagesink
```

and no environment variable anywhere: `env | grep -e LIBVA -e TERMUX_VA -e LD_PRELOAD` in a plain terminal shows
nothing but what the desktop session exported.
