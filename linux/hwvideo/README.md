# Hardware video decoding in the built-in Ubuntu

Everything that decodes video in the built-in Ubuntu - Chrome, Firefox, mpv, VLC, GStreamer, anything else that speaks
VA-API - decodes on the phone's decoder, with no flags, no wrapper and no `LD_PRELOAD` of its own. Three things make
that happen, and all three are the system's:

| Piece | Where | What it does |
|---|---|---|
| `libdrm.so.2` (`libdrm-compat.c`) | `/usr/lib/xdesk/libdrm/`, first in the loader's search order | makes the phone's GPU node (`/dev/kgsl-3d0`) a DRM render node: `drmGetVersion` says `kgsl`, `drmGetNodeTypeFromFd` says render node, `drmGetDevices2` lists it as PCI, and `drmIoctl` answers `DRM_IOCTL_VERSION`/`DRM_IOCTL_GET_CAP` |
| the VA-API driver (`va-facade.cc`) | `/usr/lib/aarch64-linux-gnu/dri/termuxva_drv_video.so` and `kgsl_drv_video.so` | what libva finds on its own; opens the real driver (Mesa's termuxva build, which `xdesk-gpu` installs to `/usr/local/lib/xdesk-hwvideo/`, or the GPU bundle's `video/backend/` when that install is not there) `RTLD_LOCAL`, so it does not collide with the application's own Mesa |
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

A decoded frame then has to reach the screen without a copy. The client (Chrome, mpv, anyone) exports the VA surface as
a dma-buf and creates an X pixmap from it with DRI3; the X server imports it as a `LorieBuffer` and composites from
there. For the client to *sample* that pixmap on the GPU it asks the server for the buffer behind it - DRI3
`BuffersFromPixmap` - and imports the file descriptor itself. The server used to refuse (Mesa's GLX then drew nothing,
which is why a client-side shim in Chrome used to upload the frames through the CPU); it now answers with the client's
own dma-buf, so every client gets the zero-copy path, not just Chrome with a preload. Under glamor that hook also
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
vainfo                                             # the phone's profiles, no LIBVA_*, no --device
vainfo --display drm --device /dev/kgsl-3d0         # the same through the node
drm_info | head -20                                # one device, /dev/kgsl-3d0, bus PCI
mpv --hwdec=vaapi --vo=gpu clip1080p.mp4 --msg-level=vd=v   # "Using hardware decoding (vaapi)"
gst-launch-1.0 filesrc location=clip1080p.mp4 ! qtdemux ! h264parse ! vah264dec ! glimagesink
```

and no environment variable anywhere: `env | grep -e LIBVA -e TERMUX_VA -e LD_PRELOAD` in a plain terminal shows
nothing but what the desktop session exported.
