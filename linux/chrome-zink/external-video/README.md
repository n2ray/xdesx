# The phone's VA-API driver (Mesa's termuxva build)

The GPU bundle's `video/` directory carries one file, `backend/termuxva_drv_video.so`: Mesa's gallium-VA target built
from lfdevs' termux-va fork, which decodes on MediaCodec. It is the driver every session decodes with, whatever Vulkan
driver that session chose: the app unpacks the bundle at every start (`BuiltinLinux.prepareXdesx`, `startSsh`), the
session names the directory for the VA facade (`xdesk-session` sources `xdesx-gpu-env video`; `xdesx-gpu-env` unpacks
it for the vendor Vulkan driver as well), and `linux/hwvideo`'s facade opens the bundle's copy `RTLD_LOCAL` - by
`XDESX_GPU_DIR`, or by the id the app writes to `/usr/local/bin/xdesx-gpu.id` - so the driver is libva's for every
program in the system (Chrome, Firefox, mpv, VLC, GStreamer), not one application's, and it is the build of the release
that installed that facade. There is no other: `xdesk-gpu` used to download a `termuxva` DSO into
`/usr/local/lib/xdesk-hwvideo/`, and xdesk-core 26 stopped that and removes what an older one left (`linux/hwvideo`).

`sh linux/chrome-zink/external-video/build-backend.sh /path/to/empty/output` builds it in an arm64 Ubuntu 26.04
container (mesa's build dependencies, `glslc`, `git`) and writes `output/backend/termuxva_drv_video.so`. It configures
Mesa with `--prefix=/usr --sysconfdir=/etc`, not meson's `/usr/local`: in a vendor session this same DSO is the GL
driver too (`xdesx-gpu-env` copies it to `graphics/libgallium` and puts that directory first in `LD_LIBRARY_PATH`), and
Mesa takes its driconf files from `DATADIR/drirc.d` - the build prefix - so only that prefix reads the
`00-zink-defaults.conf` xdesk-core installs in `/usr/share/drirc.d` (`zink-drirc-chromium.patch`). The release
workflow's vendor-video job uploads that directory as the bundle's `video/` component; `xdesx-gpu-env` unpacks it next
to `graphics/` and `deps/`.

## What is here

| File | What it does |
|---|---|
| `build-backend.sh` | the Mesa build (commit `b67039566476`, `--prefix=/usr --sysconfdir=/etc` so its driconf directory is the system's `/usr/share/drirc.d`), the patches below applied, gallium-VA target installed as `backend/termuxva_drv_video.so` |
| `coherent-write.patch` | the host-visible, coherent write the decoder's NV12 plane needs |
| `zink-window-blits.patch` | Zink's window-system blits on XDesk's X server |
| `zink-cubemap-cfg.patch`, `zink-cube-sampler-bind.patch` | cubemap sampling fixes the desktop's GL clients need |
| `va-bridge-screen-x11.patch` | on an X11 display, a session that named `TERMUX_VA_GPU_BACKEND=kgsl`/`sw` decodes on the bridge's own screen instead of the display driver |
| `va-bridge-x11-no-backend.patch` | the same for a program that named no backend at all (SSH login, service, a helper that inherited no environment): unset, empty and `auto` count as the bridge's |
| `zink-dmabuf-semaphore-guard.patch`, `zink-kms-handle-without-prime.patch`, `zink-timestamp-without-the-gpu.patch` | the desktop zink fixes `build-system-gl.sh` also applies, so the bundle's gallium and the system's behave the same (that script says what each one is) |
| `turnip-external-semaphore-fd.patch` | the system build's; not in the bundle, whose zink is over the vendor ICD |
| `va-bridge-ahb-rgb.patch` | in a vendor session, Chrome's RGB32 output surfaces are AHardwareBuffers and registered in xdesk-core's `libxdesk-ahbfd.so` (`linux/hwvideo`) - the qualcomm ICD imports those and not dma-bufs |
| `va-bridge-ahb-nv12.patch` | ...and a decoded NV12 surface is two of them, one per plane (Y `R8_UNORM`, UV Qualcomm `HAL_PIXEL_FORMAT_RG_88`), because mpv imports each plane as its own EGLImage (`R8` / `GR88`) |
| `va-bridge-derive-image.patch` | `vaDeriveImage()` for a surface that is not one buffer: the bridge copies the planes into one linear dma-buf, because a VA image's planes are offsets into its buffer. VLC 3's glconv_vaapi_x11 derives NV12 when it opens a stream, acquires a `DRM_PRIME` handle for that image and imports `image.offsets[]`/`pitches[]` as two EGLImages (`converter_vaapi.c`, `tc_vaegl_get_pool`); refused, it drops the VAAPI chroma and decodes in software (77 % of a core, "no hw decoder modules matched") - `linux/hwvideo/derive-vlc.c` is the probe of that sequence |
| `zink-ahb-import.patch` | zink imports such an fd with `VkImportAndroidHardwareBufferInfoANDROID`, and reports dma-buf *import* only where the driver has no dma-buf import at all |
| `zink-drirc-chromium.patch` | zink's `00-zink-defaults.conf` reports Chrome a vendor ANGLE knows (`angleisbroken (Vivante)`) instead of letting it fall back to the PCI vendor id 0x5143 (XDesk's identity for Chrome's VA-API scan): ANGLE then keeps off its Qualcomm `explicitFragmentLocations` path, which miscompiles Skia's dual-source shaders into a link error that kills the GPU process |
| `zink-pdev-without-drm-props.patch` | zink's device choice with a render-node fd that no Vulkan driver can name: on KGSL Turnip does not advertise `VK_EXT_physical_device_drm`, so the major/minor match never answers, and with more than one physical device enumerated (Ubuntu's freedreno manifest beside the tarball's, plus lavapipe) the screen fell back to llvmpipe — taking `gbm_bo_import` with it (`linux/hwvideo/README.md`, round 26) |

## What is no longer here

The rest of the experiment was Chrome's own: a DRI3 pixmap rewriter (`libxdesk-dri3.so`), a private GLX that uploaded
the frames through the CPU, a private VA facade, and a GLSL compute pass that converted NV12 on the vendor Vulkan
driver. All of it was preloaded into one browser, and all of it went with xdesk-core 15: DRI3 `BuffersFromPixmap` is
the X server's (`lorie/tod-glamor.c`), the DSO libva opens is xdesk-core's (`linux/hwvideo`), and a decoded frame
reaches the screen as a dma-buf the client samples itself. The sources are in this directory's history (`b95f29c1`,
`cece41d8`).
