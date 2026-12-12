# Hardware video decoding in the built-in Ubuntu

Everything that decodes video in the built-in Ubuntu - Chrome, Firefox, mpv, VLC, GStreamer, anything else that speaks
VA-API - decodes on the phone's decoder, with no flags, no wrapper and no `LD_PRELOAD` of its own. Three things make
that happen, and all three are the system's:

| Piece | Where | What it does |
|---|---|---|
| Mesa (`build-mesa.sh`) | `/usr/lib/aarch64-linux-gnu/`, unpacked there by `xdesk-gpu` | the whole GPU stack: Turnip on the phone's KGSL node, Zink over it (the desktop's GL), EGL/GLES, GBM, and gallium-VA with the termux-va bridge - one build, one patch series, in both kinds of session. XDesk's rebuild of lfdevs' tarball: same source, same options, same file list, this tree's patches ("The one Mesa", below) |
| `libdrm.so.2` (`libdrm-compat.c`) | `/usr/lib/xdesk/libdrm/`, first in the loader's search order | makes the phone's GPU node (`/dev/kgsl-3d0`) a DRM render node: `drmGetVersion` says `kgsl`, `drmGetNodeTypeFromFd` says render node, `drmGetDevices2` lists it as PCI, and `drmIoctl` answers `DRM_IOCTL_VERSION`/`DRM_IOCTL_GET_CAP` - and steps out of the way (all but the ioctls) when the container presents the node itself |
| the node the container presents (`DriBindings.java`, `assets/linux/prepare-dri.sh`) | bound by Burrow into a session: `/dev/dri/renderD128`, `/sys/class/drm`, `/sys/bus/pci`, and its number in the session's `/sys/dev/char` (`CharTree.java`, with the cameras') | the phone's GPU where a program that looks at `/dev/dri` finds it - libdrm's own enumeration, and therefore a browser's: the node opens `/dev/kgsl-3d0`, has one identity (`226:128`), and comes with the sysfs PCI tree that makes it a device (see "The node Chrome finds by itself") |
| the VA-API driver (`build-mesa.sh`) | `/usr/lib/aarch64-linux-gnu/dri/termuxva_drv_video.so` and `kgsl_drv_video.so` | libva's two names for the driver, both symlinks into the one libgallium above - the file the desktop's GL is. That is the point of one Mesa: the decoder and the renderer cannot be different builds |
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
`LIBVA_DRIVER_NAME=termuxva` names it. Both names are the same file here, and that file is the one libgallium.

Because it is one libgallium, libva loading it `RTLD_GLOBAL` adds nothing to a process that does not already have it:
the desktop's GL is that same file, loaded by Mesa's own loader, and a second `dlopen` of one path is one object with
one set of symbols. That is what makes one Mesa safe where two builds of it never were - earlier the driver was the GPU
bundle's libgallium, a different file, and a facade DSO existed to open it `RTLD_LOCAL` so that the two builds' symbols
never met (linux/hwvideo/va-facade.cc, gone with the second Mesa).

There is no download of the driver any more either. What libva opens is the tarball `xdesk-gpu` unpacks over the whole
system, `dri/termuxva_drv_video.so` and `dri/kgsl_drv_video.so` - the tarball's own symlinks into its libgallium
(`build-mesa.sh` adds the second, since libva derives that name from the node). A system without the tarball has no Mesa
and therefore no GL either, and says so where it fails; there is no third place a driver could come from.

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

## The node Chrome finds by itself

The DRI3 route above is how a client gets the GPU *from the server*. A browser that decodes video does not use it: it
enumerates `/dev/dri` with the libdrm it links itself (`drmGetDevices2`), and on the phone there was nothing there to
find - `/dev/kgsl-3d0` is not named `renderD%d`, has no DRM class in sysfs and no PCI identity - so Chrome said
"drmGetDevices2() has not found any devices" and left every stream to the CPU. Until the node below existed, the only
way to a decoder was `--hardware-video-device-path=/dev/kgsl-3d0`.

That flag is obsolete, and `phone-check.sh` no longer has a case for it. Plain Chrome finds the node by itself (that
is what the node is for), and the runs that used the flag ended with the GPU process dead — `exit_code=8704` after
ANGLE's GL program failed to link, "overlapping component is assigned to fragment shader outputs `_usk_FragColor` and
`_ufsSecondaryColorOut`", i.e. ANGLE's Qualcomm `explicitFragmentLocations` path sending Mesa two outputs at
`location=0` (the analysis, the probe that showed Mesa is right to reject it, and what is done about it now, are in
"Chrome's GPU process" below and in the notebook, `hermes-zc17`). The flag is not the cause
of that failure; it is a second, unsupported route to a device that a check has no reason to keep.

That is what the node Burrow presents is for, and making the node is the container's job rather than this package's:
Burrow binds a `/dev/dri/renderD128` that opens `/dev/kgsl-3d0`, gives the device one identity (`226:128`) in `stat`,
`fstat` and `statx` of every alias of it, lists it in the directory, and answers `DRM_IOCTL_VERSION` with `kgsl`. The
app prepares the backing files (`lorie-app/src/main/assets/linux/prepare-dri.sh`, `DriBindings.java`): an empty
`/dev/dri/renderD128` so the name is in the listing, and a small sysfs tree in the kernel's PCI shape - the device in
the PCI bus tree (`/sys/bus/pci/devices/0000:00:00.0/`, with vendor, device, class and the `PCI_SLOT_NAME` uevent
libdrm requires), `/sys/dev/char/226:128` and `/sys/class/drm/renderD128` as links to it - because a node is only a
device to libdrm once that tree says so.

The tree's shape is what a Burrow binding can carry. Its spec is `-b HOST:GUEST`, split at the first `:`, and the
device's own names have one: binding `/sys/dev/char/226:128` put a cut-in-the-middle path in the guest, and the guest
saw Android's sysfs instead (four of Burrow's `tests/dri.py` checks failed on exactly that in the lab). Only
`/sys/bus/pci`, `/sys/dev/char` and `/sys/class/drm` - no colons - are bound, and the links between them are absolute
*guest* paths, so the three names join up inside the guest.

Two things then have to agree, and they are what this section is for:

- **The identity in the tree.** Chrome compares the device libdrm enumerates against the GPU its own scan found
  (`media/gpu/vaapi/vaapi_wrapper.cc`: `vendor_id` *and* `device_id` have to be equal). Both read the same sysfs tree -
  libdrm through `/sys/dev/char/226:128`, the scan through `/sys/bus/pci/devices` - so they agree by construction. The
  default is `5143:0001` (Qualcomm, and no entry in Chrome's driver-bug or software-rendering lists matches it on
  Linux); `~/.config/burrow/dri-pci-id` overrides it with `VVVV:DDDD`.
- **libpci3**, in `xdesk-core`'s dependencies. ANGLE's scan asks libpci first and falls back to Vulkan, and Vulkan's
  device id is the phone's 32-bit chip id (`0x44050001`), which no PCI device can carry: with the fallback Chrome
  compares libdrm's device against that, finds no match, and skips every device there is. With libpci the scan reads
  the same tree, and the two names agree.

The libdrm above (`libdrm-compat.c`) steps out of the way once that node is there: it withholds the ID-less device it
used to append to `drmGetDevices2` and the fd lookups it used to answer, because libdrm now finds a device of its own
and answering for it would give Chrome two. What it keeps is the ioctl side, which the container does not provide:
`DRM_IOCTL_VERSION` (the `kgsl` name libva loads its driver by) and the `DRM_IOCTL_GET_CAP` a GBM probe asks for. On a
guest without the node - an older Burrow, or a Linux PC - it behaves exactly as before.

What this buys is discovery, not display: with the node found, VA-API decodes as it did with the flag, and a decoded
frame still has to become a GL texture - the next section.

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

### The remaining dropped frames (b13, xdesk1)

With the frame imported on the GPU, the run of 2026-12-08 (APK 0.3.8-beta.13, xdesk-core 19, Mesa xdesk1) decoded all
four codecs in hardware and dropped 62 of 894 frames — 6.9 %, against 4 of 900 with the old private stack. The rate is
steady, not a burst: 23, 41, 62 dropped at 5, 10 and 15 s, so about 4 a second while 59.6 frames a second are presented,
and the browser held 59 % of a core (target < 1 % and ~47 %).

The number the page reports is `getVideoPlaybackQuality().droppedVideoFrames`: frames the renderer threw away because
they were already older than the frame it had to render (`media/filters/video_renderer_algorithm.cc`, `Render`'s
deadline) — that is, the composite slipped a frame's worth of time about four times a second, not the decoder.

What the log says about it is nothing, and that is worth knowing before another run: `chrome.log` is at
`--log-level=0`, and media's per-drop lines ("Dropping unrendered frame", the deadline) are `DVLOG`, which is compiled
out of a release Chrome — `--vmodule` cannot bring them back (the ozone and ANGLE lines the earlier rounds used are
`VLOG`). What the log does hold, per frame, is the failed calibrated-timestamp call (fixed in xdesk2: `zink-timestamp-
without-the-gpu.patch`), which is not 16 ms of lateness.

So the order to look in, once xdesk2 is on the phone, is:

1. `linux/hwvideo/phone-check.sh` d) again: the dma-buf fences the Turnip patch restores are the one thing that changed
   between the frame being ready and the server's copy of it being waited for. If the drops stay, this is not it.
2. The X server's own import of each frame: Chrome's X11 binding makes a pixmap per frame, and `tod-glamor.c`'s
   `todImportaAhb` imports a foreign pixmap eagerly — two AHardwareBuffers, two EGL images, two textures and a
   full-frame copy per pixmap (8 MB at 1080p, 60 times a second). That cost is in the app's process, not in Chrome's
   59 %, and it is the next thing a `xdesx-gpu-run` / logcat measurement can put a number on.
3. Only then Chrome's side (compositor scheduling), with a trace rather than a vmodule run: `--trace-startup` is
   compiled in, `DVLOG` is not.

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

### The eager import of a client's image (round 12, b14)

b14 (APK 0.3.8-beta.14, xdesk-core 20, xdesk2) put the `no dma-buf implicit sync` line away and left the frame
numbers where they were: 57 of 891 frames dropped (6.4 %, steady, about four a second), 60 % of a core in the
browser, against 4 of 900 and 47 % of the old private stack. What the X server did per frame, in the app's
process, was this: every `DRI3 PixmapFromBuffers` the browser made - one per decoded frame, for its X11 native
pixmap binding - got two `AHardwareBuffer`s, two `EGLImage`s and a full-frame copy into the first of them
(`tod-glamor.c`, `todImportaAhb`: 8.3 MB at 1080p, 60 times a second). Those pixels were never read here. The
browser binds that pixmap as a texture in its own process (`glXBindTexImageEXT` -> `BuffersFromPixmap` -> the
client's own dma-buf, zero copy) and composites it itself; the server only ever sees the *window's* back buffer
in a Present.

So the import is now lazy (`todAggiungiCopie`): the pixmap is the client's own mapping, which is what glamor
uploads from when a client has nothing better, and the two copies are built the first time a Present actually
copies out of that image - once, then reused per buffer exactly as before (`todGlamorAggiorna`). Two switches,
for one build to compare:

| Variable | What it does |
|---|---|
| `TERMUX_X11_GLAMOR_EAGER=1` | imports at creation, as before round 12: the A/B for the same binary |
| `TERMUX_X11_GLAMOR_COPIA=1` | never builds the copies: the image stays in the client's memory and glamor uploads it at every use |

Expected, to be measured: for the video pixmaps the X thread's 8.3 MB memcpy a frame, and 16 MB of GPU memory
per live pixmap, both stop existing; the browser's own 60 % should not move, since that copy was never in its
process. The window's back buffer (1280x720, 3.7 MB) still takes one copy a Present - that is the copy the screen
is actually made of, and if the drops stay after this they are not this copy's. `chrome-drop.sh` (next to this
file) is what measures it: per-thread CPU of the X server, the browser's own CPU, and the three clocks the page
reports (decoder, presented, composited) for hardware decode at 60 and 30 frames a second, software decode, and
a small window - with `adb logcat -d | grep LorieNative` for the server's own five-second counters.

## The frame clock: three measurements, one run

Chrome's begin-frame clock is built from two separate things on X11, and a desktop that ticks at 56.5 Hz instead
of 60 can be either. `linux/hwvideo/frame-clock.sh` (copy it, `frame-clock-oml.c` and `drop.html` to `~/cbt` and
run it in the desktop's terminal) measures them separately, and writes `~/cbt/frame-clock.txt`:

| What | Where it comes from | What a wrong answer means |
|---|---|---|
| `dotClock/(hTotal*vTotal)` of the mode in force | `xrandr --current --verbose`, computed by the script | `XrandrIntervalOnlyVSyncProvider` is always preferred on X11 and takes its interval from exactly this: every client gets the wrong interval, and the mode line (`lorieCvt`) is the fix |
| the mode as `XFree86-VidMode` reports it | `xvidtune -show`, when the phone has it (nothing is installed) | the same numbers through a second extension, so a disagreement is in the server's answers, not in the mode |
| `glXGetSyncValuesOML` × 100 | `frame-clock-oml.c`, a GLX client through Present's NotifyMSC | the pair the client reads: `glXGetMscRateOML`'s rate, the interval the UST/MSC deltas imply, and whether one MSC ever comes with two USTs (it must not - that is what walks a timebase) |

and one run of `drop.html` for what the compositor actually achieves (RAF, VRF). The X server's own counters are
the fourth: `frame clock: N callbacks ... M ticks ... on a 60 Hz screen` every five seconds, on logcat.

```
adb logcat -d | grep -E 'LorieNative.*(frame clock|frames in)'
```

The tick interval in that line is what the X screen's rate really is: above the screen's own interval means the
looper did not deliver a callback for the tick, and the callback interval next to it says which.

## What is left for a program, if anything

- Chrome: `--no-sandbox` (the container has no user namespaces, so its sandbox cannot run; no file of Chrome's carries
  a flag). That is all - `linux/packages/xdesk-core/usr/bin/google-chrome-stable` adds it.
- Chromium: `--no-sandbox` in `/etc/chromium.d/xdesk`, which `xdesk-session` writes.
- mpv, VLC, GStreamer on an X display: `LIBVA_DRIVER_NAME=termuxva`. It is the one thing libva cannot work out here -
  an X display names no driver for it - so `xdesk-session` exports it and `xdesk-core`'s postinst puts it in
  `/etc/environment` for sessions started outside the desktop (SSH).
- Firefox's IPC shared memory: `MOZ_SHM_NO_SEALS=1`, from the same two places. Android's SELinux refuses Firefox's
  read-only reopen of a memfd through `/proc/self/fd/N`, and Burrow cannot stand in for it (a `dup()` keeps `O_RDWR`,
  and Chrome checks that a read-only fd really is one), so Firefox is told to use unsealed shm everywhere - the
  configuration Mozilla supports for systems without that reopen (`Burrow e9c7e5e`, `docs/SECURITY.md`).
- Qualcomm's Vulkan driver (**Global Settings → Linux → Linux graphics driver**, `XDESK_VENDOR_VULKAN=1`) carries video
  through a different extension than Turnip's: it has no `VK_EXT_external_memory_dma_buf`, so zink answers "dma-buf
  import" there through the AHardwareBuffer table, and an fd the table of *this* process does not know is asked of the
  process that does know it, over the session's socket (`zink-ahb-session-socket.patch`, round 102: the platform's
  AHardwareBuffer handle, so Firefox's compositor imports a frame its RDD process decoded as the buffer it is). A
  decoded frame is therefore importable in both kinds of session, by every client, in the process that decode happens
  in or in the next one. What the vendor session still cannot do is *export* a dma-buf (`vkGetMemoryFdKHR` of
  `DMA_BUF` is unsupported), which is why a zink client without kopper has nothing to present with - `xdesk-kopper`
  (round 99).

Nothing else. The video driver's behaviour - the bridge as the decoder, KGSL, DRI3, the VPP waiting for the producer's
fence, one dma-buf write section per frame, Chrome's AV1 OBUs as they come - is this Mesa's own default
(`va-bridge-defaults.patch`, Mesa xdesk9), not a switch a session exports: a program started from the desktop, from
SSH, from a systemd unit or from a browser helper processes without any environment decodes the same. The three
values above are the ones no driver can supply for itself.

## Firefox and VLC (round 28, APK beta.24, xdesk-core 26, Mesa xdesk6)

Two programs that decode video in the guest did not: VLC used software avcodec at 77 % of a core, and Firefox's
VA-API test failed at startup. Firefox also lost every content process. Three separate causes, one probe each.

### VLC: the image it derives has to be one buffer

VLC 3's `glconv_vaapi_x11` does not take a VA surface straight to EGL. When it opens a stream it asks the driver to
*derive* an image from the first surface of the pool, acquires a `DRM_PRIME` handle for that image and creates one
EGLImage per plane from `image.offsets[]` and `image.pitches[]` (`modules/video_output/opengl/converter_vaapi.c`,
`tc_vaegl_get_pool`; the 3.0.23 in Ubuntu does this even though its own update path uses `vaExportSurfaceHandle`).
Derive is the one call that needs the two planes to be *offsets in one buffer*: a surface here is one buffer per
plane - two dma-bufs, or two AHardwareBuffers in a vendor session (`va-bridge-ahb-nv12.patch`) - so
`vlVaDeriveImage()` answered `OPERATION_FAILED` and VLC dropped the VAAPI chroma ("using glconv module
glconv_vaapi_x11" then "removing module glconv_vaapi_x11", then "no hw decoder modules matched" and software avcodec).

`va-bridge-derive-image.patch` adds the one thing that can be both: when the surface is not contiguous, the bridge
copies its planes into a linear dma-buf of its own (`tva_bridge_contiguous_copy`) and derives from that, so the image
VLC gets is one object with `offsets[1]` at the UV plane. The copy goes through **each plane's own dma-buf**
(`resource_get_handle`, the same call the decode path already writes through), not through a pipe transfer: a vendor
session's source is an imported AHardwareBuffer, and its bytes at the allocator's stride are what the image has to
reproduce - a driver transfer of an imported buffer is a staging blit whose rows belong to the driver, and on that
screen it is the one step that need not answer at all (see round 29 below). The surface keeps its
layout; the frame path (`vaExportSurfaceHandle`) is untouched, so a client that derives pays one copy per derive and
one that exports pays none. `linux/hwvideo/derive-vlc.c` walks VLC's sequence - `vaPutImage` a pattern, derive,
acquire, `mmap` the exported fd to check the pixels through the image's pitches and offsets:

```
gcc -O2 -o ~/cbt/derive-vlc derive-vlc.c -lva -lva-drm -ldl -l:libdrm.so.2
LIBVA_DRIVER_NAME=termuxva ~/cbt/derive-vlc
```

(The driver it opens is the system Mesa's, libva's own `dri/termuxva_drv_video.so` - one build of this patch worth
testing is whatever `xdesk-gpu` installed; there is no private copy to point `XDESK_GPU_DIR` at any more.)

On beta.24's driver it fails at `vaDeriveImage`; with a build of this patch it prints the image as
`NV12 1920x1080 planes=2 pitches=1920/1920 offsets=0/2088960` and both planes hold the pattern. The EGL import the
probe also tries fails for *both* the derived image and the surface's own export in an SSH shell (`EGL_BAD_MATCH`: no
dma-buf import on that display there), which is why the probe prints it as a note - mpv's own import of that kind of
fd is the proof that the shape is importable, and VLC on the desktop is the end-to-end check.

### Firefox's shared memory: a memfd cannot be reopened here

Every content process died (`exited on signal 11`) right after "IPDL protocol error: Shared memory PlatformHandle is
not safe to map". Not sealing: `linux/hwvideo/shmprobe.c` (same file as `memfd_create`, `ftruncate`, `F_ADD_SEALS`,
`F_GET_SEALS`, the reopen) shows seals work here (7 = `SHRINK|GROW|SEAL`). What does not work is the *reopen*:
`open("/proc/self/fd/N", O_RDONLY)` of a memfd is refused (EPERM, Android's SELinux; pipes and regular files are
allowed). Firefox's parent process uses exactly that as its memfd test (`HaveMemfd`, `DupReadOnly`,
`ipc/glue/SharedMemoryPlatform_posix.cpp`): refused, it falls back to `shm_open`, while a content process - the test
is only made in the parent and the GPU process - still expects seals on every handle it receives, finds `F_GET_SEALS`
EINVAL on the POSIX shm descriptor and kills itself with that message.

Two answers, both here:

- `MOZ_SHM_NO_SEALS=1` in `xdesk-session` (and `/etc/environment`): Firefox's own switch, it clears `MFD_ALLOW_SEALING`
  so no process asks for or expects seals. `shm_open` without seals is what runs, and tabs live. This is what is in
  this release; Firefox itself documents the variable as "opting out of seals for testing". Verified on the phone in
  an SSH shell, which has the same refusals: `MOZ_HEADLESS=1 firefox --headless --screenshot out.png "data:..."` never
  finishes without the variable (every content process `exited on signal 11` after that IPDL line) and renders the
  page with it.
- Burrow reopens `/proc/self/fd/N` as a `dup()` of N when the kernel refuses it (`c8c6706`, the runtime this app now
  pins): then the memfd test passes, Firefox uses memfd, and the variable above is gone from the session (round 29).

### Firefox's DRM device: `/dev` cannot be listed, and that is not this

Two things in the log are red herrings and one is real:

- `[GFX1-]: Could not list /dev` is Firefox's V4L2 probe (`GfxInfo.cpp`, `GetDataV4L2`): it `opendir("/dev")`s and
  looks for `/dev/video*`. Android's SELinux refuses to *open* `/dev` as a directory for an app (an `O_PATH` open and
  the entries themselves are allowed; `linux/hwvideo/devlist-probe.c` prints exactly that, also as root - root in the
  guest is still `untrusted_app`), and Burrow passes `/dev` through as it is. Nothing on the VA-API path
  lists `/dev`: Chrome and Firefox find the node through libdrm's sysfs walk (`/sys/class/drm`, bound), which works.
  The probe would find no V4L2 device in the container either way, so a made-up listing would only hide the note.
- `vaapitest: VA-API test failed: failed to open renderDeviceFD` is `open()` of the path Firefox's *glxtest* recorded.
  It is not `MOZ_DRM_DEVICE` (that one was for `DMABufDevice` and the decoder, and is gone with Mesa xdesk9: the EGL
  device is the render node Firefox should use); glxtest takes the path from the EGL
  display's device (`EGL_DRM_DEVICE_FILE_EXT` / `EGL_DRM_RENDER_NODE_FILE_EXT`, `toolkit/xre/gfxtest/glxtest.cpp`),
  resolves it through `drmGetDevices2` and records it as `DRM_RENDERDEVICE`. With no device recorded the path is
  empty and the child prints exactly this. The pieces work in isolation on this build: `egldev.c` (surfaceless)
  prints `EGL_DRM_RENDER_NODE_FILE_EXT: /dev/dri/renderD128`, and `gfxtest vaapi -d /dev/dri/renderD128` with the
  session's environment answers `VAAPI_SUPPORTED TRUE` (codecs 14128).

  The run in the desktop (round 28, vendor session) answered it, and the answer is not the device query: glxtest's
  `x11_egltest` failed at `get_egl_gl_status` and fell back to `glx_probe`, which records no `DRM_RENDERDEVICE` at
  all - hence no device line in the output, and a `MESA_VENDOR_ID` that came from GLX's `GLX_MESA_query_renderer`
  rather than from EGL. `get_egl_gl_status` fails before it ever asks for `EGL_DEVICE_EXT`, because on every aarch64
  build Firefox's `useGles` is true: it chooses a config with `EGL_OPENGL_ES2_BIT` and creates an **OpenGL ES 3**
  context. A vendor session's GL was then the app's bundle libgallium, and `build-backend.sh` built that one with
  `-Dgles2=disabled`: `HAVE_OPENGL_ES_2=0`, so `_mesa_initialize_context(API_OPENGLES2)` returns `GL_FALSE` and
  `eglCreateContext` fails - `eglChooseConfig` still answers (the config's renderable bits come from the screen's
  caps, not from the build), which is why the failure is one call later than it looks. The system Mesa had
  `-Dgles2=enabled` and its EGL probe passed; only the bundle's build was missing it.

  The fix was that one option, and with one Mesa it is not an option either way: `build-mesa.sh` builds GLES and
  refuses a libgallium whose `build.ninja` does not carry `-DHAVE_OPENGL_ES_2=1` (`build-backend.sh`, which built the
  second one, is gone). `egldev.c` now runs glxtest's GL test in its order - the ES2 config, the ES3/ES2 context, the
  surfaceless make-current - before the device query, so one run names which of the three steps answers:

  ```
  cd /root && DISPLAY=:19 MOZ_GFX_DEBUG=1 /usr/lib/firefox/gfxtest glx 2>&1 | grep -E 'GLX_TEST|DRM_RENDERDEVICE|DRI_DRIVER|RENDERER|VENDOR|MESA_ACCELERATED'
  DISPLAY=:19 /home/xdesk/cbt/egldev
  ```

  With the rebuilt bundle, `gfxtest glx` records `DRM_RENDERDEVICE /dev/dri/renderD128` and `TEST_TYPE EGL`, and
  `egldev` prints the config, a non-NULL context and the render node. Without it, `egldev` prints
  `eglCreateContext(ES): (nil) err=0x3009` (`EGL_BAD_MATCH`, the DRI driver's `__DRI_CTX_ERROR_BAD_API`) on the line
  after the config - the step that failed.

### Window titles: "(on xdesk)" on every window

The desktop's window manager runs on this side (`tools/xdesx/xfwm`, the Bionic xfwm4 4.20 the app ships), and Burrow
gives the guest its own nodename from `/etc/hostname` (`xdesx`). Every guest program puts that name in
`WM_CLIENT_MACHINE`, and xfwm4 titles a client whose machine differs from *its own* `gethostname()` as remote:
`name (on xdesk)` on every window (`src/client.c`, `clientCreateTitleName`). Neither name is wrong - the WM is not in
the guest - so the session tells the WM the guest's name: `session.sh` exports `XDESK_LOCAL_HOSTS` from the guest's
`/etc/hostname`, and `local-hostname.patch` treats the names in it as local for the title. Only the title:
`clientTerminate()` still wants the WM's own name before it signals a pid, because a guest pid is not a pid on this
side. `tools/xdesx/xfwm/hostname-rule.c` is the rule on its own, with its tests.


## The one Mesa: the tarball `xdesk-gpu` installs

`xdesk-gpu` unpacks one tarball over `/`, and that is the phone's whole GPU stack: Turnip (Vulkan on KGSL), Zink on top
of it (the desktop's GL), EGL/GLES, GBM, and gallium-VA with the termux-va bridge (the VA-API driver every program
decodes with). One source, one patch series, built once, in both kinds of session.

That is a decision, not an accident of history. Until round 29 there were two builds of the same series: this tarball
for the system, and the APK's GPU bundle carried a second one (`linux/chrome-zink/external-video/build-backend.sh`,
pinned at our fork's `b67039566476`) that a vendor session loaded as its GL through a `cp --reflink` into `graphics/`,
and that every session loaded as its VA-API driver through a facade DSO. They were two builds of one series applied
twice, and they cost real bugs - a driconf directory read from the wrong prefix (Chrome's GPU process dying on ANGLE's
Qualcomm path), and a libgallium without OpenGL ES (Firefox's EGL probe failing, so no VA-API device). The owner's
decision for 1.0: one Mesa.

**Which base.** `b84f02a451` (lfdevs' `mesa-27.0.0-devel-20261025-r2` source) is the base, because it is what the
published tarball's layout, options and file list are, and it is the newer upstream of the two (their own commits from
2026-10-25 to 2026-11-07: the KGSL presentation waits, OpenGL capabilities for regular KGSL clients, the termux-va
housekeeping). The bundle's base `b67039566476` was eight XDesk commits on the older 6f90e92d, and what was in it and
not in upstream is now four patches on `b84f02a451`: `va-bridge-vpp-producer-fence`, `va-bridge-h264-pps-defaults`,
`va-bridge-av1-obus` and `va-bridge-nv12-single-write`. What is not ported, because upstream already has it or nothing
uses it: the dma-buf mapping cache (`c385dcf6`, which the bundle's own next commit `b6703956` removed again - the batch
below is what stayed), the codec-base-at-offset-zero move (`dc33d1cf`: `struct tva_codec` has `base` first upstream
already), and the AV1 1080p limit (`edf6ab6d`, an unset diagnostic switch). `coherent-write.patch` is dropped: it hooked
a video artifact that no longer exists, and the r2 source does that direct copy itself.

### How lfdevs builds it

The tarball is one job of one workflow; nothing is packaged, it is `meson install` into a directory, tarred:

| What | Where |
|---|---|
| Release | [mesa-27.0.0-devel-20261025-r2](https://github.com/lfdevs/mesa-for-android-container/releases/tag/mesa-27.0.0-devel-20261025-r2): asset `mesa-for-android-container_27.0.0-devel-20261025-r2_ubuntu_resolute_arm64.tar.gz`, sha256 `4798c8e3…a929c`, source commit [`b84f02a451`](https://github.com/lfdevs/mesa-for-android-container/commit/b84f02a4514983ea9b2d96971cde72720c377320) |
| Build for this distribution | [`.github/workflows/build.yml`, job `ubuntu-resolute`](https://github.com/lfdevs/mesa-for-android-container/blob/main/.github/workflows/build.yml): `container: ubuntu:resolute`, runner `ubuntu-24.04-arm` |
| Dependencies | `Types: deb deb-src`, `apt build-dep mesa`, `apt install git ccache libxfixes-dev libarchive-dev` |
| Configure | `meson setup build --prefix=/usr -Dplatforms=x11,wayland -Dgallium-drivers=freedreno,zink,virgl,llvmpipe -Dgallium-va=enabled -Dtermux-va-bridge=enabled -Dtermux-va-wayland-shim=enabled -Dvideo-codecs=all -Dgallium-mediafoundation=disabled -Dvulkan-drivers=freedreno -Dvulkan-layers= -Degl=enabled -Dgles2=enabled -Dglvnd=enabled -Dglx=dri -Dlibunwind=disabled -Dintel-rt=disabled -Dmicrosoft-clc=disabled -Dvalgrind=disabled -Dgles1=disabled -Dfreedreno-kmds=kgsl -Dbuildtype=release` |
| Install and pack | `ninja`, then `DESTDIR=/tmp/mesa-install-tmp meson install -C build/`, then `tar -zcvf … -C /tmp/mesa-install-tmp .` |

So the tarball is exactly what `meson install` puts under `/usr` in that release - 91 entries, `./usr/…` (90 of them
lfdevs', one symlink of ours) —

- `lib/aarch64-linux-gnu/`: `libgallium-27.0.0-devel.so`, `libGLX_mesa.so{,.0,.0.0}`, `libEGL_mesa.so{,.0,.0.0}`,
  `libgbm.so{,.1,.1.0.0}`, `libvulkan_freedreno.so` (Turnip), `libtva_drm_shim_wayland.so`;
- `lib/aarch64-linux-gnu/dri/`: `libdril_dri.so` (everything else is a symlink to it: `zink_dri.so`, `kgsl_dri.so`,
  `swrast_dri.so`, `kms_swrast_dri.so`, and Ubuntu's ARM display drivers, `exynos`, `msm`, `rockchip`, `virtio_gpu`…);
  `zink_drv_video.so`, `termuxva_drv_video.so`, `virtio_gpu_drv_video.so` are symlinks to the libgallium, and
  `kgsl_drv_video.so` is one more, to `termuxva_drv_video.so` (ours: libva derives that name from the node, and both
  names must be the same driver);
- `lib/aarch64-linux-gnu/gbm/dri_gbm.so`, `pkgconfig/{dri,gbm}.pc`;
- `share/vulkan/icd.d/freedreno_icd.aarch64.json` (the ICD the loader reads for Turnip),
  `share/glvnd/egl_vendor.d/50_mesa.json`, `share/drirc.d/00-{mesa,msm,turnip,virtio_gpu,zink}-defaults.conf`;
- `include/` (`EGL/eglext_angle.h`, `EGL/eglmesaext.h`, `GL/internal/dri_interface.h`, `gbm.h`, `gbm_backend_abi.h`).

The list, with types and symlink targets, is `mesa-filelist.txt`. lfdevs' other workflows (`build-ubuntu.yml`,
`build-debian.yml`) are another artifact: `.deb` packages built with `gbp buildpackage` from their packaging branches.

### What this tree builds: one series

`linux/hwvideo/build-mesa.sh OUT` does the same thing in an arm64 `ubuntu:26.04` container (= resolute): same commit
(fetched from XDesk's fork), same dependencies, same meson options, same `DESTDIR` + `tar`, same file list plus the one
symlink - and this series, `linux/hwvideo/mesa-patches`, applied in the order below (the VA patches build on each
other; the zink ones are independent):

| Patch | Why it is in the one Mesa |
|---|---|
| `zink-window-blits.patch` | the desktop's GL is Zink on the X server: window-system blits (partial swapchain blits, Adreno 830 on the vendor Vulkan driver) went wrong and stay wrong without it |
| `zink-cubemap-cfg.patch` | lowering cubemaps to arrays left stale control-flow metadata: cubemap sampling in a desktop GL client could read a block that is not the one it is in |
| `zink-cube-sampler-bind.patch` | the cube (nonseamless) bit was cleared on a rebind of an unchanged view |
| `zink-dmabuf-semaphore-guard.patch` | no call through a NULL `vkImportSemaphoreFdKHR` on a device without `VK_KHR_external_semaphore_fd`: a crash in Chrome and mpv |
| `zink-timestamp-without-the-gpu.patch` | KGSL cannot read the GPU's timestamp counter, so zink's calibrated call failed once per frame (1101 lines in one 20 s Chrome run of 894 video frames) and returned an uninitialized value: said once now, answered from the host clock |
| `zink-kms-handle-without-prime.patch` | KGSL has dma-bufs and no GEM handles: no `drmPrimeFDToHandle` per image query, and the query that can answer without one does |
| `zink-ahb-import.patch` | the vendor driver imports an AHardwareBuffer and not a dma-buf: zink imports one through the fd table libgallium holds (`src/util/xdesk_ahb.c`), and says dma-buf import only where there is no dma-buf import at all |
| `zink-ahb-session-socket.patch` | ...and the same table one process away: a process that registered a buffer serves it by `(st_dev, st_ino)` on one socket in the session's own directory (`/tmp/.xdesk-ahb-<uid>-<display>/<pid>.sock`), and a process whose table misses asks every server there and receives the buffer as the platform's AHardwareBuffer handle (`AHardwareBuffer_sendHandleToUnixSocket`, through libhybris in both). That is what makes a client that decodes in one process and composites in another work - Firefox's RDD process and its compositor (`ahb-session-test.c` measured the crossing and the import on the phone), and without it the vendor session's Firefox video was a solid green rectangle (round 100, whose opaque-fd import the vendor driver refused: round 102) |
| `zink-pdev-without-drm-props.patch` | zink's device choice with a render-node fd no Vulkan driver can name (Turnip does not advertise `VK_EXT_physical_device_drm` on KGSL): the screen fell back to llvmpipe, taking `gbm_bo_import` with it |
| `turnip-external-semaphore-fd.patch` | `VK_KHR_external_semaphore_fd` to every client: zink's dma-buf implicit sync is that extension (SYNC_FD binary semaphores, which KGSL has), and upstream hides it whenever `TERMUX_VA_BRIDGE` is set - which a session used to set for everything, so zink had no implicit sync at all |
| `va-bridge-screen-x11.patch` | on an X11 display the bridge decodes on its own screen instead of the display driver (DRI3 fd → zink cannot take the bridge's LINEAR dma-buf; Chrome's `PixmapFromBuffer` refused every frame, mpv died in the same export) |
| `va-bridge-x11-no-backend.patch` | ...and the same for a program that named no backend at all (SSH login, a service, a helper that inherited no environment) |
| `va-bridge-vpp-producer-fence.patch` | the VPP waits for the producer's fence when it samples an imported PRIME buffer: Chrome can import the buffer before its first decode, and after a paused seek it sampled the old picture |
| `va-bridge-h264-pps-defaults.patch` | H.264 PPS default reference counts from the slice's override flag: a wrong default made the decoder read the slice header at the wrong bit offset, and H.264 with B-frames stalled after a few frames |
| `va-bridge-av1-obus.patch` | Chrome's own AV1 OBUs instead of rebuilt ones (rebuilt OBUs did not decode, and waiting for the next descriptor to infer the refresh masks stalled for 5 s) |
| `va-bridge-ahb-rgb.patch` | Chrome's RGB32 output surfaces are AHardwareBuffers in a vendor session (the vendor ICD imports those and not dma-bufs) |
| `va-bridge-ahb-nv12.patch` | ...and a decoded NV12 surface is two of them, one per plane (Y `R8`, UV `R8G8`), the shape mpv's per-plane EGL import needs |
| `va-bridge-derive-image.patch` | `vaDeriveImage()` for a surface that is not one buffer: the bridge copies the planes into one linear dma-buf, because a VA image's planes are offsets into its buffer (VLC 3's X11 converter derives NV12 before it decides to use VA-API at all) |
| `va-bridge-nv12-single-write.patch` | the two planes of a spaced NV12 allocation are one dma-buf: one write section per frame, not one nested pair per plane |
| `va-bridge-defaults.patch` | the driver needs no environment: every one of the switches above is this build's default (the bridge decodes, on KGSL, through DRI3, waiting for the producer's fence in the VPP, one write section per frame, Chrome's AV1 OBUs as they come), so a program started from the desktop, from SSH or from a systemd unit decodes the same. `LIBVA_DRIVER_NAME` stays - an X display cannot name libva's driver - and so do the two upstream test knobs (`TERMUX_VA_SOCKET`, `TERMUX_VA_GPU_BACKEND=sw`/`drm`/`auto`) |
| `va-bridge-never-withhold.patch` | an access unit is submitted when the client gives it: the H.264 PPS-default hold is gone (the default comes from the picture being submitted, and the CSD is re-sent when it changes), and a picture the decoder does not produce fails after an idle interval instead of waiting forever - see "Round 44" below, where a withheld access unit froze mpv on a window that could not be closed |

`linux-apt.yml`'s job `system-mesa` builds it and fails if the file list is not the one above
(`linux/hwvideo/check-mesa-filelist.sh`, run in the same container), and the build itself refuses a libgallium without
OpenGL ES or one that does not read `/usr/share/drirc.d`. It then uploads `mesa` (the tarball, `sha256sums.txt` and
`packages.txt`) as the artifact `xdesk-mesa`. It is not a release: publishing is the owner's.

### What the tarball needs, and who installs it

The tarball is `meson install`'s output, not a `.deb`: dpkg does not know a single thing about it, so a system that
gets it through `xdesk-gpu` gets none of the libraries its files link against either. `libgallium-27.0.0-devel.so`
NEEDs `libLLVM.so.22.1`, the phone's Ubuntu had `libllvm21`, and from xdesk-core 19 on every GL client failed with
"couldn't get an RGB, Double-buffered visual" until `libllvm22` was installed by hand — the container CI ran in got the
newest Ubuntu packages, so it never saw it.

`xdesk-core` is what carries them, in its `Depends`, and the list is derived rather than written by hand
(`linux/hwvideo/mesa-needs-packages.sh`): every ELF file in the tarball → its `DT_NEEDED` sonames → the ones the
tarball does not carry itself → `dpkg -S` for the package that owns each. It runs where the tarball was built
(`build-mesa.sh`, in the same container, which is the only place `dpkg -S` can name those packages) and writes
`packages.txt` next to the tarball. On the phone exactly one of them was missing — `libLLVM.so.22.1`, because Ubuntu's
Mesa links libLLVM 21, a different soname — and the rest happened to be installed already by Ubuntu's Mesa and the
desktop's own packages. "Happened to be there" is what a `Depends` is for replacing.

Two checks keep it that way: `linux-apt.yml`'s `packages` job runs `linux/hwvideo/check-mesa-depends.sh` against the
`packages.txt` of the artifact it downloads and fails when `xdesk-core`'s `Depends` is missing one of them, and
`test-xdesk-core.sh` purges `libllvm22` first in its "old image" run (that is the phone's image), requires xdesk-core's
install to bring it back, requires `xdesk-gpu` to leave nothing of the tarball with a library it cannot load (`ldd`),
and `xdesk-gpu` itself says on stderr when something it just unpacked cannot load.

### Implicit sync on the dma-bufs

A decoded frame crosses the session as a dma-buf, and both sides of it use the buffer's implicit fences: zink waits for
the decoder's fence before it samples a frame (`zink_batch.c`, `zink_screen_export_dmabuf_semaphore`:
`DMA_BUF_IOCTL_EXPORT_SYNC_FILE` → `vkImportSemaphoreFdKHR`, `VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT`) and
hands its own fence to whoever reads a buffer it wrote (`zink_screen_import_dmabuf_semaphore`). Both calls are
`VK_KHR_external_semaphore_fd`, at device level; without it zink answers "no sync file" (`no_dma_buf_sync_file`) and
nothing in the system waits for anything.

On this phone Turnip used to hide that extension: `get_device_extensions` set it to `!termux_va_bridge_active()`, and
the session used to export `TERMUX_VA_BRIDGE=1` to everything, so zink had no implicit sync at all — while the same
Turnip under plain SSH (no `TERMUX_VA_BRIDGE`) advertises it, which is why `vulkaninfo` said yes and every GL client's
log said:

```
MESA: error: zink: no dma-buf implicit sync: VK_KHR_external_semaphore_fd is missing and vkImportSemaphoreFdKHR is not loaded (driver: Adreno (TM) 830v1)
```

The reason it was hidden is real but not this extension's: KGSL has binary `SYNC_FD` semaphores and no `OPAQUE_FD`
timeline ones, and an FFmpeg that sees `VK_KHR_external_semaphore_fd` concludes that the timeline import its Vulkan
hwcontext does will work. Which handle types a device supports is a property of the handle type, though, and
`vkGetPhysicalDeviceExternalSemaphoreProperties` answers per type (the KGSL sync type in `tu_knl_kgsl.cc` has
`import_sync_file`/`export_sync_file` and no opaque fd) — so the extension can stay advertised and FFmpeg's question
still gets the right answer. `turnip-external-semaphore-fd.patch` is that: the desktop keeps its implicit sync.

```
TERMUX_VA_BRIDGE=1 vulkaninfo 2>/dev/null | grep -w VK_KHR_external_semaphore_fd   # must list it now
mpv --hwdec=vaapi --vo=gpu clip1080p.mp4 2>&1 | grep -c 'no dma-buf implicit sync' # must be 0
```

### Publishing it (the owner)

The artifact has to be a release before the package that names it ships, because `xdesk-gpu` with `MESA_SHA=PENDING`
installs no Mesa at all - a system that got xdesk-core 27 before the release would draw with Ubuntu's Mesa, which
cannot drive an Adreno (no KGSL). The one Mesa is also where the VA-API names come from now (dri/termuxva_drv_video.so,
dri/kgsl_drv_video.so): on the tarball up to xdesk6 they are the package's own files, so the package that drops them
(27) must not be installed before xdesk7 is published.

1. Run the workflow on the branch: Actions → *Built-in Linux packages* → *Run workflow* (`workflow_dispatch`), job
   `system-mesa`. Download the artifact `xdesk-mesa`; it holds
   `mesa-for-android-container_27.0.0-devel-20261025-r2-xdesk7_ubuntu_resolute_arm64.tar.gz`, `sha256sums.txt` and
   `packages.txt`.
   (Or build it by hand: `docker run --rm --platform linux/arm64 -v "$PWD:/src" ubuntu:26.04 sh
   /src/linux/hwvideo/build-mesa.sh /src/mesa`.)
2. `sha256sum -c` the tarball against the `sha256sums.txt` in the artifact; that hash goes into `xdesk-gpu` below.
3. In `n2ray/mesa-for-android-container`, create a release tagged `xdesk-mesa-2026-12-09-b84f02a451-xdesk7` and
   upload the tarball and `sha256sums.txt`. Assets must be public; `xdesk-gpu` downloads them without credentials.
4. Replace `MESA_SHA` in `linux/packages/xdesk-core/usr/lib/xdesk/xdesk-gpu` with that hash and commit - together with
   `MESA_ID` and `MESA_URL`, which still name xdesk6 (`xdesk-gpu` refuses a release whose hash does not match). The
   `linux-apt` test skips the Mesa assertions while it says PENDING and exercises them once it does not
   (`test-xdesk-core.sh`, `mesa_published`).
5. Only then publish xdesk-core 27 (the repository, and an app whose `NEED` is 27). Its `Depends` is what installs the
   tarball's own libraries: the `packages.txt` in the artifact is the list the `packages` job checks it against, so a
   new build that needs a new package fails CI instead of the phone. The image build fails on purpose
   until then: `linux/build-rootfs.sh` checks that the installed Turnip is the phone's (`/dev/kgsl-3d0` in
   `libvulkan_freedreno.so`), and with no Mesa installed that is Ubuntu's.
6. Check on a phone: `/usr/lib/xdesk/xdesk-gpu` prints `xdesk-gpu: 2026-12-09-b84f02a451-xdesk7`,
   `/var/lib/xdesk/gpu` names it, and `linux/hwvideo/phone-check.sh` and `linux/check/display-check.sh` pass.

A rebuild never reproduces the same bytes (the tarball carries `meson install`'s timestamps), so the hash in
`xdesk-gpu` is the one from the artifact that was uploaded, not one this tree can compute again. Change the source
commit, the options or the patch list and it is a new build: `REVISION` (the `-xdesk7` in the name), `MESA_ID`,
`MESA_URL` and `MESA_SHA` change together.

xdesk7 is the first build of the one Mesa: the system's series with the four patches the bundle's build had
(`va-bridge-vpp-producer-fence`, `-h264-pps-defaults`, `-av1-obus`, `-nv12-single-write`), the tarball's own
`dri/kgsl_drv_video.so`, and nothing else of the bundle's second Mesa. The build it replaces (xdesk6) is the same
series without those four patches and without the second name for libva.

## Verifying on a phone

```
sudo apt install vainfo mpv gstreamer1.0-tools gstreamer1.0-va gstreamer1.0-gl mesa-utils-extra x11-utils
linux/check/display-check.sh                       # the GPU stack itself: one Mesa, GLES, drirc, renderer, VA in both
                                                   # sessions, mpv, Firefox's glxtest, VLC - PASS/FAIL/NOTE
linux/hwvideo/phone-check.sh                       # a) EGL renderer, b) DRI3 + DRI3Open, c) mpv, d) Chrome,
                                                   # e) a decoded frame's import in a second process, PASS/FAIL
linux/hwvideo/hwvideo-debug.sh                     # why a frame is not zero-copy: the frame, each import of it, Chrome's
                                                   # backends, mpv's backtrace, the vblank pacing (run it when d) fails)
linux/hwvideo/frame-clock.sh                       # the frame clock three ways: the RandR mode's own numbers, the
                                                   # OML pair, Chrome's rAF (see "The frame clock" above)
vainfo                                             # the phone's profiles, no LIBVA_*, no --device
vainfo --display drm --device /dev/kgsl-3d0         # the same through the node
drm_info | head -20                                # one device, /dev/kgsl-3d0, bus PCI
mpv --hwdec=vaapi --vo=gpu clip1080p.mp4 --msg-level=vd=v   # "Using hardware decoding (vaapi)"
gst-launch-1.0 filesrc location=clip1080p.mp4 ! qtdemux ! h264parse ! vah264dec ! glimagesink
```

and no environment variable anywhere: `env | grep -e LIBVA -e TERMUX_VA -e LD_PRELOAD` in a plain terminal shows
nothing but what the desktop session exported.

## The vendor driver and a linear AHardwareBuffer: one probe, one answer

The vendor (Qualcomm) session imports AHardwareBuffers for its swapchain, but that is a GPU-written, TILING_OPTIMAL
buffer with no CPU usage. A video frame is the other shape: a **linear**, CPU-written gralloc buffer that a client
samples. Whether the vendor ICD accepts that decides the design of zero-copy video on the vendor driver
(design A: the bridge allocates its frame as an AHB, zink imports it through
`VK_ANDROID_external_memory_android_hardware_buffer`; design B, the fallback: a Vulkan-allocated linear buffer
exported `OPAQUE_FD` and imported again; design C: copy import). `vendor-ahb-probe.c` answers it in one run, with
no display and no swapchain - its only GPU work is a compute dispatch that samples the image at texel centres and
writes the result into a storage buffer.

```
# build, on the phone (the image has libvulkan1, not libvulkan-dev: the four Khronos headers and vk_video/ sit in
# ~/cbt/inc, copied from a host that has them; libvulkan-dev in /usr/include would work the same way)
sh ~/cbt/build-vendor-ahb-probe.sh

# run, in the desktop terminal of the vendor session (Settings -> Linux -> Vulkan driver "高通原厂", Ubuntu restart)
sh ~/cbt/vendor-ahb-probe.sh > /tmp/ahb-probe.out 2>&1
```

The wrapper sources `xdesx-gpu-env` (the desktop already has it; a plain root shell does not), takes the SDK level
from `/system/build.prop` when the session did not pass it, and runs the probe. `AHB_PROBE_NO_LAYER=1` takes the
vendor WSI layer out of the instance - worth one rerun if a case fails inside `vkCreateShaderModule` or
`vkCreateComputePipelines`.

| Case | What it does | What PASS means |
|---|---|---|
| A1 | BGRA8 AHB, 322x181 (a width that forces a padded stride), usage `CPU_READ|CPU_WRITE|GPU_SAMPLED`, written through `AHardwareBuffer_lock`, imported as `B8G8R8A8_UNORM` (`LINEAR`, `OPTIMAL` if that fails), sampled, read back | the frame the bridge would produce is sampleable on the vendor driver: design A works, nothing else is needed |
| A2 | the same with RGBA8 / `R8G8B8A8_UNORM`, 320x180 | as A1, without the channel swap |
| A3 | NV12 (`YCbCr_420_888`), imported as an external format with a sampler YCbCr conversion, plane values fixed and luma varying | NV12 is available for a client that samples YUV directly: PASS on the vendor ICD (BT.601 limited, mean error 0/255) with the conversion bound as the spec requires, an immutable sampler. SKIP means the ICD offers no external format |
| A4 | **one plane**: `AHARDWAREBUFFER_FORMAT_R8_UNORM` (0x38), 322x181, written through `lockPlanes`, imported as `VK_FORMAT_R8_UNORM` | the Y plane of an NV12 frame can be its own buffer and the vendor ICD samples it: the first half of mpv's per-plane import |
| A5 | **the chroma plane**: Qualcomm's `HAL_PIXEL_FORMAT_RG_88` (0x10e) - there is no public AHB constant for two 8-bit channels - 161x91, imported as `VK_FORMAT_R8G8_UNORM` | the interleaved UV plane can be its own buffer too, and the two bytes come back in channel order (the export declares `DRM_FORMAT_GR88`, nothing in the path may swap them) |
| A5b | the same as a public AHB format instead: `0x3a`, which AOSP calls `R16G16_UINT` | a control, and it says why the vendor constant is needed: this gralloc refuses 0x3a with these usage flags, and it is a 16-bit buffer anyway |
| A6 | **the real shape**: one 320x180 NV12 surface as two AHBs (Y `320x180` R8 + UV `160x90` two-channel), both written through their locks, imported and sampled separately | mpv's path exists on this driver: two objects, offset 0 each, the plane formats `DRM_FORMAT_R8` and `DRM_FORMAT_GR88` the VA export already reports |
| B  | `R8G8B8A8_UNORM` 320x180, `LINEAR`, host-visible, exported `OPAQUE_FD`; the pattern is written through `vkMapMemory`, the fd is `mmap`ed and compared, then the exporting image is sampled as a control | the fallback's producer half works and the fd is `mmap`-able, which the X server's `todGlamorPixmapFromFds` requires |
| B1 | the same fd imported as an image on the same `VkDevice` | `VK_KHR_external_memory_fd` import works at all |
| B2 | the same fd imported on a **second** `VkDevice` of the same ICD | the zink shape: producer and consumer are different devices, as the bridge and every GL client are |

Output is one block per case with the driver's own numbers (`describe()`, the native-handle fds and their
`st_dev`/`st_ino`, `vkGetAndroidHardwareBufferPropertiesANDROID`, the format feature masks, every `VkResult`), then
`summary` with PASS/FAIL/SKIP per case and a `verdict` line. Exit status 0 (all executed cases passed), 2 (a case
failed), 3 (not the vendor driver, or no instance).

Measured on Turnip (`Mesa 27.0.0-devel`, `b84f02a451`), which has no AHB extension at all: A1/A2/A3 SKIP, B1 and B2
PASS with 57600/57600 texels, `fd mmap` matching, so the harness, the export/import pair and the pixel comparison are
exercised end to end. Measured on the vendor ICD (the same binary, a vendor-enabled shell): A1, A2 **and A3** PASS,
B1 and B2 PASS, exit 0 — that run is the one this probe exists for, and after the fixes above it needs no caveats.

The per-plane cases (round 23) were measured the same way, from the vendor-enabled SSH shell of beta.19's successor
bundle (vendor ICD `driverID=8`, `Adreno (TM) 830`, `api=1.3.284`, `VK_ANDROID_external_memory_android_hardware_buffer`
present, `R8_UNORM` and `R8G8_UNORM` both LINEAR-sampleable): **A4, A5 and A6 PASS, A5b FAIL**, exit 2 for the control
alone. The numbers: R8 at 322x181 got `stride=384` (64-byte aligned from 322), reported `VK_FORMAT_R8_UNORM`, sampled
58282/58282 texels in order; RG_88 at 161x91 got `describe().stride=192` **texels** (384 bytes) and
`lockPlanes.rowStride=384`, reported `VK_FORMAT_R8G8_UNORM`, 14651/14651 texels in order; and the pair (320x180 Y +
160x90 UV) sampled 57600/57600 and 14400/14400. The one thing the public AHB enum does *not* offer is a two-channel
8-bit format: 0x3a there is `R16G16_UINT` and this gralloc refuses it outright — the chroma plane exists only through
Qualcomm's own `HAL_PIXEL_FORMAT_RG_88`, which its display code maps to `ADRENO_PIXELFORMAT_R8G8_UNORM`.

## Design A, phase 1: the vendor driver's frames are AHardwareBuffers

The probe answered the one open question (`zc20/ahb.txt`): the vendor ICD imports a **linear, CPU-written**
`BGRA_8888` AHB with usage `CPU_READ|CPU_WRITE|GPU_SAMPLED` and samples it back exactly — 58282/58282 texels at
322x181 (a width that forces a padded stride, 1536 bytes a row) and 57600/57600 with `RGBA_8888`. `describe()`
reported `stride=384 px` for 322 columns, `lock()` agreed with it, the AHB's `fd[0]` `mmap`s to the same pixels, and
the import came out `B8G8R8A8_UNORM`, `tiling=LINEAR`, no GPU restart.

Its NV12 case crashed the probe itself on that run, and the reason was the probe: `AHardwareBuffer_Planes` is a
`planeCount` followed by four `{void *data; uint32_t pixelStride; uint32_t rowStride;}` — the count was missing, so
every field was read eight bytes early, and the two strides are in that order, not "stride then pixel stride". With
both right (and a `_Static_assert` on the two sizes so a third mistake cannot be silent), the case now matters: the
vendor ICD reports `externalFormat=0x287` for an NV12 AHB, imports it, and samples it through a
`VkSamplerYcbcrConversion` with **BT.601 limited, mean error 0/255** — as long as the conversion is bound where the
spec says it must be, as an **immutable** sampler in the descriptor set layout (a mutable combined-image-sampler
binding makes the driver hand back the raw plane bytes: `(V, Y, U)`). It is also unclamped on the way out: the first
texel, Y=10 U=90 V=200, comes back r=108 g=-50 b=-83, which is BT.601 limited arithmetic taken past 0. So the NV12
external-format route exists on this driver — whether it is worth zink's cost is phase 2's question, and the answer
the probe gives is about the driver, not about zink.

What phase 1 does with that, in three pieces (all in `linux/hwvideo`: the patches are in `mesa-patches`, the table in
`util/xdesk_ahb.c` of the same libgallium):

| Piece | Where | What it is |
|---|---|---|
| the table | `zink-ahb-import.patch` (`src/util/xdesk_ahb.c`) | `(st_dev, st_ino)` of an fd → the AHardwareBuffer it belongs to. A static table in libgallium, because a session runs one libgallium and both ends - the VA bridge and zink - are in it |
| the producer | `va-bridge-ahb-rgb.patch` (`tva_bridge.c`) | in a vendor session, Chrome's `VA_RT_FORMAT_RGB32` surfaces are allocated with `AHardwareBuffer_allocate`, imported into the bridge's own freedreno screen as before, and registered in that table. The export does not change: KGSL hands back a dup of the same dma-buf, so the fd Chrome gets over DRI3 *is* the AHB's, with the allocator's stride |
| the consumer | `zink-ahb-import.patch` (`zink_resource.c`, `zink_screen.c`) | `zink_resource_from_handle` imports an fd found in the table with `VkImportAndroidHardwareBufferInfoANDROID`; `caps.dmabuf` reports `DRM_PRIME_CAP_IMPORT` (never export) where the screen has the AHB extension and no `VK_EXT_external_memory_dma_buf`. That one word is what makes `dri2_from_dma_bufs`, EGL's `EGL_EXT_image_dma_buf_import` and `gbm_bo_import` reach zink instead of refusing first |

**Why gated on the vendor session and not "always, if harmless on Turnip".** It is not merely unwise there, it is
impossible: allocating an AHB needs libhybris and `/system`, which only a vendor-enabled session has (`xdesx-gpu-env`
returns before those exports for a plain session, and the managed SSH session does not see `/system` at all), and
libhybris' constructor `exit(1)`s when it cannot find its linker. So the gate is the thing libhybris itself needs —
`HYBRIS_LINKER_DIR`, which `xdesx-gpu-env` exports for the vendor branch only — and the allocator load behind it
checks `/system/lib64/libnativewindow.so` before it calls into hybris at all; a Turnip session takes none of the new
code: its dma-buf import already works and its frames stay dma-heap buffers. `XDESK_VA_AHB=0` or `=1` overrides the
gate, which is also how the A/B below is run from one binary. (Round 140: the gate also used to require
`XDESK_AHB_WSI=1`, a second name for the same fact — one build shipped reading a differently spelled one and the whole
route went off in silence. See "Round 140" at the end of this file.)

### What has to be rebuilt and published

Since round 30 this is one build: `sh linux/hwvideo/build-mesa.sh out` (pin `b84f02a451`, the one series; the AHB
patches `va-bridge-ahb-rgb`/`-nv12` and `zink-ahb-import` are in it, and the fd table is inside the libgallium it
builds), then the release, then `MESA_ID`/`MESA_URL`/`MESA_SHA` in
`linux/packages/xdesk-core/usr/lib/xdesk/xdesk-gpu` (the README section above says how). And `linux/build-debs.sh` for
xdesk-core, whose version and the app's `NEED` rise together (`xdesk-update`). Nothing of the table is a package file
any more: an xdesk-core that still installs `libxdesk-ahbfd.so` installs a file nothing loads.

What is verified so far, and what is not: the one series applies in order on `b84f02a451` (`build-mesa.sh` does it, and
refuses a patch that does not), the whole libgallium - zink, the VA bridge, freedreno - compiles and links with
`meson setup` + lfdevs' own options on Ubuntu 26.04.1 arm64.

Then it ran on the phone (APK beta.19, xdesk-core 22, Mesa xdesk3, vendor session), and the numbers are the frame's,
not the build's: plain Chrome, all four streams decoding in hardware, 6 of 893 frames dropped (0.67 %), 56 % of one
core for the whole browser, GPU process alive, picture smooth to the owner's eye. The A/B on the same binaries with
`XDESK_VA_AHB=0` gives a black picture and a dead GPU process, which is what that driver does with a dma-heap fd it
cannot import — so the route is what is being measured, not something else. 17 `tva: the resource's dma-buf is not the
AHardwareBuffer's fd …` lines appeared, one per surface: they were a false alarm (see the note below the list), not a
second export. mpv in that session still falls back to software decoding, which is the phase-2 item below.

### On the phone (vendor session: Settings → Linux → Vulkan driver "高通原厂")

No typing is needed for any of this except the commands themselves, in the desktop terminal; nothing here writes to
`/system` and no `adb pull` is involved.

```
DMD_VA_LOG=1 DMD_VA_PROBE=1 linux/hwvideo/hwvideo-debug.sh       # one Chrome run, all the logs
adb logcat -d | grep -E 'AHardwareBuffer|dma-buf|LorieNative'    # the app side, read-only

# the same binary, the other path: no AHB, the dma-heap buffer of today
XDESK_VA_AHB=0 linux/hwvideo/chrome-drop.sh
# and with it (the default in a vendor session)
linux/hwvideo/chrome-drop.sh
```

What to look for, in this order:

- `tva: AHardwareBuffer B8G8R8A8 1280x720 stride=… registered` once per surface, at the first frame — not once per
  frame (`AHardwareBuffer_allocate` runs in `create_video_buffer`, and Chrome allocates a handful of surfaces per
  video, not per frame).
- **no** `zink: fd N (dev D ino I) is not an AHardwareBuffer of this session's VA bridge: …` line. That line is said
  once, prints the fds the table does hold, and means the two halves are looking at different objects; it is the
  first thing to read if a frame still refuses.
- the per-frame refusal in `hwvideo-debug.sh` (`ozone_image_backing.cc`, `ProduceSkiaGanesh`, one line per composited
  frame) at zero, and the `OzoneImageBacking` "incompatible" line at zero with it.
- `tva-dri from_dma_bufs fourcc=0x34325241 … ok` (AR24) followed by the texture bind, in `DMD_VA_LOG`.
- `chrome-drop.sh`'s numbers against the Turnip baseline (`droppedVideoFrames` 0.3-0.6 %, browser < 1 % of a core):
  what is being measured is whether the import is now GPU-side, not a copy. The A/B is `XDESK_VA_AHB=0` vs default on
  the same binaries — same Chrome, same driver, only the buffer.
- no GPU-process restart in the run (`chrome-drop.sh` says if the GPU process died).

`phone-check.sh` d) is the same run without the vmodule flags: it prints the renderer and the Vulkan driver it was on
(so the same script is meaningful in a Turnip session and in a vendor one), the AHardwareBuffer surfaces the bridge
registered, and the frame/CPU numbers. It has no `--hardware-video-device-path` case any more — see "The node Chrome
finds by itself" — and in a vendor session it reports mpv's fallback as a NOTE rather than a failure, because that
driver has no dma-buf import at all: the FAIL there would be about phase 2, not about the run.

**The one line that was noise.** `tva: the resource's dma-buf is not the AHardwareBuffer's fd for this AHB (dev/ino
differ): its own fd is registered too, and the export is not one object` appeared 17 times in that run — once per
surface, not per frame — and it is a false alarm. The check behind it was `os_same_file_description()`, whose only ways
to answer are `fcntl(F_DUPFD_QUERY)` and `kcmp(KCMP_FILE)`; on this kernel both are missing, measured in the guest with
a three-line probe: `fcntl(F_DUPFD_QUERY) = -1 errno=22 (Invalid argument)` and `kcmp(KCMP_FILE) = -1 errno=38
(Function not implemented)`. It therefore called every surface different, whatever the fds were. What the two fds
actually are, the table itself says: `xdesk-ahb: register … ino=683199` twice per surface, the second time for the
*exported* fd, with the same `(dev, ino)` — one dma-buf object, exactly the contract the route is built on. The
producer now compares `fstat`'s `st_dev`/`st_ino` (the table's own key) and only says the line, once, when they really
differ; `va-bridge-ahb-rgb.patch` carries it, so the quenched version needs the bundle and xdesk3 rebuilt like any
other change to that file.

### What phase 1 does not do

- **NV12 was dma-heap in phase 1** (mpv's zero-copy format), and phase 2 (the section below) makes it two
  AHardwareBuffers in a vendor session instead. The probe shows the driver also takes an NV12 AHB as a *single*
  external-format buffer with a sampler YCbCr conversion, but the conversion has to be an *immutable* sampler in the
  descriptor set layout, and zink's descriptor sets exist to bind any sampler to any texture — so that route is not the
  one taken: mpv does its own YUV→RGB and wants the planes apart.
- **No implicit sync on this path.** The vendor ICD has no dma-buf fences and the AHB import carries none either: the
  producer's freedreno work and the consumer's sampling are ordered by KGSL's own timeline and by the frame already
  being complete when it is exported, exactly as with the dma-heap buffer today. If the numbers show tearing or a
  frame late, that is the first suspect and it is a phase-2 item (a `VK_KHR_external_semaphore_fd` handshake), not a
  defect of the import.

## Design A, phase 2: a decoded NV12 surface is two AHardwareBuffers

mpv is the client here, and it does not import a *buffer*: `hwdec=vaapi` exports the surface with
`vaExportSurfaceHandle(..., DRM_PRIME_2, VA_EXPORT_SURFACE_SEPARATE_LAYERS)` and then creates **one EGLImage per plane**,
relabelling NV12's planes `DRM_FORMAT_R8` and `DRM_FORMAT_GR88` and doing the YUV→RGB in its own shader
(`video/out/hwdec/dmabuf_interop_gl.c`, `vaapi_gl_map`; the single-plane case relabels ARGB/BGRA and is what Chrome's
VPP path already covers). For that shape the only question is whether each *plane* can be an AHardwareBuffer on the
vendor driver, because that is the only import zink has there.

The probe answers it (A4/A5/A6 above, measured on the phone): **yes** — the Y plane as `AHARDWAREBUFFER_FORMAT_R8_UNORM`
and the interleaved chroma as Qualcomm's `HAL_PIXEL_FORMAT_RG_88` (0x10e, `R8G8_UNORM`), both allocated
`CPU_READ|CPU_WRITE|GPU_SAMPLED`, linear, stride-aligned, imported LINEAR and sampled byte for byte in channel order.
The public AHB enum has no two-channel 8-bit format — 0x3a is `R16G16_UINT` and this gralloc refuses it (A5b) — so the
chroma plane's constant is a vendor one; that is the whole price of the route, and it is one `#define` in the bridge,
not a client-visible difference.

The change is one patch, `va-bridge-ahb-nv12.patch` (`tva_bridge.c`), applied after `va-bridge-ahb-rgb` in both series:

| Piece | What it does |
|---|---|
| `tva_create_ahb_nv12_buffer` | in a vendor session, a `PIPE_FORMAT_NV12` surface is allocated as two AHBs — Y `R8` at the plane's own size, UV `RG_88` at half width and height — each imported into the bridge's own freedreno screen with the allocator's stride, each registered in the libgallium fd table by its own fd |
| `tva_ahb_plane_create` | one plane: allocate, `describe()` (the descriptor's stride is in **texels**, so bytes = stride × bytes-per-texel, with the row-length check that refuses a surprise), `resource_from_handle`, register, and the same `(st_dev, st_ino)` check against the exported fd that the BGRA path does |
| nothing else | the decode copy is already per plane (`tva_copy_frame_direct` → `tva_direct_copy_plane` maps each resource's own fd), `vlVaExportSurfaceHandle` already reports **one object per distinct dma-buf** — which is now two, offset 0 each — and the layer formats it reports come from the plane resources: `DRM_FORMAT_R8` and `DRM_FORMAT_GR88` |

**What stays exactly as it was.** Chrome's `VA_RT_FORMAT_RGB32` surfaces keep the single-BGRA-AHB path (the NV12 branch
runs after it and returns `NULL` for anything that is not NV12). The VPP reads those NV12 surfaces through the same
freedreno resources as before, so its input is unchanged in kind — only the memory behind it (gralloc instead of
dma-heap). A Turnip session never enters the function (`tva_ahb_output_enabled()` is false: no hybris linker, no
`/system`), and there the one-dma-buf contiguous NV12 path is what mpv has always used. **zink needs no change at all** —
the R8/R8G8 images go through `create_image_ahb` exactly as BGRA does — and **the registry ABI is unchanged**, so
xdesk-core does not need a new version for this (`NEED` stays 22).

`XDESK_VA_AHB_NV12=0` keeps the old dma-heap path in a vendor session, which is the A/B for the run below.

### What to rebuild, in order

1. **The one Mesa** — `sh linux/hwvideo/build-mesa.sh out` (the series carries `va-bridge-ahb-nv12`), then the release,
   then `MESA_ID`/`MESA_URL`/`MESA_SHA` in `linux/packages/xdesk-core/usr/lib/xdesk/xdesk-gpu`. It is the VA bridge and
   the zink that imports its buffers in one build, in both kinds of session - which is what the one Mesa is for.
2. **xdesk-core — no new version.** The table's ABI and the DSO are untouched; 26 is still right.

The series was compile-checked after the change: `build-mesa.sh` applies it to `b84f02a451` in order, and
`libgallium-27.0.0-devel.so` (zink, the VA bridge, freedreno) compiles and links from it with `-Wall -Wextra` and no
new warning. The probe binary itself builds on the phone with `sh ~/cbt/build-vendor-ahb-probe.sh`.

### The phone test (vendor session: Settings → Linux → Vulkan driver "高通原厂")

The probe first, because it is one command and it re-answers the premise on the build that is installed:

```
sh ~/cbt/build-vendor-ahb-probe.sh
sh ~/cbt/vendor-ahb-probe.sh > /tmp/ahb-probe.out 2>&1; echo $?
grep -E '^  A[456]' /tmp/ahb-probe.out
#   A4   PASS ... R8_UNORM ... in channel order
#   A5   PASS ... R8G8_UNORM ... in channel order
#   A5b  FAIL ...                      (the control; exit 2 is this line alone)
#   A6   PASS ... Y R8_UNORM ... UV R8G8_UNORM ...
```

Then mpv, which is the client this exists for — no option that changes the pipeline, just hardware decoding:

```
DMD_VA_LOG=1 mpv --hwdec=vaapi --vo=gpu --gpu-api=opengl --gpu-context=x11egl --length=8 ~/cbt/v.mp4 2>&1 | tee /tmp/mpv.out
grep -c 'mapping VAAPI EGL image failed' /tmp/mpv.out        # must be 0
grep -E 'Using hardware decoding|VO:|Using EGL dmabuf interop' /tmp/mpv.out
```

What a PASS looks like: `Using hardware decoding (vaapi)`, `Using EGL dmabuf interop via GL_EXT_EGL_image_storage`, a
`VO:` line **without** `--vf` and **without** a `vaapi-copy`/software fallback, `grep -c` zero, and with `DMD_VA_LOG=1`
two registrations per surface and no `is not an AHardwareBuffer` line from zink. Then the A/B on the same binaries:

```
XDESK_VA_AHB_NV12=0 mpv --hwdec=vaapi ...        # the dma-heap planes: zink refuses them, mpv reports the fallback
```

and the regressions: `linux/hwvideo/phone-check.sh` in the same session (Chrome's numbers unchanged — 0.3-0.7 % dropped,
one stream per codec in hardware, GPU process alive), then the same script in a Turnip session (mpv zero-copy as before,
Chrome unchanged). `adb logcat -d | grep -E 'AHardwareBuffer|dma-buf'` should show nothing per frame.

### What could still be wrong, in the order it would show

1. **A Vulkan import narrower than its AHB.** mpv asks EGL for each plane at `mp_image_plane_w/h` of the surface — for
   a codec whose surface is aligned taller than the displayed height, that can be *smaller* than the AHB the bridge
   allocated (which is `align(height, VL_MACROBLOCK_HEIGHT) / 2`). Sub-region import is legal for an AHB, but this is
   the one place the two sizes come from different lines of code. Symptom: `vkCreateImage`/`vkBindImageMemory` refuses,
   zink says the AHB would not import, mpv falls back — and the fix is to allocate the plane at the size the client will
   ask for (the VA surface's own `templat`, not the aligned one).
2. **Channel order on the chroma plane.** Measured in order (A5/A6), but if mpv's picture is red-blue-swapped the UV
   bytes are being read the other way round; the probe's `swapped` branch is what would say so.
3. **The stride round trip through KGSL.** `resource_get_handle` reports the pitch freedreno computed at import, and the
   decode copy writes rows at that pitch; A1 already proved the same round trip for BGRA at a padded width (322 → 384).
4. **A surface count past the table.** Two fds per NV12 surface and 64 entries: a decoder holding more than ~30 NV12
   surfaces would start missing, which `tva: the fd -> AHardwareBuffer table is not there` or zink's one-line miss log
   would name. mpv holds six.

## Chrome's GPU process: ANGLE's Qualcomm path, and the session that keeps it off

`linux/hwvideo/phone-check.sh` d) in a vendor session, on beta.20 / xdesk-core 23 / Mesa xdesk4, decoded all four
streams in hardware and imported the frames from AHBs — and the GPU process died three times in that one run:

```
[18850:18850:1209/125304.285578:ERROR:content/browser/gpu/gpu_process_host.cc:1042] GPU process exited unexpectedly: exit_code=8704
ProgramGL.cpp:828 (checkLinkStatus): Program link or binary loading failed: error: overlapping component is assigned to
fragment shader outputs _usk_FragColor and _ufsSecondaryColorOut (component=0)
```

**The shader is ANGLE's, and it is not legal GLSL.** `_ufsSecondaryColorOut` is the second colour of a dual-source
blend: Skia builds its advanced blend modes that way when the GL it is given offers dual-source blending. ANGLE is the GL
Skia is handed, and what it sent Mesa — from an `apitrace` of the phone's own Chrome 158 (0.8127.107) drawing canvas
blend modes — was

```
#version 450
layout(location = 0) out vec4 _usk_FragColor;
layout(location = 0) out vec4 _ufsSecondaryColorOut;
```

followed, before `glLinkProgram`, by `glBindFragDataLocationIndexed(program, 0, 0, "_usk_FragColor")` and
`glBindFragDataLocationIndexed(program, 0, 1, "_ufsSecondaryColorOut")`. The API call is ANGLE's intent, and on its own it
would be enough; the two `layout(location = 0)` qualifiers are what make the program unlinkable, because GLSL 4.60
section 4.4.2 says a location qualifier without an index *is* index 0 ("If index is not specified, the value 0 is used"),
so the pair declares two variables at fragment colour 0, index 0. Mesa rejects exactly that (`gl_nir_link_varyings.c`)
and is right to: nothing downstream can tell that the second was meant to be index 1.

So there is nothing here to fix in zink, and it is not a vendor-driver difference either. Round 17's probe
(`~/cbt/dualprobe.c`, repeated in round 77) shows both legal spellings link on the same zink: outputs with no layout
qualifier at all plus those two `glBindFragDataLocationIndexed` calls, or `layout(location = 0)` plus
`layout(location = 0, index = 1)`. And llvmpipe reproduces the failure line for line, because the shader never reaches a
Vulkan driver at all — it fails at GL link time, above zink.

**Why ANGLE writes it that way.** Its `explicitFragmentLocations` feature puts a location on every fragment output that
has none, and it is on whenever it classifies the GPU as Qualcomm's own GL driver
(`ANGLE_FEATURE_CONDITION(features, explicitFragmentLocations, isQualcomm)`, ANGLE at chromium/8127; the bug is ANGLE
issue 431097618). And the classification is not only the GL strings:

- `GetVendorID()` concatenates `GL_VENDOR` and `GL_RENDERER` and looks for NVIDIA, ATI/AMD/Radeon, Qualcomm, Intel,
  Imagination, Vivante, Mali — case-sensitively. zink's answer is `"Mesa"` + `"zink Vulkan 1.3(Adreno (TM) 830
  (QUALCOMM_PROPRIETARY))"`, which matches none of them: `QUALCOMM` is upper case there.
- On anything but Android it then calls `angle::GetSystemInfo()` and, when the strings named no vendor, takes the
  vendor id of the active GPU from there. Chrome's build gets that scan from libpci — the same `/sys/bus/pci` tree that
  `libpci3` is in xdesk-core's `Depends` for — and the device XDesk presents is `5143:0001`, so ANGLE gets 0x5143:
  Qualcomm.

So ANGLE decides "Qualcomm's own driver" about a GPU whose GL driver is Mesa - which it also knows: `isMesa` stays true,
and every other Qualcomm workaround in that file is gated `!isMesa && isQualcomm` and is therefore already off here. This
one is not gated, and that missing `!isMesa` is the whole defect.

**What is done about it.** The session says so, once, for every Chromium-based program at the same time
(`xdesk-session`):

```
export ANGLE_FEATURE_OVERRIDES_DISABLED=explicitFragmentLocations
```

Chrome's GPU process, Steam's CEF webhelper and every Electron program (VS Code, Discord, Obsidian) inherit it and turn
that one workaround off — that one only, the rest of ANGLE's Qualcomm set stays as ANGLE chose it. It is not a
per-application entry, nothing is rebuilt per program, and the phone now reports the vendor it actually has:
`zink-drirc-chromium.patch`, the drirc entry that used to answer ANGLE's vendor question with
`angleisbroken (Vivante)` for the executables named `chrome`/`chromium`, is deleted in xdesk17 for exactly that reason —
it could never cover `steamwebhelper`, which is what leaves Steam's window black in a vendor session.

(The entry worked, and freedreno's `00-msm-defaults.conf` still carries that spelling for the same reason: ANGLE knows
Vivante's name but has no GL feature condition that acts on it. It was the wrong layer, not a wrong value.)

**Reproduced, and the fix measured, with the phone's own Chrome.** In the Ubuntu 26.04 arm64 VM (Xvfb, Mesa 26.2.4
llvmpipe, GL 4.6), `google-chrome-stable` 158.0.8127.107 — the build the phone has (apt names `158.0.8127.107-1`, from
dl.google.com's arm64 repository) — on a page that draws canvas blend modes:

| the chrome process | ANGLE's renderer string | GPU process |
|---|---|---|
| plain: nothing classified | `ANGLE (Mesa, llvmpipe ..., OpenGL 4.6)` | alive, no link error |
| classified Qualcomm (a drirc `force_gl_vendor` for chrome, Mesa only) | `RENDERER none` — the process died before it answered | **dead 3x, exit_code=8704, six lines of that link error** |
| classified Qualcomm + `ANGLE_FEATURE_OVERRIDES_DISABLED=explicitFragmentLocations` | `ANGLE (Qualcomm, llvmpipe ..., OpenGL 4.6)` | alive, no link error, five blends exact |

The classification alone is the trigger and the session's variable is the whole fix: same Mesa, same page, same Chrome,
only the feature's state differs. The second row is what Steam's webhelper does in a vendor session today; the third is
what the desktop does with the export in `xdesk-session`. (The VM's GL driver is llvmpipe, so the classification is made
with a per-process drirc directory, `DRIRC_CONFIGDIR`; on the phone it comes from the PCI identity.)

**What does not work.** Letting the API's index win over a location declared in the shader would accept the program, but
it would be accepting a spec violation on ANGLE's behalf: GLSL 4.60 says a location without an index is index 0, so no
implementation can render those two outputs as a dual-source pair — the second one is simply not bound to the second
blend input. Removing dual source instead (`disable_blend_func_extended`, or `mesa_extension_override =
-GL_EXT_blend_func_extended`) hides the symptom by taking the capability away: `ARB_blend_func_extended` is one of Mesa's
requirements for GL 3.3 (`version.c`, `ver_3_3`), the desktop context drops to 3.2, ANGLE can no longer back an ES3
context (`GLES3 is unsupported and ES version fallback is disabled`) and the GPU process exits during initialization
instead. Both were measured in that VM.

### What has to be rebuilt and published

1. **The one Mesa** — `sh linux/hwvideo/build-mesa.sh out` (pin `b84f02a451`, the one series) changes only by the
   deleted entry, and is xdesk17 because the tarball no longer carries a Chromium-only drirc spelling. Then the
   release, then `MESA_ID`/`MESA_URL`/`MESA_SHA` in `linux/packages/xdesk-core/usr/lib/xdesk/xdesk-gpu`.
2. **The APK** — `xdesk-session` is an asset of it and the export above lives there; nothing else in the APK changes.
3. **xdesk-core** — nothing of its own; a `MESA_ID` bump is Claude's, once per beta.

The series was applied in order on `b84f02a451` and compiled in the 26.04 arm64 VM (`build-mesa.sh`:
`libgallium-27.0.0-devel.so` and `termuxva_drv_video.so` build, and the tarball's file list matches
`mesa-filelist.txt`).

### On the phone

d) prints the outcome for the run that is happening, so one run says whether the session's variable reached Chrome:

```
linux/hwvideo/phone-check.sh                                      # d): no link error, GPU process alive, renderer is the GPU's
ANGLE_FEATURE_OVERRIDES_DISABLED= linux/hwvideo/phone-check.sh    # the control: the feature back on, d) fails on the link error
```

`~/cbt/r77/desk.sh` is the desktop-side check for what d) cannot see: Steam's own window (CEF, i.e. `steamwebhelper`)
in a vendor session and in a plain one, and a Chromium program that is not named `chrome` — the two things a
per-executable drirc entry could never cover.

The export stays until ANGLE gates the feature on `!isMesa` (issue 431097618); then it is one line to delete, and
nothing else depends on it.

## "Program link or binary loading failed with no info log": a binary from the other driver (round 98, xdesk19)

Steam's own window is black in a vendor session (beta.51, xdesk18), and its GPU process log carries ten lines of

```
ProgramGL.cpp:670 (checkLinkStatus): Program link or binary loading failed with no info log.
```

They are not link failures, and they are not the black window. Both facts are in the logs of the runs already made.

**Which layer leaves an empty info log.** `ProgramGL::checkLinkStatus` (ANGLE at `5d4df51d1d7d`, the commit Steam's
webhelper reports) logs the info log it read when `GL_INFO_LOG_LENGTH > 1`, and this line when it is empty; a failed
`glLinkProgram` in Mesa always writes one — the same log's other variant, 1640 of them in one Turnip session on
10 December, is *"…failed: error: overlapping component is assigned to fragment shader outputs `_usk_FragColor` and
`_ufsSecondaryColorOut`"*, i.e. the `explicitFragmentLocations` bug above, reported with Mesa's own text. An empty log
comes from the other caller of that check: `glProgramBinary`. Mesa refuses a program binary whenever the header's
blake3 does not match the current driver key (`_mesa_program_binary`, `src/mesa/main/program_binary.c`) — and for zink
that key is hashed from the Vulkan `pipelineCacheUUID`, the driver's driconf block and its compiler workarounds
(`zink_screen.c`, `screen->disk_cache`). Turnip's `pipelineCacheUUID` is not the proprietary driver's, so a binary
serialized under one can never load under the other; the refusal sets `GL_LINK_STATUS` false and writes nothing.

**Why the cache holds the other driver's binaries.** ANGLE's program cache is keyed on ANGLE's own hash of the shader
sources and its version, not on the GPU, and it lives in Steam's `--cachedir` (`config/htmlcache`), which survives a
driver change. In the vendor run of 11 December 06:52 there are 30 refusals in two startup bursts; in the Turnip run
of 10 December 22:58 there are 28. Both directions, one cache.

**Why it is not the black window.** `Program::loadBinary` initialises its result to `egl::CacheGetResult::Rejected`
and only `ProgramGL::load`'s success path overwrites it, so a refused binary puts the front-end back on the path that
links from the sources (`returning to the caller results in link happening using the original shader sources`, its own
comment). A refusal costs a link, not a program — and the same lines are in Turnip sessions, where Steam draws. The
step that measures this end to end is `desk.sh nobin` (ANGLE's `disableProgramBinary`).

**What is left, and where to look next.** The vendor and Turnip GPU reports of two consecutive runs differ in exactly
one ANGLE feature — `flushOnFramebufferChange`, `disabled` under Turnip and `enabled` here — because a vendor session
exports it (`xdesx-gpu-env`; its comment says a vendor session needs it for stale framebuffer contents). Upstream turns
that feature on for Apple + 9th-gen Intel only (`IsApple() && Has9thGenIntelGPU`), and what it does is a `glFlush` on
every framebuffer binding change (`StateManagerGL::bindFramebuffer`). Everything else ANGLE reports is identical
between the two runs: the extension string, `Max. MSAA samples`, `emulatePixelLocalStorage` on and the three
framebuffer-fetch/pixel-local-storage support flags off in both, and every GpuMemoryBuffer format "Software only" in
both — so there is no evidence here that the vendor zink path claims a capability it cannot do. `~/cbt/r98/desk.sh`
(the desktop's terminal) settles it in four restarts, printing one `RESULT` line per step: `ab` (that export off),
`nobin` (no program binaries), `clean` (the caches moved aside), `cefsoft` (CEF's CPU path, the control).

**xdesk19** is this series with the refusal made speakable: `program-binary-says-why` writes the reason into the
program's info log, so the next occurrence reads `Program link or binary loading failed: the program binary was
serialized by a different driver or Mesa build and cannot be loaded` instead of a line that names neither the driver
nor the cache. Nothing in Mesa's behaviour changes; `needs xdesk-core bump` for `MESA_ID`/`MESA_URL`/`MESA_SHA`.

## A vendor session's black window: zink without kopper cannot present (round 99, xdesk20)

Four steps of round 98's `desk.sh` came back BLACK on the owner's display and one came back PAINTS: with ANGLE's
`flushOnFramebufferChange` off, with `disableProgramBinary`, with the shader and program caches moved aside, and with
CEF's CPU path (`-cef-disable-gpu`) it *paints* — owner's eyes and the window's own pixels agreeing each time. So it is
not the flush feature, not the program binaries, not a cache, and it is GL: the failure is inside the shared GL path
every one of those steps shares, below CEF's UI.

**The one thing Steam does to GL that Chrome does not.** `~/.local/share/Steam/steamrtarm64/steamwebhelper.sh` — Valve's
own launcher, `exec`ed for the webhelper and everything it forks — exports `LIBGL_KOPPER_DISABLE=true` (`echo
"setting LIBGL_KOPPER_DISABLE=true for steamwebhelper to get store working properly"`), and `steamclient.so` carries the
same name for the client process. Chrome sets nothing of the kind,
and Chrome draws in the same vendor session. With kopper off, zink does not present through a Vulkan swapchain; it
becomes a plain DRI3 client of `loader_dri3` (`src/glx/dri3_glx.c`, `glxext.c`, `drisw_glx.c`, `egl_dri2.c` — all four
read the variable), and `loader_dri3` presents by handing the X server **a dma-buf file descriptor of the window's back
buffer** (`dri3_alloc_render_buffer` → `dri_create_image(__DRI_IMAGE_USE_SHARE|SCANOUT|BACKBUFFER)` →
`dri_image_get_handle(DRM_API_HANDLE_TYPE_FD)`).

**And the vendor ICD exports no dma-buf at all.** That is already in this file's rounds 85/89: the vendor driver imports
AHardwareBuffers and not dma-bufs, `zink-ahb-import` gives zink an *import-only* `caps->dmabuf` there, and export stays
off because `vkGetMemoryFdKHR` of a `DMA_BUF` is unsupported. `zink_resource.c`'s `get_export_flags()` refuses the
allocation outright when a resource needs an export handle and `have_EXT_external_memory_dma_buf` is false; and where
the resource exists already, `zink_resource_get_handle()`'s export path cannot produce the fd either. So on a vendor
session, a zink client without kopper never gets a back buffer: `dri3_find_back_alloc()` returns NULL, the swap is
dropped, and the window keeps the server's initial black — with **nothing** in the client's stderr, because every step
of that chain reports failure with a NULL return and no log line. Turnip exports dma-bufs, so the same client draws in a
Turnip session; that is the whole difference between the two sessions' pictures.

This also explains the two log shapes round 98 left open: the vendor webhelper's stderr
(`~/.local/share/Steam/logs/steamwebhelper.log`) carries no `gbm_wrapper` dma-buf lines at all (Chromium's GBM export
path refuses before it is asked — `caps->dmabuf` has no `DRM_PRIME_CAP_EXPORT` there) and its GPU report lists every
GpuMemoryBuffer format as "Software only" in both drivers. The UI's pixels cross processes over shared memory, so
nothing in CEF's shared-image route is involved: only the composer's own window, which is the only place the vendor
session has no dma-buf.

**The fix is not a Steam flag.** `LIBGL_KOPPER_DISABLE` is a client's opinion about a presentation path, and a client
cannot see that on this stack it means no picture. So the session states the platform's requirement —
`XDESK_KOPPER=1`, set by `xdesk-session` in a vendor session — and Mesa honours it over the client's variable, once,
with a line naming what it overrode (`xdesk-kopper`: `util/xdesk_kopper.c`, one predicate behind the four call sites).
Kopper is the path Chrome, `glxgears` and every other client of the session already take, and the vendor driver's
swapchain is the WSI layer's AHardwareBuffer route this file documents in rounds 85-89. A Turnip session exports
dma-bufs, needs nothing, and leaves the variable alone.

`~/cbt/r99/desk.sh` (the desktop's terminal) both *verifies* the layer without touching Steam and *shows* the fix:

| step | what it does | what a PAINTS result means |
|---|---|---|
| `gears` | `glxgears` for 6 s, kopper as the session has it | the vendor session's zink presents at all (the control) |
| `gears-nk` | the same with `LIBGL_KOPPER_DISABLE=1` | **the layer**: if this one is black and `gears` paints, non-kopper zink has no picture on this driver, and CEF's forced non-kopper path is the black window |
| `kopper` | Steam with that one `export` removed from Valve's `steamwebhelper.sh` (restored afterwards) | the fix works: kopper in the webhelper is all Steam needs |
| `soft` | Steam with `LIBGL_ALWAYS_SOFTWARE=1` for the webhelper (llvmpipe) | the shared-image route is fine and only GL-on-the-vendor-driver is broken |
| `turnip` | Steam started with `xdesx-gpu-run turnip` inside this same vendor session | the baseline, measured in one session instead of two |
| `revert` | Steam with the session's own environment | — |

Every Steam step keeps round 98's owner prompt (look at the window, `y`/`n`) and its 25 s settle, reads the window's
own pixels *and* the same rectangle of the root, and now also saves the webhelper's stderr beside them and counts the
`ZINK:`/`DRI3:` lines in it — the channel that said nothing in the vendor session and everything in the Turnip one.

**xdesk20** is xdesk19 plus `xdesk-kopper`; the session asset change (`XDESK_KOPPER=1`) is in the APK.
`needs xdesk-core bump` for `MESA_ID`/`MESA_URL`/`MESA_SHA`.

## The render node zink cannot name: a Turnip session's GL (round 26, xdesk6)

A Turnip session's check (beta.22, xdesk5: `scratchpad/zc26/b21.txt`) failed a) and d) where beta.18's had passed a):
`eglinfo -B -p x11` answered `llvmpipe (LLVM 22.1.2)` and plain Chrome's GPU process died after one frame, with

```
MESA: error: ZINK: failed to choose pdev
... nullptr returned from gbm_bo_import
... CreateSharedImage: could not create backing.
```

while the same log's WebGL line said `ANGLE (angleisbroken (Vivante), zink Vulkan 1.4(Adreno (TM) 830v1
(MESA_TURNIP)), OpenGL 4.6)` — so zink *could* reach the GPU in that process, on the displays that were not made from
the render node. The chain, each link measured on the phone over SSH (`~/cbt`, no X needed):

1. **The node is a DRM render node to libdrm.** `/dev/dri/renderD128` is `226:128` (Burrow's binding of `/dev/kgsl-3d0`,
   with the sysfs tree under it), so Mesa's `zink_render_rdev()` (`drmGetDevice2()` + `stat()` of the render node)
   answers `dev_major = 226` and zink turns its DRM device matching on.
2. **The match can never answer on KGSL.** `zink_get_display_device()` compares `VkPhysicalDeviceDrmPropertiesEXT`'s
   `renderMajor`/`renderMinor` against that; Turnip does not advertise `VK_EXT_physical_device_drm` on KGSL at all
   (`tu_device.cc`: `.EXT_physical_device_drm = !is_kgsl(instance)`), and no patch of this tree changes that. So the
   match returns -1 for every device.
3. **The only relaxation was "exactly one device".** `choose_pdev()` had
   `if (idx == -1 && !adapter_luid && !cpu && pdev_count == 1) idx = 0;` — and the guest enumerates **three**: Turnip
   twice (Ubuntu's `mesa-vulkan-drivers` ships `freedreno_icd.json`, the Mesa tarball ships
   `freedreno_icd.aarch64.json`, both naming the same `libvulkan_freedreno.so`) and lavapipe (Ubuntu's `lvp_icd.json`).
   `vulkaninfo --summary` in a Turnip session: `GPU0` Turnip, `GPU1` Turnip, `GPU2` llvmpipe.
4. **So every display made from the node became llvmpipe**, and with it `gbm_bo_import()` — a software device has no
   dma-buf import, which is the NULL Chrome dies on. Displays made from no node (ANGLE's) took the first device instead
   and got Turnip: the log's two halves.

Measured, on the phone, in the Turnip environment (`env -u VK_DRIVER_FILES -u XDESK_VENDOR_VULKAN -u
LD_LIBRARY_PATH`, `MESA_LOADER_DRIVER_OVERRIDE=zink`):

| run | EGL renderer (surfaceless and GBM) |
|---|---|
| the session's own ICD list | `llvmpipe` + `MESA: error: ZINK: failed to choose pdev` |
| `VK_DRIVER_FILES=freedreno_icd.json:freedreno_icd.aarch64.json` (two Turnips, no lavapipe) | `llvmpipe` — so it is the count, not the CPU device |
| `VK_DRIVER_FILES=freedreno_icd.aarch64.json` (one, what `xdesx-gpu-run turnip` sets) | `zink Vulkan 1.4(Adreno (TM) 830v1 (MESA_TURNIP))` |
| `MESA_VK_DEVICE_SELECT_FORCE_DEFAULT_DEVICE_DRI3=1` (lfdevs' escape hatch: no matching, device 0) | `zink ... (MESA_TURNIP)` |

A single ICD is enough to pass — `xdesx-gpu-run turnip` names one for every child it starts, which is a workaround, not
the fix: a session names none, and beta.18's check ran `eglinfo` straight in the session too. So what differs is that
session's enumeration, not the way the check starts its client (see "What is not established").

### The fix

`zink-pdev-without-drm-props` (system Mesa, xdesk6): when the DRM match finds nothing, take the device if there is
exactly **one distinct** non-CPU device — the same answer the single-device relaxation gives, for a system that has
other devices beside it; the same device enumerated twice (two ICD manifests, one library) counts as one, and two
devices that differ still fail, because with no DRM metadata there is nothing to choose between them with. The vendor
session is unaffected: its `vendor.json` names one ICD, so its one device is chosen exactly as before.

### What to rebuild, in order

1. **The one Mesa** — `sh linux/hwvideo/build-mesa.sh out` (pin `b84f02a451`, the series carries
   `zink-pdev-without-drm-props`), then the release, then `MESA_ID`/`MESA_URL`/`MESA_SHA` in
   `linux/packages/xdesk-core/usr/lib/xdesk/xdesk-gpu`. This is the whole fix: a Turnip session's GL is the system
   libgallium, and `xdesk-gpu` unpacks it for every session.
2. **xdesk-core 25** — the Mesa pin in `xdesk-gpu` and the app's `NEED` (`xdesk-update`).
3. **The APK — not for this.** A vendor session's GL is the same system Mesa now; nothing of this is in the bundle.

The xdesk6 tarball this tree built (`sha256 8bb811bf…107e0cde`) applied all fourteen patches of the round to
`b84f02a451`, kept lfdevs' shape exactly (`check-mesa-filelist.sh`: 90 entries, the same list) and needed no new package
(`mesa-needs-packages.sh`: the 24, all already in xdesk-core's `Depends`). The decision itself was also run as a
table, outside Mesa, on the six shapes that matter — two Turnips and lavapipe, one manifest, lavapipe alone (still an
error: no GPU to take), two *different* GPUs (still an error), the vendor ICD alone, and the CPU device first.

### The check (Turnip session: Settings → Linux → Vulkan driver "Turnip")

```
linux/hwvideo/phone-check.sh          # a) zink Vulkan 1.4(Adreno (TM) 830v1 (MESA_TURNIP)); d) GPU process alive
```

and, over SSH in the same session, the probe this round used — it needs no X and answers a), and the GBM half of d),
directly (`linux/hwvideo/pdev-probe.c`):

```
gcc -O2 -o ~/cbt/pdev-probe linux/hwvideo/pdev-probe.c -ldl     # on the phone, from a copy of this tree
cd ~/cbt && MESA_LOADER_DRIVER_OVERRIDE=zink ./pdev-probe       # surfaceless and gbm: zink ... (MESA_TURNIP), no
                                                               # "MESA: error: ZINK: failed to choose pdev"
```

Measured this round, in the Turnip environment and with the session's own ICD list: the **installed** xdesk5
libgallium printed `failed to choose pdev` twice and `renderer=llvmpipe (LLVM 22.1.2, 128 bits)`; the **xdesk6
tarball**, unpacked in `~/cbt` and put on `LD_LIBRARY_PATH` instead of installed (`LD_LIBRARY_PATH=~/cbt/mesa6/usr/lib/aarch64-linux-gnu
LIBGL_DRIVERS_PATH=$.../dri`), printed `renderer=zink Vulkan 1.4(Adreno (TM) 830v1 (MESA_TURNIP))` for the surfaceless
display and an EGL display on the GBM device with no error at all — the whole fix, on the phone, without installing
anything. The same probe in a vendor session (the shell's own environment, `VK_DRIVER_FILES` from `vendor.json`) gives
`zink Vulkan 1.3(Adreno (TM) 830 (QUALCOMM_PROPRIETARY))` with both libgalliums: the vendor path does not move.
`MESA_VK_DEVICE_SELECT_FORCE_DEFAULT_DEVICE_DRI3=1` is the A/B on xdesk5 that needs no rebuild (lfdevs' escape hatch:
it skips the matching and takes the first device); with xdesk6 no variable is needed, and the check must pass with
none.

### What is not established

Which of the three devices, or which answer from `drmGetDevice2()`, differs from beta.18 — the guest keeps no record of
the beta.18 enumeration (the state file names the Mesa build, not its device list), and both inputs are outside Mesa:
the ICD set comes from Ubuntu's packages plus the tarball's manifest, the `226:128` answer from the container's node.
What is established is that the answer no longer depends on either: with the patch, one GPU behind one node is chosen
whether it is enumerated once or twice, and beside a software device.

## Round 29: three things a vendor session was missing

Round 28 left three answers open. This round finds the first one's real cause and fixes it where it is built, takes
the second as far as a build can without a phone, and pins the third's runtime and removes the variable it stood in
for. All three are measured in the **vendor session** (Settings → Linux → Vulkan driver "高通原厂"), because that is
where the differences are.

### Firefox's VA-API device: the bundle had no OpenGL ES (A)

The full analysis is in "Firefox's DRM device" above: glxtest's EGL probe fails at `eglCreateContext` of an **ES3**
context because the bundle's libgallium was built `-Dgles2=disabled`, so it never reaches the `EGL_DEVICE_EXT` query
that would have recorded `/dev/dri/renderD128`, falls back to `glx_probe`, and hands its VA-API test an empty device
path. `build-backend.sh` built it `-Dgles2=enabled` from then on and refused a build whose `build.ninja` did not say
`-DHAVE_OPENGL_ES_2=1` (the one Mesa's `build-mesa.sh` does the same, and there is no other build); `egldev.c` runs the
same three steps before the device query, so the failing call is one line of its output. Nothing else changed: the
system Mesa already had GLES, and a Turnip session's GL is the system Mesa.

### VLC's derive: the copy does not go through a driver transfer any more (B)

VLC 3's `glconv_vaapi_x11` derives an image from the first surface of the pool **only as a capability probe**
(`tc_vaegl_get_pool`); its per-frame path uses `vaExportSurfaceHandle(PRIME_2)`. The probe still has to succeed, and
it creates one EGLImage per plane from `image.offsets[]`/`pitches[]`, so the derived image must be one object with the
UV plane at a real offset in it. `va-bridge-derive-image.patch` copies the surface's planes into one linear dma-buf
for that call. Round 28's version of that copy used `pipe->texture_map()` on the source, which was written against a
plain session's surfaces (freedreno allocations) and was never exercised on a vendor session's - there the source
planes are imported AHardwareBuffers (`va-bridge-ahb-nv12.patch`), and that is a different transfer: the image must
reproduce the allocator's bytes at the allocator's stride, not a staging blit of an imported buffer.

The copy now reads and writes each plane through `resource_get_handle()` - the plane's own dma-buf, the same call
`tva_direct_copy_plane` already writes a decoded frame through, on both kinds of surface - and the image's
`pitches[]`/`offsets[]` come from `tva_bridge_contiguous_layout()`, i.e. from the buffer's export: the page the
allocator keeps between the planes is reported, which the old "layer stride" arithmetic got wrong for any height whose
Y plane is not a whole number of pages (a 360p surface, for one). The surface's own layout is untouched and
`vaExportSurfaceHandle` does not change.

What the desktop run still has to answer is the *import* VLC's probe makes next, and it is a different question from
derive: on a vendor session the GL is zink over the Qualcomm ICD, which has no dma-buf import, and a derived image is
one dma-buf by definition - importable there only if it is an AHardwareBuffer the session's table knows
(`zink-ahb-import.patch`). The copy is a dma-heap buffer, so if the probe's `eglCreateImageKHR` refuses it, zink says
one line (`... is not an AHardwareBuffer of this session's VA bridge ...; this screen has no dma-buf import`) and VLC
falls back to software with it - that line, not the derive result, is what says whether VLC is zero-copy in a vendor
session. A Turnip session's zink has real dma-buf import and takes the copy as it is.

### Firefox's shared memory: the runtime is the fix, and the variable is gone (C)

`burrow.lock` now pins `c8c6706` (the reopen of `/proc/self/fd/N` as a `dup()`, one commit on the previous pin) with
the sha256 a build in the lock's documented environment produces (`cd350b9f…`, verified byte for byte from two fresh
checkouts in an Ubuntu 24.04.5 arm64 VM with clang/LLD 18.1.3). With that runtime Firefox's memfd test passes, so
`xdesk-session` no longer exports `MOZ_SHM_NO_SEALS` and `xdesk-core`'s postinst no longer writes it - and removes the
line from `/etc/environment` on a system upgraded from the package that did (nothing per application).

### What to rebuild, and what to run in the desktop

1. **The one Mesa (xdesk7)** (A's GLES, B's derive and the four patches the bundle had): `sh linux/hwvideo/build-mesa.sh
   out`, then the release, then `MESA_ID`/`MESA_URL`/`MESA_SHA` in
   `linux/packages/xdesk-core/usr/lib/xdesk/xdesk-gpu` (the owner's step). One build serves GL, GLES, GBM, Turnip and
   VA-API in both sessions; nothing of it is in the APK any more.
2. **The APK** (C's runtime): `burrow.lock` is read by the release workflow's `burrow-runtime` job, so the same APK
   carries the fixed runtime. Its GPU bundle is now only the vendor Vulkan runtime.
3. **xdesk-core 27** (C's `/etc/environment`, and the VA names that come from the tarball now): a new package version,
   because the postinst changed.

The one series applies in order on `b84f02a451` (nineteen patches) and `libgallium-27.0.0-devel.so` builds in an Ubuntu
26.04 arm64 VM with `build-mesa.sh`'s own configuration. `REVISION` is `xdesk7`: a tarball whose patch list differs
from xdesk6's must not carry xdesk6's name (`xdesk-gpu` refuses a hash that does not match, and a rebuild never
reproduces the bytes).

In the desktop's own terminal (vendor session):

```
# A. Firefox's glxtest: TEST_TYPE EGL and DRM_RENDERDEVICE /dev/dri/renderD128;
#    eglCreateContext(ES): (nil) err=0x3009 before a build without GLES
cd /root && DISPLAY=:19 MOZ_GFX_DEBUG=1 /usr/lib/firefox/gfxtest glx 2>&1 | tee /tmp/ffglx.txt >/dev/null
grep -E 'GLX_TEST|TEST_TYPE|DRM_RENDERDEVICE|DRI_DRIVER|RENDERER|VENDOR|MESA_ACCELERATED' /tmp/ffglx.txt
DISPLAY=:19 /home/xdesk/cbt/egldev | grep -E 'eglChooseConfig|eglCreateContext|eglMakeCurrent|EGL_DRM|drmGetDevices2'

# ...and the VA-API test the same process then runs against that path (must be TRUE)
DISPLAY=:19 /usr/lib/firefox/gfxtest vaapi -d /dev/dri/renderD128   # VAAPI_SUPPORTED TRUE

# B. VLC: with xdesk7 installed, no software fallback.  DMD_VA_LOG names the copy; a zink line about
#    "is not an AHardwareBuffer" is the import, not the derive (see B above)
DMD_VA_LOG=1 vlc ~/cbt/v.mp4 --play-and-exit 2>&1 | tee /tmp/vlc.log
grep -E 'derived image copy|vaDeriveImage|glconv_vaapi_x11|Using hardware decoding|is not an AHardwareBuffer|Can.t create Image' /tmp/vlc.log
# the same sequence on its own, against the installed one Mesa:
LIBVA_DRIVER_NAME=termuxva ~/cbt/derive-vlc    # NV12 ... offsets=0/<aligned>

# C. Firefox with no MOZ_SHM_NO_SEALS anywhere (the APK carries the fixed runtime):
grep -c '^MOZ_SHM_NO_SEALS=' /etc/environment                  # 0 after xdesk-core's postinst has run
firefox https://example.com & sleep 20; pgrep -c -f 'firefox.*contentproc'   # content processes alive
```

A note on what "hardware" means in B: VLC's own update path is `vaExportSurfaceHandle(PRIME_2)`, which in a vendor
session exports the two AHardwareBuffers the surface already is - the same objects mpv imports - so VLC's frames are
importable even when the probe's derived image is not. What the probe decides is whether the `vaapi` glconv is used at
all.


## Round 30: one Mesa (1.0's structural change)

The one Mesa exists. There is no second build of Mesa anywhere in the system: `xdesk-gpu` unpacks lfdevs' tarball,
rebuilt here with one patch series, and that tarball is the GL, EGL/GLES, GBM, Vulkan (Turnip) and VA-API driver of
both kinds of session. What went, and what replaced it:

| Was | Now |
|---|---|
| `linux/chrome-zink/external-video/build-backend.sh`: the APK bundle's own Mesa (`b67039566476` + 13 patches), a `cp --reflink` of it at `graphics/libgallium-27.0.0-devel.so` as a vendor session's GL | nothing: a vendor session's GL is the system libgallium, like every session's |
| the same DSO as `video/backend/termuxva_drv_video.so`, the VA driver of every session | `dri/termuxva_drv_video.so` and `dri/kgsl_drv_video.so`, the tarball's symlinks into its libgallium |
| `linux/hwvideo/va-facade.cc`, a DSO that opened the bundle's gallium `RTLD_LOCAL` so two libgalliums' symbols never met | nothing: one libgallium, so there is nothing to isolate |
| `xdesk-gpu` unpacking the tarball with `--exclude` of libva's two names, and xdesk-core's postinst/trigger putting its own copies back | the tarball unpacks whole; libva's names are its symlinks |
| `. xdesx-gpu-env video` in a Turnip session, `XDESK_GPU_DIR` in `xdesk-session`/`xdesk-sshd`/`xdesx-gpu-run`, the bundle's `graphics/` in `LD_LIBRARY_PATH` | nothing: no session unpacks the bundle for Mesa, and `LD_LIBRARY_PATH` names `deps/` only (libhybris, for the vendor ICD) |
| `linux/chrome-zink/build-kopper.sh` building a private GLX into the bundle's `glx/` (nothing loaded it) | nothing: the system libGLX_mesa does zink in both sessions |
| two pinned Mesa sources (`b84f02a451`, `b67039566476`) and two patch lists | `b84f02a451` and `linux/hwvideo/mesa-patches`, in the order `build-mesa.sh` applies them |

What the APK's GPU bundle still is: the vendor Vulkan runtime - the Qualcomm ICD manifest, libhybris, and the
`VK_LAYER_window_system_integration` WSI layer that presents it on XDesk's X server (`linux/vendor-wsi`). A vendor
session sources `xdesx-gpu-env` for those; a Turnip session sources nothing.

Why the base is `b84f02a451`, which of the bundle's commits came over as patches and which did not: "The one Mesa",
above. What this round changes for a check: `linux/check/display-check.sh` asserts the invariant this round exists for -
libva's two names and the GL driver are one file - in whichever kind of session it is run, and `phone-check.sh` still
does a)-d).

### What beta.25 left red, and what answers it

**VLC, both sessions.** VLC 3's `glconv_vaapi_x11` decides whether to use VA-API by *deriving* an image from the first
surface of the pool, and the image it derives is one object with the planes at offsets in it
(`tc_vaegl_get_pool`, `modules/video_output/opengl/converter_vaapi.c`). A plain session can take that shape: zink over
Turnip imports dma-bufs. A vendor session cannot - the Qualcomm ICD imports *AHardwareBuffers*, one whole buffer per
import, one format each, no offset into an allocation - so no copy the bridge makes could ever be imported there, and
round 30's "copy the planes into one dma-heap dma-buf" produced an image whose import was refused at the first
`eglCreateImageKHR` (that is the `zink: fd 55 ... is not an AHardwareBuffer of this session's VA bridge` line).

The driver now answers that question itself, before any import: `tva_bridge_contiguous_copy()` refuses on a session
whose GL is zink over the vendor ICD (`tva_ahb_gl_session()`, i.e. the hybris linker a vendor session exports - the same
gate that makes the surfaces AHBs, and *not* `XDESK_VA_AHB`, which is a test's switch for what the frames are). It says so
once - `tva: vaDeriveImage: this session's GL imports AHardwareBuffers only, and a derived image is one dma-buf with
its planes at offsets in it: no image is derived` - and `vaDeriveImage()` answers `OPERATION_FAILED`, which is VLC's
own clean fallback path: it drops the converter and plays the file without a failed import in the middle. The surface's
own export (`vaExportSurfaceHandle`, two objects, one per plane - what mpv imports) is untouched and stays zero-copy,
so nothing about *decoding* changes; what a vendor session does not get is VLC's zero-copy *display*, and
`display-check i)` reports that as a NOTE with the reason instead of a FAIL.

The check also had the wrong instrument. VLC at its default verbosity prints errors only: "using glconv module
glconv_vaapi_x11", "Can't create Image KHR: kernel too old ?" and "Using vaapi for hardware decoding" are info and
warning lines, and the driver's own lines are not VLC's at all. So a run that fell back could leave a log with nothing
in it to read - and so could a run that *worked*: the two lines a plain session would have left (the bridge's
"tva: derived image copy", from `DMD_VA_LOG`, and VLC's info-level hardware-decode line) were both outside the old
grep, which is why round 30's plain session was a FAIL with an empty reason and could not be told apart from a
fallback. `i)` now runs `vlc -vv --play-and-exit --run-time=8`, keeps the exit status, and judges from named lines:
the converter chosen, the hardware-decode line, the bridge's copy, and whichever step refused. A crash is a FAIL with
its signal; a plain session's fallback is a FAIL with the reason; a vendor session's is the NOTE above.

**Chrome, both sessions.** Not the display, and not this stream's code: a browser that dies ~1.5 s in, in *every* one
of its processes, at the same instruction. What was measured, over SSH, with no display and no GPU:

- `--headless=new --disable-gpu` reproduces it (exit 133), so no X, no EGL, no Mesa, no VA-API is involved;
- `env -i`, a fresh `HOME`, the binary started directly, `--no-zygote`, `--disable-features=VaapiVideoDecoder`: the
  same death every time (exit 133 = SIGTRAP);
- a `LD_PRELOAD` SIGTRAP handler (`~/cbt/r30/trapcatch.c`) shows browser, zygote and renderer all trapping at
  `/opt/google/chrome/chrome+0x6025000`, `si_code=1` (a `brk #0`), with nothing printed first and no tombstone in
  `logcat` (the container's runtime is the tracer, so `debuggerd` never sees it);
- that address disassembles to the `brk #0`/`hlt #0` block of the function that references
  `../../base/memory/platform_shared_memory_region_posix.cc`, `Writable and read-only inodes don't match; bailing`,
  `/proc/self/fd/` and the `/dev/shm` permissions hint - i.e. Chromium's shared-memory setup, in the branch that
  compares the writable and the read-only descriptor of a region;
- the operations Chrome needs all answer correctly in this guest when asked directly: `memfd_create` with
  `MFD_ALLOW_SEALING`, `F_ADD_SEALS` (`0xb` back), `SCM_RIGHTS` passing (same inode, seals kept), reopening
  `/proc/self/fd/N` (`O_RDONLY`, same inode) and a read-only `mmap` of that fd. So the syscalls are there and the
  emulation answers them - what fails is one step Chrome takes on top of them, and that belongs to the runtime
  (Burrow/proot), not to the GPU stack: it is the same class as round 29's "a memfd cannot be reopened here", which the
  runtime's pin fixed for Firefox.

It started today between 11:15 (Chrome worked: `VIDEO total 893 dropped 6`, four streams in hardware) and 19:59, with
the same Chrome binary (`/opt/google/chrome/chrome` is from 1 December) and the one Mesa landing at 18:52 - so what to
bisect is the session's runtime and the packages installed around it, not the driver. `phone-check d)` now reports the
death as the death (signal, page messages, the log's own last lines) and does not add "the page did not run" on top of
it: the page never had a browser.

In the desktop's own terminal, once per session (vendor: Settings -> Linux -> Vulkan driver "高通原厂"; plain:
"Turnip"):

```
sh ~/cbt/r30/desktop.sh
# display-check i) on a plain session: PASS "VLC decoded in hardware: Using vaapi for hardware decoding", and
#   "tva: derived image copy 1920x1080" above it.  On a vendor session: NOTE with
#   "tva: vaDeriveImage: this session's GL imports AHardwareBuffers only ...".
# phone-check d) prints "Chrome died on its own: signal 5 ..." while the runtime bug is there; the page's lines can
#   only come back when it is fixed.
```

One thing that desktop run cannot see, and the next one should: on a plain session zink imports the derived image's
*second* plane from the same fd at `offsets[1]`, and `zink_resource_from_handle()` uses `whandle->offset` only when it
imports with a DRM format modifier (`setup_image_pnext`, `VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT`) - for an
`EGL_EXT_image_dma_buf_import` without modifiers the offset is dropped, so VLC's chroma plane would be sampled from
byte 0 of the image. VLC's probe creates both EGLImages and the picture is what would show it, so the check says
"hardware" and the screen says whether it is right; the fix, if it is wrong, is a zink patch that imports a linear
dma-buf at a plane offset, and it needs a phone run to verify.

## Round 33: the driver's behaviour is its default (Mesa xdesk9)

Beta.26's display-check h) failed in both sessions with nothing after the colon, while the same call over SSH answered
`VAAPI_SUPPORTED TRUE`. Two separate facts, and the second was the interesting one:

- **The check could not pass.** `vaapitest` answers in key/value pairs on separate lines (`VAAPI_SUPPORTED` then
  `TRUE`), and h) grepped `VAAPI_SUPPORTED=TRUE`. The value was always on the next line, so a working test read as a
  FAIL - the same mistake round 30 fixed for `DRM_RENDERDEVICE` in the same block. h) now parses the pairs (one
  function, `gfxtest_pairs`, for both probes), prints the codec mask, and on failure prints gfxtest's own log - which
  `vaapitest` writes through `log()`, output that only appears with `MOZ_GFX_DEBUG=1`, so the reason (`vaInitialize
  failed N`, the driver's error) is part of the FAIL now.
- **Why SSH and the desktop differed was the environment, and it should not have.** Every switch `xdesk-session`
  exported for the driver was a property of this device: the bridge is the decoder libva's driver has here, the GPU is
  KGSL, the X server answers DRI3, the VPP has to wait for the producer's fence, a spaced NV12 surface is one dma-buf,
  and Chrome's AV1 OBUs are what the daemon decodes. `va-bridge-defaults.patch` makes each one the driver's default and
  deletes the lookups (`tva_bridge_active()` and the KGSL/EGL/GLX decisions now ask the device, `access("/dev/kgsl-3d0")`,
  not the environment). Measured on the phone, xdesk9's libgallium unpacked in `~/cbt/r33/m`, with `LIBVA_DRIVERS_PATH`
  as the only variable - no `LIBVA_DRIVER_NAME`, no `TERMUX_VA_*`:

```
env -u LIBVA_DRIVER_NAME -u TERMUX_VA_BRIDGE -u TERMUX_VA_GPU_BACKEND \
    LIBVA_DRIVERS_PATH=$HOME/cbt/r33/m/usr/lib/aarch64-linux-gnu/dri \
    /usr/lib/firefox/gfxtest vaapi -d /dev/dri/renderD128      # VAAPI_SUPPORTED TRUE, codecs 14128
# the installed xdesk8 driver, the same way: no answer at all (vaInitialize failed 2)
# vainfo --display drm --device /dev/dri/renderD128: "Trying to open .../kgsl_drv_video.so", va_openDriver() returns 0
# eglinfo -B -p surfaceless on the same libgallium: Adreno (TM) 830v1 without an override, zink/Turnip with
#   MESA_LOADER_DRIVER_OVERRIDE=zink - what the desktop gets either way
```

`xdesk-session` still exports two things, and only two: `LIBVA_DRIVER_NAME=termuxva` (libva takes its driver's name from
its display, and an X display has none to give - the X11 path is what mpv, VLC and GStreamer use) and
`MOZ_SHM_NO_SEALS` for Firefox. `MOZ_DRM_DEVICE=/dev/kgsl-3d0` is gone from the session and from xdesk-core's
`/etc/environment`: glxtest records the render node from the EGL device (`/dev/dri/renderD128`, in beta.26's own log,
with the override set), and that is the device Firefox's `DMABufDevice` and decoder should use - the override could only
name the same node a second way.

An empty `LIBVA_DRIVER_NAME=` reports nothing at all, and it is libva's, not the driver's: the variable is not the
driver's *name* to libva unless it is set, an empty one makes it `dlopen("_drv_video.so")`, and `vaInitialize` answers
`-1` before any Mesa code runs. `vaapitest` logs that line only with `MOZ_GFX_DEBUG=1`, which is why it looked like a
crash; h) now prints it either way.

## Round 44: mpv froze on a portrait clip (Mesa xdesk10)

The report (beta.32, Turnip session): a clip that VLC plays makes mpv hang - the window stays and cannot be closed,
SIGTERM is ignored, `kill -9` is needed. The clip is `h264 720x1280 60 fps` (portrait); the 1920x1080 test clip plays.
`/etc/mpv/mpv.conf` carries `hwdec=vaapi`, and the log reaches `VO: [gpu] 720x1280 vaapi[nv12]` / `Using FBO format
rgba16f` and stops there.

### What the two logs say

mpv's log is all init: the decoder is set up, the VO is reconfigured once, no frame is ever drawn. The *decoder
daemon's* own log (`/mnt/phone/Android/data/io.github.n2ray.xdesx/files/logs/video.log`) says what the client did:

```
[13] client connected
[13] SHM handed over: 8 slots x 3686400 bytes
[13] handshake ok: decoder video/avc 720x1280 transport=SHM
... three minutes later, when the process was killed ...
[13] output format 720x1280 stride=720 slice=1280 color=0x15 layout=NV12 crop=(0,0)-(719,1279)
[13] failed to send format descriptor
[13] session end: 0 units in, 0 frames out
```

**0 units in**: not one access unit ever reached the decoder. The daemon was idle, with nothing to answer. The socket,
the SHM pool, the 1280-high surfaces and the frame rate are innocent - no byte of the stream got that far. The same
clip decoded in other sessions minutes earlier (`[8] session end: 1046 units in, 1042 frames out`), so the clip is
not what changed either.

### What the bridge did with the pictures

`tva_codec_end_frame()` (lfdevs' code, the base of this series) does not submit the first access units of an H.264
stream whose SPS advertises **5 or more DPB references**: it queues them in `h264_bootstrap[]` (up to 8) and waits for
a slice whose effective L0 list shows the full DPB, so that the PPS it synthesizes as MediaCodec's CSD carries the
right reference default. This clip's SPS says `max_num_ref_frames=8` (`maxrefs=8` in the bridge's own trace), so every
picture went into that queue and nothing was sent.

The client is handed frame N by ffmpeg as soon as `end_frame` returns, and mpv maps it: `av_hwframe_map(READ)` for the
dmabuf interop calls `vaSyncSurface()` first, which is the frontend's `fence_wait(..., VA_TIMEOUT_INFINITE)`. mpv does
not feed access unit N+1 until it has map(N), so the access units that would flush the bootstrap are the ones the
client cannot send. A deadlock - and the fence of a queued unit is in no pending entry, so the wait had no bound and
not even a failed `vaSyncSurface` to fall back from. That is the frozen window, and why only `kill -9` ended it.

Nothing of this is about the clip's shape, size or rate: it is the SPS's reference count, and a client that syncs what
it is given before it gives more.

### The fix: no picture is withheld, and no wait is unbounded

- **No access unit is held.** `end_frame` submits the picture it was given, and the PPS default is decided from *that*
  picture: `tva_h264_observe_defaults()` already parses the first slice's RBSP and takes the exact default from a slice
  that does not carry the override flag (and the effective list size as the best guess when it does). The CSD is
  rebuilt per picture and re-sent when it changes, which the code already did, so a corrected default reaches the
  decoder *before* the access unit that needs it. For this clip the CSD is byte-identical to what the hold produced
  (`defaults=2/0`), sent with picture 1 instead of picture 6.
- **A picture the session cannot produce fails.** `fence_wait` gives up when no frame at all has arrived since the
  wait began - after the idle interval the terminal drain already uses (`DMD_REORDER_DRAIN_IDLE_MS`, 5 s; twice that
  when a drain was attempted) - and answers `VA_STATUS_ERROR_OPERATION_FAILED`. ffmpeg's map then returns an error and
  mpv drops the hwdec path and plays with software: a decoder that cannot decode a stream is a fallback, not a freeze.
  The same bound covers HEVC's bootstrap hold and AV1's terminal cases, which had the same unbounded wait.

`h264_bootstrap[]`, its queue and flush functions, its fences and `TVA_H264_BOOTSTRAP_MAX_UNITS` are gone. No switch,
no new default (`va-bridge-never-withhold.patch`).

### Verified without a display, and without the daemon

`va-decode-probe.c` is the same ffmpeg VA-API path mpv takes (libavcodec -> vaBeginPicture/vaRenderPicture/
vaEndPicture/vaSyncSurface) with no X; `DEC_SYNC=1` gives it mpv's shape (sync every frame before feeding the next).
`va-stub-daemon.py` speaks the daemon's handshake and then never answers - the state the owner's mpv was in.
`va-client-check.sh` is the check:

```
# on the phone, in ~/cbt/r44 (inc/: libavcodec's headers from the same distribution, e.g. libavcodec-dev)
gcc -O1 -g -o va-decode-probe va-decode-probe.c -I inc -l:libavformat.so.62 -l:libavcodec.so.62 -l:libavutil.so.60 -lva
sh va-client-check.sh                                    # the installed driver
M=~/cbt/r44/m/usr/lib/aarch64-linux-gnu; LD_LIBRARY_PATH=$M LIBGL_DRIVERS_PATH=$M/dri LIBVA_DRIVERS_PATH=$M/dri \
    sh va-client-check.sh                                # a tarball unpacked there instead
```

| build | a) units reaching the daemon, mpv's shape | b) the wait for a picture that never comes | c) plain decoding |
|---|---|---|---|
| xdesk9 (beta.32, installed) | 0 - held back | never returned (killed at 40 s) | 4 frames, **0 units** for them (all held) |
| xdesk10 (this build) | 7 | `vaSyncSurface -> 38` (OPERATION_FAILED) at ~5 s | 4 frames, 8 units |

(26 s for the three-frame sync shape: one 5 s bound per picture; mpv needs only the first.)

### What to rebuild, in order

1. **The one Mesa (xdesk10)** - `sh linux/hwvideo/build-mesa.sh out`: 21 patches on `b84f02a451`, 91 entries
   (`check-mesa-filelist.sh`), the same 24 packages (`packages.txt`). The tarball built for this round is
   `sha256 e250d414792d9efe81be6a3991ab6dcf5d3af66c41b1e7cc7826168718919895`.
2. **xdesk-gpu's Mesa pin** - `MESA_ID`/`MESA_URL`/`MESA_SHA` in `linux/packages/xdesk-core/usr/lib/xdesk/xdesk-gpu`,
   after the release is published. The tarball's name changed (`-xdesk10`), so the pin has to; this tree does not bump
   xdesk-core itself, and `xdesk-gpu` refuses a hash that does not match.
3. **The APK - nothing.** The bridge is the system Mesa in both kinds of session.

### On the phone, in the desktop

```
sh ~/cbt/r44/desk.sh                        # the portrait clip and the 1080p control, mpv with hwdec, PASS/FAIL
MESA=~/cbt/r44/m sh ~/cbt/r44/desk.sh       # the same on the tarball above, before it is installed
```

What it must say: `PASS portrait` - hardware decoding, and the daemon's `session end: N units in, M frames out` with
N > 0 - and `PASS control1080p`. That the picture is the right picture is the one thing no headless run can show: the
CSD this clip is given is byte-identical to the one the hold produced, which is what the desktop run is for.

## Round 49: Firefox's AV1 stream (Mesa xdesk11)

Firefox played YouTube's AV1 in software although its RDD process had the VA-API driver loaded: the decoder daemon
logged one session for `video/av01`, `session end: 0 units in, 0 frames out`.  The driver ended that session at the
first picture, so Firefox fell back to software before a single frame existed.

**Two shapes of AV1 slice data.**  Chrome hands the driver the frame's own OBUs as `VASliceDataBuffer` (a whole packet
can back several VA pictures).  libavcodec's AV1 VA-API path - Firefox's and mpv's - hands only a *tile group's payload*:
`av1dec.c` calls the hwaccel with `raw_tile_group->tile_data.data`, so the buffer starts at tile bytes, with no OBU
header and no frame header in it.  `tva_av1_copy_frame()` read that buffer as OBUs, found none, and `XDESK_AV1_PACKET`
(the default since `va-bridge-defaults`) had made that fatal: `tva_mark_broken()`, `vaEndPicture` failed, Firefox tore the
decoder down.  Every libavcodec client was in that state, not just Firefox.

**A rebuilt frame has to be the stream a decoder expects.**  With the rebuild path re-enabled, three more faults showed
up, each one enough to make a decoder reject the frame:

| fault | what it did | why it was invisible before |
|---|---|---|
| a stray `0x00` byte before the tile data | inserted for every 1080p shown inter frame (`dmd_av1_pixel_1080`), so the tile group started one byte late | only the rebuilt path was affected, and Chrome had stopped using it |
| `skip_mode_present` written from "two slots are populated" | the bit is a syntax element only when the decoder's own `skipModeAllowed` is one; a wrong guess shifts every field after it | 1080p was special-cased to always write it, which happens to be right for one test stream |
| 10-bit AV1 accepted | `bit_depth_idx` 1 through an NV12 surface | no 10-bit sample had been tried |

`skipModeAllowed` depends on the order hints of the eight reference slots, which VA-API does not carry - but the bridge
sees every picture's order hint and refresh mask, so it now keeps that table (`av1_ref_hint[]` in `tva_codec`) and
computes the rule exactly as the decoder does (`dmd_av1_relative_hint()`).  A picture that is not 8-bit is refused
before the decoder is given it; a 10-bit *surface* request is already refused at `vaCreateSurfaces`.

Measured with the units the driver submits (`unit-dump.py` records them, then libdav1d decodes the concatenation) on
SVT-AV1 clips at 360p, 720p and 1080p:

| build | units | frames libdav1d accepted | frames bit-identical to the source |
|---|---|---|---|
| xdesk9 (installed) and xdesk10 as committed | 0 | - | - |
| + rebuild the tile payload instead of refusing it | 21 | 8, 6 rejected | 8 |
| + no stray byte before the tile data | 45 | 31, 0 rejected | 31 |
| xdesk11 (+ `skip_mode_present` from the tracked hints) | 33 at each size | 22, 0 rejected | 22 |

`va-client-check.sh` with an AV1 clip says the same thing without libdav1d: 0 units on the installed driver, 10 with
this one.  VP9 and H.264 are unchanged (`video/x-vnd.on2.vp9` and `video/avc` sessions still submit units).

### What to rebuild, in order

1. **The one Mesa (xdesk11)** - `sh linux/hwvideo/build-mesa.sh out`: 22 patches on `b84f02a451`, 91 entries
   (`check-mesa-filelist.sh`), the same packages as xdesk10.  The tarball built for this round is
   `sha256 6017d1c6b78f41524c162660a8f773fae963e92aa2c18fa7ca3e4c03c4df2f6b`.
2. **xdesk-gpu's Mesa pin** - `MESA_ID`/`MESA_URL`/`MESA_SHA` after the release is published, as in round 44; this tree
   does not bump xdesk-core itself.
3. **The APK - nothing.**

### On the phone, in the desktop

```
sh /home/xdesk/cbt/r49/desk.sh              # AV1, VP9, H.264 in Firefox: PASS per clip, from the daemon's own log
MESA=/home/xdesk/cbt/r49/m11 sh /home/xdesk/cbt/r49/desk.sh   # the xdesk11 tarball, before it is installed
```

It must print `PASS av1`: a `video/av01` session ending with units in, frames out.  A software fallback leaves no
session at all, which is what the failure looked like.


## Round 54: YouTube's AV1 in Firefox - what the rebuild got wrong (Mesa xdesk12)

Firefox still did not play YouTube's AV1.  Chrome does, and the difference is the shape of the slice data, not the
stream: Chrome hands the frame's own OBUs, libavcodec's AV1 VA-API path hands a tile group's payload, so the bridge
rebuilds the frame header.  xdesk11's rebuild decoded the lab clips (SVT-AV1 360p/720p/1080p) and nothing else.

The decoder daemon's log showed the shape of the failure: one `video/av01` session per attempt, a first access unit
15-19 s after it starts, `Render:0 Drop:1`, then the next session.  Reproduced headless (a real YouTube AV1 stream from
`yt-dlp -f 398`, 1280x720 60 fps, through `av1-units.sh`): the units the bridge built decoded **one frame of 22**, the
rest "Invalid argument".  Two faults, each one enough on its own:

| fault | what the decoder saw | why the lab clips passed |
|---|---|---|
| the rebuilt sequence header carried `enable_restoration=0` | every inter frame's `lr_params` missing, while its tile data was encoded with Wiener/SGRPROJ: the decoder read each frame one field short | the SVT-AV1 clips restore nothing, so omitting the section was the same stream |
| a rebuilt hidden picture was presented by a synthetic `show_existing_frame` | a picture whose `showable_frame` is 0 may not be shown: dav1d answered that unit with "Error parsing OBU data", MediaCodec dropped the picture | the SVT clips' frames are all shown, so nothing was synthesised |

`enable_restoration` is a *sequence* capability that VA-API does not carry (it carries the per-frame `lr_type`
values): the bridge inferred it per picture and wrote it into the sequence header of the frame that opened the
sequence.  YouTube's key frame restores nothing and its inter frames do; the flag therefore has to be advertised for
the sequence and the frame's own `lr_type` has to say what that frame uses.  A stream that uses neither writes zeroes
and decodes exactly as before.

The synthetic show_existing existed because MediaCodec produces an output buffer only for a picture the stream shows,
and the encoder's own show_existing_frame pictures never reach the bridge through libavcodec.  Presenting the picture
itself as shown does that without a second unit: `showable_frame` leaves the header, the tile data and the reference
slots the picture refreshes stay as the encoder wrote them.  Frames are then byte-identical to the source's (checked
with `bit-diff`), except for that one bit.

Measured with the units the bridge submits, decoded by dav1d on the host (`av1-units.sh` + `av1-units-decode.sh`):

| stream | xdesk11 | xdesk12 |
|---|---|---|
| SVT-AV1 1080p / 360p (30 pictures) | 30 of 30 decode | 30 of 30 decode, unchanged |
| YouTube av01 1280x720 60 fps | 1 of 22 frames | 7 of 8, then the 8th is refused |
| YouTube av01 854x480 30 fps | 1 of 46 frames | 1 of 32 |

### What is still wrong: `refresh_frame_flags`

`VADecPictureParameterBufferAV1` has no `refresh_frame_flags`, so the bridge infers it: the slots a picture refreshed
are the ones that hold its surface in the *next* picture's reference map.  On YouTube's stream that inference is wrong
for about one picture in six - frame 8 refreshes slot 7 in the encoder's stream and the inference answers "none" - and
a picture that refreshes the wrong slot leaves the decoder's reference state different from the encoder's: the next
frame that loads CDFs from that slot (`primary_ref_frame`) decodes against the wrong entropy context and is rejected.
The clip's first eight pictures decode; from then on about one in four is refused.

That is the whole of the remaining gap, and it is a bridge-side one: the client does give the frontend the full
reference map (`av1->ref_frame_map[8]`, which `picture_av1.c` maps into `desc.av1.ref[8]`), so the delta between two
consecutive maps is the exact answer - the inference already implements that rule and the plumbing that feeds it is
what needs the work.

### What to rebuild, in order

1. **The one Mesa (xdesk12)** - `sh linux/hwvideo/build-mesa.sh out`: 23 patches on `b84f02a451`, 91 entries
   (`check-mesa-filelist.sh`), the same packages as xdesk11.  The tarball built for this round is
   `sha256 9f993a4fa2b043e23d14b2c37f22bc988a9cfd07b83fbfd015dffca4d617d3c8`.
2. **xdesk-gpu's Mesa pin** - `MESA_ID`/`MESA_URL`/`MESA_SHA` after the release is published; this tree does not bump
   xdesk-core itself.
3. **The APK - nothing.**

### Reproducing it

```
# on the phone, over SSH: the units the bridge builds for a clip (any driver tarball, before an install)
sh /home/xdesk/cbt/r54/av1-units.sh ~/cbt/r54/yt398.mp4 yt398 ~/cbt/r54/m12

# on the host: decode them and say how far they hold up
sh linux/hwvideo/av1-units-decode.sh yt398.mp4 yt398
```

The clip is fetched on the host with `yt-dlp -f 398 --download-sections '*0-25'` (1280x720) or `-f 397`
(854x480) from any public video; the bridge sees the same bitstream the browser does.

## Round 58: the masks and the transforms - YouTube's AV1 decodes (Mesa xdesk13)

Round 54 left one gap: `refresh_frame_flags` is not in the VA descriptor, the mask was inferred from the *next*
picture's reference map, and the picture that closes a temporal unit - the shown one, the one the client displays -
was flushed before that map existed, so it always went out with mask 0.  Every picture after it then loaded its
entropy context from a slot holding a different frame and was refused.  Behind that sat a second fault with the same
shape: what a rebuilt frame header must carry that VA-API does not hand over.

| what the rebuild wrote | what the decoder did |
|---|---|
| the shown picture's `refresh_frame_flags` as 0 | the slot the encoder wrote never got the picture, so the next frame that loads CDFs from it decoded against another frame and was rejected |
| `global_motion_params()` as the identity for every reference | a GLOBALMV block of a *translation* reference keeps its subpel-filter bits in the tile data, and one of a *warped* transform skips the motion mode: the identity makes the decoder read every tile after that block one field off |

Measured on the units the bridge submits (`av1-units.sh` + `av1-units-decode.sh`, decoded with dav1d on the host):

| stream | xdesk11 | xdesk12 | xdesk13 |
|---|---|---|---|
| YouTube av01 1280x720 60 fps | 1 of 22 frames | 7 of 8, then refused | **32 of 32, no error**, 16 of 16 shown pictures byte-identical |
| YouTube av01 854x480 30 fps | 1 of 46 frames | 1 of 32 | **32 of 32, no error**, 17 of 18 shown pictures byte-identical |
| SVT-AV1 1080p / 360p | 30 of 30 | 30 of 30 | **29 of 29, no error** |

`refresh_frame_flags` is the delta of two consecutive reference maps: the decoder is given the map as it stands
*before* the picture it describes, so the slots that differ in the next picture's map are exactly the ones this one
refreshed.  Only the closing picture of a temporal unit is a problem - its map is in the next packet - so it stays
pending for one descriptor and the boundary flush sends it: one packet of latency, which is the least an exact mask
can cost, and the client is never asked to wait for a picture the daemon has not been given.  A picture is one
submitted unit again (the synthetic `show_existing_frame` unit is gone since xdesk12), so its pending entry is named
when it is reserved rather than at the flush, and a client that waits for the shown picture before it sends the next
descriptor is answered by the drain instead of by a sequence number nothing owns.

`global_motion_params()` (5.9.24) is written from the descriptor's `wm[]`: one transform per reference, each
parameter coded against the same parameter of the frame the picture loads its entropy context from, through the
recentering and `primitive_subexpfin()` the syntax uses.  The bridge therefore tracks the transform each reference
slot holds, as it already tracked order hints, and a picture whose transform does not fit the coding grid is refused
in `tva_av1_to_va_picture()` - the client's own `vaEndPicture` fails on that picture.

The rebuild now reproduces the stream rather than approximating it: for every picture the encoder shows, the rebuilt
`OBU_FRAME` is byte-identical to the encoder's - header, transforms, restoration parameters and tiles.  The one
854x480 picture that differs is the key frame and one bit, `force_integer_mv`, where the client's descriptor says 1
and the stream says 0; the bridge writes the client's value, and nothing else in that header differs.

A stream the rebuild cannot express still costs one frame.  The 10-bit lab clip is turned away on its first picture -
`AV1 picture refused: profile=0 depth=1`, 2.2 ms after the client's first packet, no access unit submitted - which is
the path an inexpressible transform takes too.

Streams that use neither restoration nor warped motion carry a few zero bits per frame that the encoder does not
write, because the rebuilt sequence header advertises both capabilities (round 54: YouTube's key frame restores
nothing while its inter frames do).  The lab clips' headers are one byte longer than the encoder's for that reason;
their pictures are bit-identical.

### What to rebuild, in order

1. **The one Mesa (xdesk13)** - `sh linux/hwvideo/build-mesa.sh out`: 24 patches on `b84f02a451`, 91 entries
   (`check-mesa-filelist.sh`), the same packages as xdesk12 (`check-mesa-depends.sh`: 24 of 24).  The tarball built
   for this round is `sha256 454c650a6b34f27f5cb6496dfef29a268bb6cf3470c20091495a55c81198b338`.
2. **xdesk-gpu's Mesa pin** - `MESA_ID`/`MESA_URL`/`MESA_SHA` after the release is published; this tree does not bump
   xdesk-core itself.
3. **The APK - nothing.**

### Reproducing it

```
# on the phone, over SSH: the units the bridge builds for a clip, from an unpacked tarball
sh /home/xdesk/cbt/r58/av1-units.sh ~/cbt/r54/yt398.mp4 yt398 ~/cbt/r58/m13rel

# on the host: decode them and check them against the clip
sh linux/hwvideo/av1-units-decode.sh yt398.mp4 yt398
```

`av1-units-decode.sh` fails when the decoder refuses a frame and notes the pictures the clip never displays (the
rebuild submits a hidden reference as a shown picture, so those have no output to compare with).  A stream whose
pictures decode but are wrong is caught by the byte comparison above, which is a measurement, not a check.

## Round 64: the picture that closes a temporal unit (Mesa xdesk14)

xdesk13 rebuilt YouTube's AV1 exactly and Firefox still showed one picture every five seconds (`Qin:1` per drain
interval in the daemon's stats).  The reason was a scheduling choice, not a header field: a picture's
`refresh_frame_flags` is only visible in the *next* descriptor's reference map, so the picture that closes a temporal
unit - the one the encoder shows, the one the client displays - was held until that descriptor arrived.  It never
arrived: a client that waits for the picture before it sends the next packet (Firefox syncs and exports the VA
surface; mpv's `hwdec=vaapi` maps it) waits on a fence for a picture the daemon had not been given yet, so the frame
only appeared when the drain interval expired - five seconds, one picture.

Measured with a daemon that answers every access unit at once (`va-stub-frames.py`, new) and the probe in that
client's shape (`DEC_SYNC`+`DEC_EXPORT`: sync and export each picture before the next packet):

| stream | xdesk13 | xdesk14 |
|---|---|---|
| YouTube 1280x720 60 fps (yt398) | **0.30 fps** - 6 pictures in 20.1 s, one per drain interval | **1370 fps** - 600 pictures in 438 ms |
| YouTube 854x480 30 fps (yt480) | **0.35 fps** - 33 pictures in 95.2 s, the probe's own timeout | **1876 fps** - 600 pictures in 320 ms |

Those numbers are the bridge's ceiling, not the decoder's: the fixture answers instantly, so what they say is that the
bridge no longer limits a client that waits - 20x the stream's own rate instead of 1/200th of it.  The half only the
desktop can answer is the real decoder's throughput under the extra submission (below); `fps.sh` is the check.

The picture now goes out the moment its own descriptor arrives, without the refresh - what the client waits for is the
pixels, not the slots - and the refresh is applied by submitting the same picture once more, *hidden*, as soon as the
next map names it.  A hidden submission produces no output buffer, so the client's frame count is unchanged; what it
spends is one extra picture decode per temporal unit that closes with a refreshing shown picture (yt398: 47 units for
32 pictures, yt480: 48 for 32).  Streams whose shown pictures refresh nothing - both SVT-AV1 lab clips - see no extra
submission at all.

### Why the mask is not simply known

`refresh_frame_flags` is not in VA-API's AV1 descriptor: `VADecPictureParameterBufferAV1` (VA-API 2.23 and libva
master) carries `primary_ref_frame` and `order_hint` and no refresh mask, and the descriptor's `ref_frame_map[]` is
the slot state *before* its own picture.  It is not a function of the frame header either, so the next map is the only
source: over 400 pictures of yt398, aom's first-free-slot rule predicts the encoder's slot for 269 of them, and
"oldest/youngest slot" for 20 and 57.  A wrong guess writes the picture into a slot a later picture still reads, which
is corruption rather than a slow frame - so the picture carries no refresh first and the refresh is applied exactly,
one descriptor later.

`global_motion_params()` and the rest of the header are unchanged from xdesk13; the transform each slot holds, the
order hints and the sequence header are tracked exactly as before.

### What the units look like now

`av1-units-refresh.py` (new) walks the captured units against the stream they came from, picture by picture: every
unit carries the encoder's own fields, a shown inter picture is followed by a hidden submission carrying exactly the
encoder's `refresh_frame_flags`, and every other picture is submitted with its mask directly.  It reports the two
field differences that are the client's own values rather than failing on them (the 854x480 key frame's
`force_integer_mv` and the 1080p clip's `allow_warped_motion`, both from round 58).

| stream | units | pictures | refreshes after the frame | check |
|---|---|---|---|---|
| yt398 1280x720 60 fps | 47 | 32 | 15 | PASS |
| yt480 854x480 30 fps | 48 | 32 | 16 | PASS |
| SVT-AV1 1080p | 30 | 30 | 0 | PASS |
| SVT-AV1 360p | 30 | 30 | 0 | PASS |

`av1-units-decode.sh` still passes on all four (32/32/30/30 frames decoded, no decoder error, every frame a picture of
the clip; the hidden references the rebuild submits shown are reported as notes).

The boundary bookkeeping went away with the fix: a temporal unit's group now only ever holds hidden reference pictures,
because a shown picture is sent as the unit's last picture instead of waiting in it (`have_show_frame`,
`hidden_since_show_frame` and the boundary flush are gone).

### What to rebuild, in order

1. **The one Mesa (xdesk14)** - `sh linux/hwvideo/build-mesa.sh out`: 25 patches on `b84f02a451`, 91 entries
   (`check-mesa-filelist.sh`), the same packages as xdesk13 (`check-mesa-depends.sh`: 24 of 24).  The tarball built
   for this round is `sha256 fc9f686a0ad4109a9b09b38ea70bc2cbf998593df6e34e35bec5e4fa3f66e084`.
2. **xdesk-gpu's Mesa pin** - after the release is published; this tree does not bump xdesk-core itself.
3. **The APK - nothing.**

### Reproducing it

```
# on the phone, over SSH, with an unpacked tarball: the rate a client that waits for every picture gets
sh linux/hwvideo/fps.sh /path/to/xdesk14 ~/cbt/r54/yt398.mp4 ~/cbt/r54/yt480.mp4

# the units the bridge builds, and the refreshes they carry
sh linux/hwvideo/av1-units.sh ~/cbt/r54/yt398.mp4 yt398 40 /path/to/xdesk14
python3 linux/hwvideo/av1-units-refresh.py yt398.ivf out-yt398     # on the host
sh linux/hwvideo/av1-units-decode.sh yt398.mp4 yt398
```

`fps.sh` prints PASS/FAIL per clip against the stream's own rate and exits non-zero on FAIL; the probe's last line is
the measurement.  The clip's IVF for `av1-units-refresh.py` is `ffmpeg -c copy -f ivf yt398.mp4 yt398.ivf`.

The real decoder's half (the desktop session's own daemon socket is inside the app's sandbox and not reachable over
SSH):

```
sh /home/xdesk/cbt/r49/desk.sh     # Firefox on the local clips; read the daemon's stats and render counters
```

## Round 68: the client that writes its own OBUs (Mesa xdesk15)

xdesk14 fixed Firefox's AV1 and broke Chrome's.  The daemon log showed what Chrome's decoder did with it: the
`c2.qti.av1.decoder` session was created, fed eleven or twelve pictures, and released, and the renderer went back to
software (about a quarter of a core).  Twelve is Chrome's own pipeline depth, so the decoder was not erroring - it was
waiting for pictures that never arrived.

Both clients are VA-API AV1 clients and they hand the driver different bytes.  libavcodec - Firefox, mpv - gives a tile
group's payload alone, with no OBU header and no frame header, so the bridge rebuilds the picture from the descriptor.
Chrome gives the *whole packet* as its slice buffer, one VA picture per frame header, hidden reference pictures
included, and the bridge forwards the OBU_FRAME its slice offsets point into (`tva_av1_copy_frame`).  The picture
Chrome got was right.  What the bridge invented around it was not: for every hidden picture that came with the
client's own OBUs it appended a `show_existing_frame` OBU, so that the unit would produce an output buffer at all, and
it recorded that output one unit later (`unit_seq = next_unit + 1 + inline`).  The daemon numbers its frames by the
input unit they came from, so from the first hidden picture on nothing matched: the frame arrived for a unit whose
pending entry had already been moved to the next one, `tva_pend_find_locked()` answered "abandoned", and the surface
the client syncs never became ready.  On the rebuild path the same pictures are submitted *shown* instead, produce
their own output and are matched exactly - which is why only Chrome was broken, and why measuring one client shape is
not measuring the driver.

xdesk15 stops inventing.  A picture that carries the client's own OBUs is forwarded as it is, and a picture that
produces no output keeps no fence; `dmd_av1_build_show_existing()`, `DMD_AV1_INLINE_SHOW`, `DMD_AV1_SYNTHETIC_SHOW`
and the "abandoned on seek" fallback go away with it.  The rebuilt path is unchanged: a rebuilt hidden picture is
still submitted shown, and the shown picture of a rebuilt temporal unit still goes out at its own descriptor with its
refresh applied one descriptor later (round 64).

| client, against a daemon that answers every unit at once | xdesk14 | xdesk15 |
|---|---|---|
| Chrome's shape: yt480 854x480, 975 pictures, waiting for every shown one | 6 pictures, then one drain interval per picture; the run times out | **975 pictures in 308 ms**, worst gap between pictures 10.4 ms |
| libavcodec's shape: 300 frames, `DEC_SYNC`+`DEC_EXPORT` | 957 fps | 831 fps |

The second row is the fixture's ceiling, not the bridge's, and the difference between the two columns is noise: the
rebuild path is byte-for-byte the same bitstream as xdesk14 (`av1-units-refresh.py` on yt480: 32 pictures from 48
units, 16 refreshes after the frame, 0 problems - the same line round 64 printed).

### The Chrome shape is now part of the tools

The reason this regression went unnoticed is that every AV1 tool in this directory spoke libavcodec.  Four new files
speak Chrome:

- `av1-obu-plan.py CLIP.ivf DIR` - what a Chrome-shaped client submits, read out of the real stream: the frame headers
  via ffmpeg's `trace_headers`, the OBU layout and packet boundaries directly, one line per picture (`blob.bin` is the
  clip's packets back to back).
- `va-obu-client.c` - that client.  One VA picture per frame header, the whole packet as the slice buffer, one slice
  parameter per tile with its offset inside it, and the reference map indexed by reference *type* with an identity
  `ref_frame_idx[]`, which is what Chrome sends and what makes its descriptor unusable for inferring a refresh mask.
  `OBU_SYNC=1` waits for each shown picture before the next one, as a renderer that composites does.
- `av1-obu-units.py PLANDIR UNITSDIR` - the units that client's run produced, against its plan: one unit per picture,
  each a temporal delimiter and the picture's own OBU_FRAME byte for byte (a sequence header may precede it, on the
  picture that carries one).  A driver that appends, rebuilds or drops is a FAIL here.
- `av1-clients.sh DRIVER_DIR CLIP` - both shapes in one run: tile-group units against the stream, tile-group
  throughput, OBU units against the plan, and OBU pictures with a waiting client.  Against xdesk14 it fails two of the
  four; against xdesk15 all four pass:

```
PASS tile-units: every unit carries the encoder's own refreshes
PASS tile groups, waiting client: done: 60 frames in 44.9 ms = 1335.19 fps (stream 30.000 fps) PASS
PASS obu-units: every unit is the client's own OBU
PASS OBUs, waiting client: done: 60 of 60 pictures in 95.8 ms = 625.99 fps PASS, worst gap 6.7 ms
```

### What to rebuild, in order

1. **The one Mesa (xdesk15)** - `sh linux/hwvideo/build-mesa.sh out`: 26 patches on `b84f02a451`, 91 entries
   (`check-mesa-filelist.sh`), the same packages as xdesk14 (`check-mesa-depends.sh`: 24 of 24).  The tarball built
   for this round is `sha256 60c3f4996528992337e9b42e31901be780a4078f0771bac4dcba3fa2ad2b7b78`.
2. **xdesk-gpu's Mesa pin** - after the release is published; this tree does not bump xdesk-core itself.
3. **The APK - nothing.**

### Reproducing it

```
# both client shapes against one driver, on the phone or in a lab VM
sh linux/hwvideo/av1-clients.sh /path/to/xdesk15 ~/cbt/r54/yt480.ivf 60

# or one shape at a time
python3 linux/hwvideo/av1-obu-plan.py yt480.ivf /tmp/plan480
python3 unit-dump.py /tmp/s.sock /tmp/units 60 &
TERMUX_VA_SOCKET=/tmp/s.sock ./va-obu-client /tmp/plan480
python3 linux/hwvideo/av1-obu-units.py /tmp/plan480 /tmp/units
```

`va-decode-probe` and `va-obu-client` are built next to this file (`gcc -O1 -o va-obu-client va-obu-client.c -lva
-lva-drm`, and the probe's own line in its header).  On a machine with no GPU the bridge can run on llvmpipe
(`TERMUX_VA_GPU_BACKEND=sw`) against a `vkms`/`vgem` render node, which is how the numbers above were taken.

The real decoder's half, which is what the desktop session can answer:

```
sh /home/xdesk/cbt/r49/desk.sh     # Chrome and Firefox on YouTube: Qin per second, Drop, Render
```

## Round 75: the frames a stream shows through show_existing_frame (Mesa xdesk18)

Chrome's AV1 juddered on xdesk15, and the daemon's own numbers said why: `c2.qti.av1.decoder` counted `Qin:150`
per 5 s and `DQout:77` - thirty pictures in, fifteen out, for a 30 fps stream.  On xdesk11-13 the same counters read
150 and 150.  Round 68 had just stopped the bridge appending a `show_existing_frame` to a hidden picture, and that is
exactly what took the half away.

(The brief for this round named the build xdesk16.  stream/cefgl's "no Chromium-only drirc entry" landed as xdesk17
while this round's patch was in the tree, so the series that carries both is xdesk18 - `849b5f2a`, which says the same
thing.)

### What the half is

yt480 854x480 (31.6 s) is 949 temporal units and 975 pictures.  Four hundred and thirty-one of the 949 frames it
displays are not decoded when they are shown: the encoder sends the picture earlier as a hidden alt-ref and displays
it later with a `show_existing_frame` naming the slot it fills.  The other 518 are shown by decoding them.

Chrome never gives the driver a picture for a `show_existing_frame` (`media/gpu/av1_decoder.cc` duplicates
`ref_frames_[frame_to_show]` and submits nothing), and the duplicated frame is backed by **the surface the hidden
picture was decoded into**.  A driver that hands that surface over in its VA-API `current_frame` is therefore obliged
to put the decoded picture in it - which is why the rebuild path has submitted a hidden picture *shown* since round
58.  Round 68 stopped doing it for the client that writes its own OBUs, because the appended `show_existing_frame`
had also been recording the output on the wrong unit.  With it gone the vendor decoder answered nothing for a hidden
picture: `DQout` became the 518 that show by decoding (16.4 per second) while `Qin` stayed the 975 pictures (30.8 per
second), every such surface stayed empty, and the 431 frames that render it showed the previous picture.

### The fix

A hidden picture that carries the client's own OBUs now ends its unit with one OBU the bridge writes itself: a
`show_existing_frame` naming the slot the picture refreshes.  The decoder answers the unit with the picture it just
decoded, the daemon copies it into the client's surface, and the picture is where the client will look for it.

The slot is the whole difficulty, and it is in the picture's own header - nowhere else.  `refresh_frame_flags` is not
in VA-API's AV1 descriptor (round 64), and Chrome's `ref_frame_map[]` is indexed by reference *type*, not by the
decoder's eight slots (round 68).  So `av1_bitstream.c` gained a bit reader and two parses: the sequence header (the
choices that decide which fields a frame header codes - `order_hint_bits`, `force_screen_content_tools`,
`force_integer_mv`, frame ids, decoder-model times) and a frame header up to `refresh_frame_flags`.  Both run over the
OBU the client already gave, and the frame parse is cross-checked against the descriptor that parsed the same header
(`frame_type`, `show_frame`, `order_hint`): a header this driver reads wrongly is one it declines to act on, never one
that makes a frame name the wrong slot.

Both parses agree with ffmpeg's `trace_headers` on every picture of four streams - yt480 (975), yt398 (1549), the
SVT-AV1 1080p and 360p lab clips (120 each) - on `frame_type`, `show_frame`, `showable_frame`,
`refresh_frame_flags` and `order_hint`.

Three pictures get no frame of their own, each for a reason the format states rather than a choice: a picture the
stream shows is answered anyway; a hidden picture whose header does not mark it `showable_frame` may not be shown at
all; and a hidden key or intra-only picture refreshes every slot when shown, which a bare `show_existing_frame`
cannot say.  A stream whose sequence header codes frame ids or decoder-model times is left alone too, because such a
frame would have to carry values the bridge does not track.

Two things keep the unit arithmetic straight: one picture is one unit, and the pending entry that takes the output is
named with that unit's own sequence number when the picture is appended (round 68's `+1` is what broke it).  A hidden
picture the client wrote itself is also sent as soon as it arrives instead of waiting for the unit's shown picture -
nothing about it needs the next descriptor any more, and a client that waits for every picture it displays would
otherwise ask for it before that shown picture had been sent at all.

### The measurement, both shapes

`av1-obu-plan.py` now marks, per picture, whether the stream *displays* it - by decoding it or by a later
`show_existing_frame`.  `va-obu-client` reads each displayed picture's surface back (`vaGetImage`, which works where
`vaDeriveImage` has no dma-buf to derive, i.e. on the lab VM's llvmpipe).  `va-stub-shown.py` (new) is a daemon that
behaves like the vendor decoder: it answers a unit only when that unit shows a picture, and stamps each frame it sends
with the unit index it answered.  So a run says *which* picture reached *which* surface, and a picture whose output
was recorded one unit off shows up as its neighbour's number.

`av1-clients.sh` runs both client shapes and five checks; the fifth is new.  Against the xdesk18 tarball unpacked in
the lab VM (llvmpipe over `vgem`/`vkms`), yt480's whole 975-picture stream:

```
PASS tile-units: every unit carries the encoder's own refreshes
PASS tile groups, waiting client: done: 949 frames in 248.0 ms = 3827.32 fps (stream 30.000 fps) PASS
PASS obu-units: every unit is the client's own OBU, and every displayed picture asks for its output
PASS OBUs, waiting client: done: 975 of 975 pictures in 254.9 ms = 3824.78 fps PASS, worst gap 0.8 ms
PASS OBUs, every displayed picture: 949 of 949 displayed pictures (975 of 975 submitted) PASS
```

and against xdesk15, same clip, same tools:

| yt480, 975 pictures | xdesk15 | xdesk16 |
|---|---|---|
| `obu-units` | FAIL: 431 displayed pictures whose unit asks for no output | PASS |
| `OBUs, every displayed picture` | FAIL: 518 of 949 (the ones that show by decoding) | PASS: 949 of 949 |

518 + 431 = 949, which is the 75-and-150 in the daemon's stats.  yt398 (720p60) passes the same five checks.

`unit-dump.py` answers each unit it records when `UNIT_DUMP_ANSWER` is set, which the OBU check needs: a client whose
975 pictures are never answered waits out the bridge's surface-recycle interval on every surface it reuses.  The
rebuild path's check runs without it, because that path infers a picture's refresh from the surface identity in two
descriptors, and a fixture's answers change which surfaces the client recycles.

### What to rebuild, in order

1. **The one Mesa (xdesk18)** - `sh linux/hwvideo/build-mesa.sh out`: 26 patches on `b84f02a451` (it is xdesk17 plus
   this round's patch), 91 entries (`check-mesa-filelist.sh`), the same packages as xdesk15 (`check-mesa-depends.sh`:
   24 of 24).  The tarball built for this round is
   `sha256 433c6bf3de2f0cd5ee7d80bf784d61a21171b23eed0e01441d2b50ba0f52c89b`.
2. **xdesk-gpu's Mesa pin** - after the release is published; this tree does not bump xdesk-core itself.
3. **The APK - nothing.**

### Reproducing it

```
# both client shapes, all five checks, against one driver
sh linux/hwvideo/av1-clients.sh /path/to/xdesk16 ~/cbt/r54/yt480.ivf 975

# the outputs check alone: a daemon that answers only the units that show
python3 linux/hwvideo/av1-obu-plan.py yt480.ivf /tmp/plan480
python3 linux/hwvideo/va-stub-shown.py /tmp/s.sock &
TERMUX_VA_SOCKET=/tmp/s.sock OBU_SYNC=1 OBU_STAMP=1 ./va-obu-client /tmp/plan480
```

The real decoder's half, which is what the desktop session can answer:

```
sh /home/xdesk/cbt/r49/desk.sh     # Chrome on YouTube: Qin per second, DQout, Drop, Render
```

## Round 100: Firefox's video is green - an import that needed the process that made the buffer (Mesa xdesk21)

> Measured on the phone in round 102: the vendor ICD **refuses** a foreign dma-buf as opaque memory (`zink: fd 3 ...
> imported as opaque memory, linear` followed by `MESA: error: zink: couldn't allocate memory: heap=0 size=926900`, 595
> such lines in one Firefox run, and `eglCreateImageKHR` → `EGL_BAD_ALLOC`). `zink-import-opaque-fd.patch` is gone; what
> replaces it is described in [round 102](#round-102-the-frame-crosses-as-the-ahardwarebuffer-it-is-mesa-xdesk22) at the
> end of this file. Everything below is still the reason the question was asked.

The report, from the owner's screen: in a vendor session Chrome plays a YouTube AV1 video correctly and Firefox, beside
it, shows the video element as a solid green rectangle - the page, the ads and the sound are fine. Both browsers decode
in hardware (two `c2.qti.av1.decoder` sessions in `logcat`), and in a Turnip session the same Firefox plays the same
video with nothing dropped.

### What the green is

A video element is a YUV picture - Y and interleaved UV - which WebRender samples and converts to RGB. Zero in all three
components lands at about (0, 135, 0) through the BT.601 matrix: *green*. That is what a shader sees when the textures it
was given were never filled - not black, not the last picture - so the question is not whether a frame was decoded (the
daemon's log says it was) but whether the frame's planes ever became textures in the process that draws.

### Where the frame stops being a texture

Firefox is the one client here that does not decode and composite in the same process: its RDD process runs libavcodec
and the VA bridge, and the browser process runs WebRender. What crosses is the export descriptor (fds, fourccs, pitches,
offsets), and the compositor's `eglCreateImageKHR(EGL_LINUX_DMA_BUF_EXT)` is the call that has to turn it into a
texture. mpv and Chrome do both halves in one process - Chrome's VA-API and its GL are both its GPU process, mpv has one
process - which is why nobody else here sees this.

In a vendor session the surfaces are AHardwareBuffers (`va-bridge-ahb-nv12.patch`), and zink imports one through the fd
table in `src/util/xdesk_ahb.c` - a `static` table in libgallium, and therefore **per process**. The compositor's copy
of that table has never seen these fds (it never allocated them), the lookup misses, and then the code does exactly what
it did before the table existed: `get_export_flags()` answers false for an fd import on a screen without
`VK_EXT_external_memory_dma_buf`, `zink_resource_from_handle()` returns NULL, `eglCreateImageKHR()` answers
`EGL_BAD_MATCH`, and no texture is made.

That is the failing step, and it is none of the things it looked like from outside: not the modifier, not the plane
offset, not a missing YCbCr conversion, not the pitch. The import was refused because it was asked for in the wrong
process. The two sessions differ in exactly one thing here - whether zink can import a foreign fd at all.

### The fix: on that driver an fd is importable by itself

KGSL has no memory type but dma-bufs, so the vendor ICD's `VK_KHR_external_memory_fd` *is* its dma-buf path -
`vendor-ahb-probe`'s cases B, B1 and B2 pass on it (a `LINEAR` image exported `OPAQUE_FD` and imported again on a second
device, which is zink's own shape). `VK_EXT_external_memory_dma_buf` is the one thing missing, and what it would have
said is *how* the memory is laid out; a linear image says that too.

`zink-import-opaque-fd.patch` adds that second answer where the table misses on such a screen: a linear (or
unnamed-modifier) fd is created as a `VK_IMAGE_TILING_LINEAR` image with
`handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT`, its memory is imported `VK_IMPORT_MEMORY_FD_INFO_KHR` from
the same fd, and the resource is marked `opaque_fd` - the contents are the producer's, there is no foreign queue family,
nothing re-exports it, exactly as the AHardwareBuffer import is marked.

Two things are checked first, and both are a refusal with one line rather than a wrong picture:

| check | why | the line a run gets |
|---|---|---|
| the plane is at offset 0 in its object | an imported image begins at the memory's first byte, so a plane at an offset in a shared object (the one-dma-buf NV12 shape) cannot be expressed | `ZINK: R8G8_UNORM plane at offset 2073600 in its object: an opaque import is whole-object only` |
| `vkGetImageSubresourceLayout().rowPitch == whandle->stride` | the driver chooses a linear image's pitch, and a different one reads every row after the first from the middle of the one before | `ZINK: R8_UNORM 854x480 is at pitch 854 and this driver's linear image at 896: an opaque import cannot reconcile the two` |

Nothing else moves. The AHardwareBuffer import is still the first answer (exact geometry, no pitch question), so Chrome
and mpv take it and are untouched; a tiled fd that carries a real modifier is still refused; and a Turnip session never
reaches this code (it has dma-buf import, so the table is not even consulted). There is no fence handshake on this path,
exactly as on the AHardwareBuffer one: the vendor ICD has no dma-buf fences, and the bridge exports a frame that is
already complete.

What else can now import, and what watches it: any fd on that screen that is not one of the bridge's buffers used to be
refused, so a client that was refused and fell back may now be zero-copy - Chrome's DRI3 pixmap import is the one that
matters, and the two guards (offset, pitch) plus `phone-check.sh` d) are the regression test: Chrome's frame numbers and
its GPU process are unchanged or better, and never worse.

### The instruments

`ff-import-probe.c` is the measurement, and it is `phone-check.sh` case e):

```
gcc -O2 -o ~/cbt/ff-import-probe ff-import-probe.c -lva -lva-x11 -lX11 -ldl -lm
DISPLAY=:19 ./ff-import-probe          # both shapes
DISPLAY=:19 ./ff-import-probe cross    # Firefox's shape only
```

It fills an NV12 surface with a pattern (luma a ramp, chroma U=64 V=192), exports it the way a client does, and imports
it twice: in the process that made it (`self`, mpv's and Chrome's shape) and in a child that was forked *before* the VA
driver was opened and is handed the fds over a socket (`cross`, Firefox's shape - an empty table). Each plane is
rendered through a sampler into an RGBA8 framebuffer and read back, so the verdict is pixels and not a return code: the
ramp, all zeros (the green rectangle), or a ramp running backwards (another pitch). It also maps the exported fds and
prints what the *buffer* holds, which is the line that separates "the decoder wrote nothing" from "the import gave
zeros".

`frame-fds.c` is the other half: what a running process's dma-bufs hold, read out of `/proc/<pid>/fd` (read-only,
`PROT_READ`), which is where Firefox's frames are - in the RDD process.

### What is not the trick, and why not

- **A copy in the bridge, or in the client.** A copy is what the vendor session had before zero-copy existed; the fd is
  importable, so there is nothing to copy.
- **The AHB table carried across the process.** An `AHardwareBuffer` pointer belongs to the process that allocated it;
  what would have to cross is gralloc's metadata, and `AHardwareBuffer_createFromHandle` would then re-import the buffer
  in the consumer. That is more machinery for the same picture, and it would keep every client on the AHB route when the
  driver can take the fd directly.
- **`EGL_DMA_BUF_PLANE0_MODIFIER_*`.** Both sessions get the same descriptor, and Turnip imports it with modifiers.
  What differs is the screen's capability, not the attributes.
- **A YCbCr conversion.** That route is for one NV12 buffer sampled as an external format (probe case A3), with an
  immutable sampler - not for two planes a client converts itself.

### What was verified, and how

- **The code path, by reading the series**: the table is per process (`src/util/xdesk_ahb.c`, `static`), the lookup is
  in `resource_object_create()` of the importing process, and the refusal is `get_export_flags()`'s
  `return false` on a screen without `VK_EXT_external_memory_dma_buf`.
- **The series applies in order** on `b84f02a451` (`build-mesa.sh` does exactly that) and **libgallium builds** in the
  `mesa2604` VM with lfdevs' own options (27 patches, `mesa setup` + `ninja`, see "What to rebuild" below).
- **The probe builds on the phone**: `gcc -O2 -Wall -Wextra` in the guest, no warning, and `bash -n` clean for the
  scripts.
- **Not verified here**: the two shapes on the phone, in either session. The vendor ICD is not reachable from an SSH
  shell (no `/system`, no `/vendor`, no X display), so the run is `~/cbt/r100/desk.sh` in the desktop - see below. What
  that run has to show is `VERDICT self=PASS cross=PASS` in both sessions; before this patch the vendor session's
  `cross` is `FAIL` with `eglCreateImageKHR failed: EGL error 0x3009 (EGL_BAD_MATCH)` while `self` passes.

### On the phone

In the desktop's own terminal, once per session (Settings -> Linux -> Linux graphics driver: "Turnip", then "高通原厂"):

```
bash ~/cbt/r100/desk.sh all
#   probe        -> RESULT probe        PASS self=PASS cross=PASS
#   probe-noahb  -> RESULT probe-noahb  NAV, with the "whole-object only" line: the A/B that names the limit
#   ff           -> RESULT ff           PAINTS (owner: y)   + Mozilla's DMABUF log and the RDD process's dma-bufs
```

`desk.sh` builds the two probes from this directory (or from `~/cbt/r100`), runs Firefox on `~/cbt/r54/yt480.mp4` with
`MOZ_LOG=DMABUF:5,sync`, reads the decoder daemon's own lines, and asks for the owner's y/n on the picture - the one
thing no probe can answer.

Then `linux/hwvideo/phone-check.sh` (case e) in both sessions, and Firefox on YouTube in a vendor session: it paints,
the daemon still logs `video/av01` sessions, and `Qin`/`DQout` keep up.

### What to rebuild, in order

1. **The one Mesa (xdesk21)** - `sh linux/hwvideo/build-mesa.sh out`: 27 patches on `b84f02a451`, 91 entries
   (`check-mesa-filelist.sh` - the patch adds no file), and the same packages as xdesk18 (`check-mesa-depends.sh` - it
   links nothing new).
2. **xdesk-gpu's Mesa pin** - `MESA_ID`/`MESA_URL`/`MESA_SHA` after the release is published; this tree does not bump
   xdesk-core itself.
3. **The APK - nothing.** The patch is in the system Mesa, which is where Firefox, Chrome and mpv all read it.

## Round 102: the frame crosses as the AHardwareBuffer it is (Mesa xdesk22)

Round 100's answer to the green Firefox was right about the failing step - an import asked for in a process one away
from the buffer - and wrong about the route: it imported the foreign dma-buf as opaque memory, and the vendor ICD does
not do that. Measured on the phone (beta.52, vendor session, xdesk21):

```
zink: fd 3 (dev 9 ino 1739847) is not one of this session's AHardwareBuffers: 0 fd(s) registered; imported as opaque
      memory, linear, which on this driver is the same dma-buf
MESA: error: zink: couldn't allocate memory: heap=0 size=926900      (595 times in one Firefox run)
cross(child): plane 0 (R8 1280x720 pitch=1280): eglCreateImageKHR failed: EGL error 0x3003   (EGL_BAD_ALLOC)
```

The image was created; `vkAllocateMemory` of the imported fd was not. On KGSL the vendor driver's memory types come from
its own heaps, and a handle it did not allocate has no heap to be placed in: the answer to round 100's open question is
**no, the vendor ICD does not accept a foreign gralloc dma-buf through `VK_KHR_external_memory_fd` `OPAQUE_FD`**. The
path is gone (`zink-import-opaque-fd.patch` deleted), so a refused import is again one line and `EGL_BAD_MATCH` - no
per-frame allocation errors, and no crash behind them.

### The route that works: the buffer crosses, not its fd

`AHardwareBuffer` pointers are per process, but a handle behind one is not: Android moves it between processes as a
handle over an AF_UNIX socket (`AHardwareBuffer_sendHandleToUnixSocket` / `recvHandleFromUnixSocket`, API 29), and the
receiver's own gralloc/caller makes a buffer of it that its own Vulkan driver imports exactly as it imports a locally
allocated one. Both ends go through libhybris here, which the VA bridge and zink already do for the allocator.

`ahb-xproc-probe.c` measured that first, with nothing of ours in the way: an allocated AHB (BGRA 322x181, R8 1280x720 -
numFds 2, numInts 34, so Qualcomm's handle does cross) sent by one process and received by an `exec`'d child of it; the
child read the producer's pattern through its own lock, imported the buffer into the vendor ICD (`vkAllocateMemory`
dedicated + imported, `vkBindImageMemory` → `VK_SUCCESS`, pitch 1536 and 1280) and released it again. `createFromHandle`
(API 34, the other way to make a buffer of a handle) exists on this platform and answers `-EINVAL` for a handle rebuilt
from fds and ints - so the socket is the one route, not a preference.

### The patch: `zink-ahb-session-socket.patch` (one patch, xdesk22)

`src/util/xdesk_ahb.c` - the fd -> AHardwareBuffer table - becomes a table per process plus a socket per producing
process:

| who | what |
|---|---|
| producer (`xdesk_ahb_register`) | the first registration starts this process's server: `mkdir /tmp/.xdesk-ahb-<uid>-<display>`, `bind`+`listen` on `<dir>/<pid>.sock`, one detached thread accepting. The directory is named after the X display, which every process of the session inherits - Firefox's RDD process and its compositor both do - and `/tmp` is the session's own. No daemon, no path to configure |
| consumer (`xdesk_ahb_import`) | this process's table first; on a miss, every socket in that directory is asked with `(st_dev, st_ino)`. The answer to a fetch *is* the handle (a one-byte `N` when the server does not have it), so the receive is the platform's own and there is no framing to get wrong. A dead process's socket refuses the connection and the next one is asked; a live but stuck one is bounded by a 500 ms timeout |
| the request | 24 bytes: an opcode (`Q` "do you have it", `G` "send it"), `(dev, ino)`. A lookup and its send happen under the table's lock, so `xdesk_ahb_forget()` cannot race a handle that is on its way out |

zink's side is three edits: `xdesk_ahb_import()` instead of the local lookup in `resource_object_create()`,
`xdesk_ahb_is_ahb()` in the modifier check of `zink_resource_from_handle()` (same question, no reference taken), and
`xdesk_ahb_release()` right after the image is created - a buffer that came over the socket is a reference this process
owns, and `vkAllocateMemory` of the import holds its own from then on. Everything the import does with the buffer -
`vkGetAndroidHardwareBufferPropertiesANDROID`, `vkCreateImage`, the dedicated imported allocation, `vkBindImageMemory` -
is the code Chrome and mpv already use; what the round added is where the buffer comes from.

The miss log now says what the session answered, once:

```
zink: fd 12 (dev 9 ino 1741942) is not an AHardwareBuffer of this session's VA bridge: 4 fd(s) registered 9:...;
      1 of 1 producer socket(s) in /tmp/.xdesk-ahb-1000--19 answered, none of them had it; this screen has no dma-buf
      import, so the import is refused
```

### What is verified, and how

- **The registry end to end, on the phone, over SSH** - `ahb-session-test.c` compiles `src/util/xdesk_ahb.c` from the
  series (`gcc ... ahb-session-test.c MESA/src/util/xdesk_ahb.c MESA/src/util/u_call_once.c MESA/src/util/simple_mtx.c
  -lpthread`), allocates an NV12 frame's two planes as the bridge does (R8 1280x720, HAL `RG_88` 640x360), registers
  them, and hands a child nothing but the two fds. The child's `xdesk_ahb_import()` fetches both over the session
  socket (owned=yes), reads the producer's pattern back through its own lock, imports each into the vendor ICD and binds
  (`alloc=921600 pitch=1280 bind=VK_SUCCESS`, `alloc=462848 pitch=1280 bind=VK_SUCCESS`), releases, and the run ends
  `verdict: every plane crossed and imported`, exit 0. No display needed, so this is repeatable from an SSH shell that
  has the vendor runtime.
- **The series applies in order on `b84f02a451`** (29 patches, `build-mesa.sh`'s own order) in a fresh tree in the
  `mesa2604` VM, `meson setup` with lfdevs' options, `ninja` 1393/1393, exit 0; `libgallium-27.0.0-devel.so` builds and
  links, and `src/util/xdesk_ahb.c` compiles without a warning.
- **Not verified: Firefox on the display.** The frame has to reach zink in a *different* process, which needs the
  desktop (EGL on the session's X display) and a Firefox that runs its decoder - so `~/cbt/r102/desk.sh` is the run:
  `mesa` (is the installed driver this build), `registry` (the probe above), `ff` (Firefox with `XDESK_AHB_DEBUG=1`:
  the RDD process's `serving ... on /tmp/.xdesk-ahb-.../<pid>.sock`, the compositor's `fetch ... found`, `/tmp` sockets
  naming their pids, Mozilla's DMABUF log, and the owner's y/n on the picture).

### Open questions

- **Firefox's own sandbox.** The RDD process binds, the compositor connects. Both already drive the vendor stack
  (gralloc ioctls, `/system` libraries), so a UNIX socket in `/tmp` should be a smaller ask - but if the sandbox says no,
  the miss line says which half failed (`no producer in <dir>`, `N producer socket(s), none of them alive`, or
  `answered, none of them had it`) and the fallback is the copy path Firefox keeps for a failed import.
- **What Firefox does when the import fails.** The round-102 run (with the opaque patch gone) will say whether a refused
  `eglCreateImageKHR` leaves a green element or makes Firefox fall back to a copy. Round 100 saw green behind
  `EGL_BAD_MATCH`, so the copy path is not assumed; if it turns out to exist, the honest fallback for a session where no
  producer answers is to leave the refusal as it is and say so once.
- **`vaExportSurfaceHandle` still exports cross-process.** It cannot know whether its importer will find the producer, so
  it keeps exporting; what makes the difference is whether a producer answered.
- **Chrome and mpv are untouched by construction**: they decode and import in one process, so their frames hit the local
  table and never touch a socket. `phone-check.sh` d) is the regression test, and its AHB lines are unchanged.

## Round 118: Turnip's `TU_DEBUG=sysmem` default, measured (2026-12-11)

The session exports `TU_DEBUG=sysmem` for every Vulkan program (`xdesk-session`), because Turnip's tiled
rendering flickers where SurfaceFlinger composes the screen on the GPU - SolidCraft's left edge under the pointer
(`COMPATIBILITY.md`), the car's display (`MANUAL.md`) - and that workaround has never been weighed against what it
costs: it is not per program, it is the whole session, and the audit listed the price as "unknown, +20-40% of Turnip's
rendering, measured please" (round 113, section 5 item 8).

`linux/hwvideo/turnip-sysmem.sh` measures it with `tools/webgl-bench`'s `glbench2`, which needs no window, no browser
and no display: `fill` (one quad over the whole buffer, an 8-iteration shader) and `draws` (2000 calls of 10 instanced
quads). The two settings alternate run by run, so a clock that drifts moves both sides alike. On 2026-12-11, Adreno 830,
zink over Turnip, medians of 9 runs each way:

| 2560x1600 (external) | fill ms | draws ms |
|---|---|---|
| tiled (no `TU_DEBUG`) | 1.56 | 11.20 |
| sysmem (the session's default) | 1.50 | 10.45 |
| sysmem vs tiled | -3.8% | -6.7% |

| 1280x800 | fill ms | draws ms |
|---|---|---|
| tiled | 0.72 | 3.97 |
| sysmem | 0.70 | 4.24 |
| sysmem vs tiled | -2.8% | +6.8% |

So the driver's own answer is **no cost**. Fill is the same both ways; the draw path moved by -7% and -4% in the two
9-run medians above, by -19% in a third run (`~/cbt/r118/desk.sh`, whose absolute numbers were lower - 5.06 vs 6.28 ms -
because the GPU was clocked higher while it ran), and the other way by +7% at 1280x800. Nothing in that is a trend, and
none of it is the "20-40%" the session was said to pay. One caveat about what this can and cannot see: the fill test is
ALU-bound by its shader (4.1 Mpx in 1.5 ms, 2.7 Gpx/s), so a tiles-versus-linear *bandwidth* difference would not show
in it; what it rules out is a large constant cost on the driver's own paths.

**The default stays sysmem.** Nothing measured argues for narrowing it, and the flicker it prevents is real and has
two recorded cases; a session with tiling has to be run against those two cases (30 minutes each) before the default
moves, which is not this round's measurement. If the flicker ever goes away (a Turnip or a SurfaceFlinger change), this
script is the other half of the decision.

## Round 140: mpv's hardware decoding on the vendor driver (Mesa xdesk23)

The report (beta.61, Mesa xdesk22, vendor session): `mpv --hwdec=vaapi --vo=gpu --gpu-api=opengl
--gpu-context=x11egl` opens libva's `termuxva_drv_video.so`, chooses the dmabuf interop
(`GL_EXT_EGL_image_storage`), prints "Going to probe surface formats... Done probing surface formats.", then
"[vo/gpu] Loading failed." and "[vd] Could not create device." - no surface format could be imported, so mpv decodes in
software. The same command decoded in hardware with xdesk21, and still does on Turnip.

### What mpv asks, and why its own log says nothing

mpv imports no buffer: `vaExportSurfaceHandle(DRM_PRIME_2, SEPARATE_LAYERS)`, one EGLImage per plane
(`EGL_LINUX_DMA_BUF_EXT`, NV12 relabelled `DRM_FORMAT_R8` / `DRM_FORMAT_GR88`) at that plane's own size, then
`glEGLImageTargetTexStorageEXT` (`video/out/hwdec/dmabuf_interop_gl.c`, `vaapi_gl_map`). Its format probe tries every
pixfmt libavutil offers, and each per-format refusal is `MP_DBG` (`hwdec_vaapi.c`: "Unsupported format", "Failed to
import surface in EGL", "has unexpected number of planes"), so at `--msg-level=v` a run says nothing between "Going to
probe" and "Loading failed".

`mpv-import-probe.c` in this directory is that sequence with one line per step, on an EGL surfaceless display and a VA
display on the DRM node - no X, no window, no DRI3, so it runs over SSH - and a known pattern written through the
exported dma-bufs (luma 0x20 on the left half and 0xE0 on the right, chroma U=0x40 V=0xC0), so the verdict is pixels:

```
gcc -O2 -o ~/cbt/r140/mpv-import-probe mpv-import-probe.c -lva -lva-drm -ldl
XDESK_AHB_DEBUG=1 ~/cbt/r140/mpv-import-probe       # 128x128, the size mpv's own probe allocates
```

### The measurement: mpv's planes were dma-heap buffers, not AHardwareBuffers

On the system's xdesk22, in a vendor session, from an SSH shell, the probe reproduces the fallback and names it:

```
> export: fourcc NV12 128x128 objects=2 layers=2        two layers, R8 + GR88, one object each, modifier 0
tva: create video buffer format=134 size=128x128 bind=0
tva: separate video buffer ready                        not tva_create_ahb_nv12_buffer: no AHardwareBuffer at all
> plane 0 (R8 128x128, object 0 offset 0 pitch 128): eglCreateImageKHR
xdesk-ahb: lookup fd=17 dev=9 ino=2157239 size=16384: miss
> FAIL plane 0: eglCreateImageKHR 0x3003 (EGL_BAD_ALLOC)
```

Two things follow from those lines: the VA bridge made no AHB (there is no `xdesk-ahb: register` line at all), and
zink refused the dma-heap plane - the Qualcomm ICD has no `VK_EXT_external_memory_dma_buf`, so `get_export_flags()`
answers false for any fd the session's table does not hold (`zink-ahb-import.patch`). Put the AHB route in front of the
same binary and both planes import, and the luma plane samples as written:

```
xdesk-ahb: register ... 128x128 format=0x38 (R8) ... / 64x64 format=0x10e (RG_88) ...
xdesk-ahb: lookup fd=17 ... : hit
> plane 0 sampled left=(16,0,0) right=(112,0,0)         the 0x20/0xE0 halves through bilinear filtering
> PASS plane 0: imported and sampled
```

The chroma plane is imported and bound there too; its content is not judged, because a CPU-written mapping of *that*
allocation does not reach the GPU on this driver (the R8 one's does). mpv's own frames are written by the decoder.

### Why the route was off: one flag, two spellings, split by the guest-side rename

`tva_ahb_gl_session()` (`va-bridge-ahb-rgb.patch`) asked for `XDESK_AHB_WSI=1` **and** `HYBRIS_LINKER_DIR`. Both sides
of that first name agreed for as long as the route existed - the Mesa patch has read `XDESX_AHB_WSI` since it was
written (`ed41c17a`), and `xdesx-gpu-env` exported the same spelling - until `565a8e83` ("the guest, the receiver and
the Mac side keep their names", 11 December) renamed the session's variables to `XDESK_AHB_WSI` and left the Mesa side
behind. From that commit on the gate was false in every session, in this tree:

```
$ strings /usr/lib/aarch64-linux-gnu/libgallium-27.0.0-devel.so | grep AHB_WSI
XDESX_AHB_WSI                                    one hit, and no XDESK_AHB_WSI
$ env | grep AHB
XDESK_AHB_WSI=1
```

So the bridge never allocated an AHB, Chrome's RGB32 surfaces and Firefox's NV12 planes were dma-heap buffers again
(they still *decode* in hardware; the import behind the decode falls back to a copy), and mpv, whose only route on that
driver is the AHB import, had nothing left: xdesk21 still decoded because it also carried
`zink-import-opaque-fd.patch`, which imported exactly such a dma-heap plane, and xdesk22 deleted that for the right
reason (a foreign handle cannot be allocated on KGSL). Setting the flag the built libgallium does read turns the route
on and the same probe passes, which is what makes this the cause and not a symptom - and it also means a rebuild from
the tree as it stood would not have fixed mpv.

### The fix: gate on the linker the code needs

`tva_ahb_gl_session()` now asks for `HYBRIS_LINKER_DIR` and nothing else. That is the thing libhybris itself needs (its
constructor calls `exit(1)` without it), `xdesx-gpu-env` exports it for the vendor branch only, and the allocator load
behind it still checks `/system/lib64/libnativewindow.so` before it calls into hybris. A session flag the driver has to
agree with by spelling is a second source of truth for a fact it cannot verify, and one rename was enough to turn the
whole route off without a line in any log; `XDESK_AHB_WSI` itself stays - the vendor WSI layer (`linux/vendor-wsi`)
reads it for its own formats, and a tarball that still gates on it keeps working - and `XDESK_VA_AHB=0/1` stays as the
A/B switch for what the frames are.

A Turnip session is untouched: it does not source `xdesx-gpu-env`, so there is no linker, the gate is false, and its
frames stay dma-heap buffers that zink over Turnip imports as dma-bufs.

### What is verified, and how

- The series applies in order on `b84f02a451` (30 patches, `build-mesa.sh`'s own list), the whole libgallium builds in
  the `mesa2604` VM with lfdevs' options (`ninja` 1703/1703), and the tarball carries the 91 entries
  `mesa-filelist.txt` records (`check-mesa-filelist.sh`). xdesk23's tarball:
  `sha256 da42d10b9b469c9e1e1ae1c705fe1640f5443866a1e0bcffe0a6589928213105`.
- The built libgallium reads `HYBRIS_LINKER_DIR` and no `XDESK*_AHB_WSI` at all (`strings`): the spelling cannot
  disable the route again.
- On the phone, over SSH: the system's build reproduces mpv's failure line by line, and the AHB route in front of the
  same binary imports and samples (above) - the A/B that names the gate as the cause.
- NOT run in this round: the round's build on the phone. The guest stopped answering SSH at 01:52 CET (adb's local forward
  accepts the connection, the guest's sshd closes it - the app's Linux session is not running) and did not come
  back, so `mpv-import-run.sh` (in this directory; on the phone it is `~/cbt/r140/run.sh`) could not be copied there
  and run. It installs nothing, points `LD_LIBRARY_PATH`, `LIBGL_DRIVERS_PATH` and `LIBVA_DRIVERS_PATH` at
  `~/cbt/r140/mesa`, and prints the same measurements as above plus Firefox's registry (`ahb-session-test`). What it
  has to show is the first one with no session variable set.

### Not verified here: mpv with a real X window

That is the desktop's own run - `mpv-import-desk.sh` in this directory (`~/cbt/r140/desk.sh` on the phone) runs the
exact `linux/check/display-check.sh` g) command, with the round's Mesa in front through environment variables, and
`desk.sh system` is the A/B on the installed one:

```
sh ~/cbt/r140/desk.sh r140        # the round's Mesa (xdesk23)
sh ~/cbt/r140/desk.sh system      # the installed one (xdesk22), the same command
```

What a PASS is: `Using hardware decoding (vaapi)`, `Using EGL dmabuf interop via GL_EXT_EGL_image_storage`, a `VO:`
line with `vaapi[nv12]` and no `--vf`, no "mapping VAAPI EGL image failed", two `xdesk-ahb: register` lines per surface
in mpv's log, and the picture itself.

### What to rebuild, in order

1. **The one Mesa (xdesk23)** - `sh linux/hwvideo/build-mesa.sh out`: 30 patches on `b84f02a451`, 91 entries, the same
   packages as xdesk22. The tarball built for this round is
   `sha256 da42d10b9b469c9e1e1ae1c705fe1640f5443866a1e0bcffe0a6589928213105`.
2. **xdesk-gpu's Mesa pin** - `MESA_ID`/`MESA_URL`/`MESA_SHA` after the release is published ("needs xdesk-core bump";
   this tree does not bump xdesk-core).
3. **The APK - nothing.** The patch is in the system Mesa, which is where mpv, Chrome, Firefox and VLC all read it.
