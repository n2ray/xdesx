# The phone's VA-API driver (Mesa's termuxva build)

The GPU bundle's `video/` directory carries one file, `backend/termuxva_drv_video.so`: Mesa's gallium-VA target built
from lfdevs' termux-va fork, which decodes on MediaCodec. `xdesk-gpu` installs the same build to
`/usr/local/lib/xdesk-hwvideo/termuxva_drv_video.so`, and `linux/hwvideo`'s facade opens whichever of the two is there
`RTLD_LOCAL` - so the driver is libva's for every program in the system (Chrome, Firefox, mpv, VLC, GStreamer), not one
application's.

`sh linux/chrome-zink/external-video/build-backend.sh /path/to/empty/output` builds it in an arm64 Ubuntu 26.04
container (mesa's build dependencies, `glslc`, `git`) and writes `output/backend/termuxva_drv_video.so`. The release
workflow's vendor-video job uploads that directory as the bundle's `video/` component; `xdesx-gpu-env` unpacks it next
to `graphics/` and `deps/`.

## What is here

| File | What it does |
|---|---|
| `build-backend.sh` | the Mesa build (commit `b67039566476`), the four patches below applied, gallium-VA target installed as `backend/termuxva_drv_video.so` |
| `coherent-write.patch` | the host-visible, coherent write the decoder's NV12 plane needs |
| `zink-window-blits.patch` | Zink's window-system blits on XDesk's X server |
| `zink-cubemap-cfg.patch`, `zink-cube-sampler-bind.patch` | cubemap sampling fixes the desktop's GL clients need |

## What is no longer here

The rest of the experiment was Chrome's own: a DRI3 pixmap rewriter (`libxdesk-dri3.so`), a private GLX that uploaded
the frames through the CPU, a private VA facade, and a GLSL compute pass that converted NV12 on the vendor Vulkan
driver. All of it was preloaded into one browser, and all of it went with xdesk-core 15: DRI3 `BuffersFromPixmap` is
the X server's (`lorie/tod-glamor.c`), the DSO libva opens is xdesk-core's (`linux/hwvideo`), and a decoded frame
reaches the screen as a dma-buf the client samples itself. The sources are in this directory's history (`b95f29c1`,
`cece41d8`).
