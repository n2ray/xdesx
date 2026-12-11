# WebGL performance between the two Vulkan drivers (round 109)

Owner's measurement, WebGL Aquarium with 20000 fish on the external 2560x1600 monitor:

| | Turnip | vendor |
|---|---:|---:|
| Firefox | ~50 fps | ~20 fps |
| Chrome | slow | fast |

Both browsers draw through zink (Firefox on EGL/GLX zink, Chrome through ANGLE on GL on zink), so
the difference is not GL: it is how each browser's frames reach the X server per driver - shared
image and dma-buf export, kopper against DRI3, a readback or CPU copy, the GPU process against the
compositor. This directory is the instrument that separates those, plus the two probes that were run
on the phone while it was written.

## The page: four phases instead of one number

`bench.html` draws one deterministic scene - 20000 instanced quads with a procedural fragment
shader, instance data from a fixed seed, animation driven by the frame index, drawing buffer fixed
per phase - and measures four phases of 8 s:

| phase | what it draws | what its frame time is |
|---|---|---|
| `fb` | the same 20000 instances into an offscreen 1920x1080 framebuffer; the canvas does not change | the browser's own GPU time, no handoff |
| `scene` | the same draw on a 1920x1080 canvas | GPU time plus the handoff of a full frame |
| `small` | the same draw calls into a 480x270 canvas, same window | the handoff with ~16x fewer fragments |
| `clear` | the canvas cleared, nothing drawn | the frame path alone |

with `ms = 1000 / fps`:

- `gpu_ms ~ ms(fb)` - the driver inside the browser,
- `path_ms ~ ms(clear)` - what every frame costs whatever is drawn (copies, readback, present),
- `handoff_ms ~ ms(scene) - ms(fb)` - what a full canvas costs beyond the GPU.

The scene is sized from the fill rate measured below (~4 Gpx/s at 2560x1600), so `scene` is about
9 ms of GPU on either driver: a fast frame path lands near 60-100 fps, and every per-frame copy or
stall shows as a number well below it.

It reports through three channels at once: `document.title` (xprop, a tab strip), `console.log`
(Chrome's `--enable-logging=stderr`, Firefox's console), and a beacon `GET` to `logger.py`
(`?run=...&ev=...`), which is an image load and so needs no CORS. `logger.py` serves the page and
appends one line per beacon, so the numbers survive a run whose browser window nobody looked at.

## The probes: what each driver actually offers

Both were built on the phone in `~/cbt/r109` and need no display.

`probes/glbench2.c` - one GLES3 context through zink on an EGL pbuffer, on whichever Vulkan driver
the environment names. `fill` is one quad covering the pbuffer with the page's shader (the fill
rate); `draws` is 2000 draw calls of 10 instanced quads (the per-draw cost). Measured at
2560x1600, the same session (vendor shell), Mesa 27.0.0-devel `git-b84f02a451`:

| driver | fill | draws |
|---|---:|---:|
| vendor `Adreno (TM) 830 (QUALCOMM_PROPRIETARY)` | 1.14 ms, 3.60 Gpx/s | 2.76 us/draw |
| Turnip `Adreno (TM) 830v1 (MESA_TURNIP)` | 0.83 ms, 4.94 Gpx/s | 2.64 us/draw |

So the two drivers are close: the vendor driver is 27% slower per fragment and 5% per draw, and
neither is 2.5x slower. **The 50 against 20 fps is not the driver's work** - it is the frame path,
which is what the page's four phases measure on the display.

`probes/gbm-export-probe.c` - exactly what Chromium asks of GBM (`gbm_bo_create` for the shapes a
GpuMemoryBuffer uses, then `gbm_bo_get_fd`, Chromium's "Failed to export buffer to dma_buf"):

| shape (2560x1600) | Turnip | vendor |
|---|---|---|
| XRGB RENDERING | real dma-buf, stride 10240, modifier LINEAR | `create FAILED errno=22` (EINVAL) |
| XRGB RENDERING\|SCANOUT | real dma-buf, modifier INVALID | `create FAILED errno=25` (ENOTTY) |
| XRGB RENDERING\|LINEAR | real dma-buf | `create FAILED` |
| ARGB RENDERING | real dma-buf | `create FAILED` |

Under Turnip, GBM hands out dma-bufs from `/dev/dma_heap/system` (linear, host-visible) - so
Chromium gets real GpuMemoryBuffers. Under the vendor driver it gets **nothing at all**: the driver
exports no dma-buf, so `gbm_dri_bo_create` falls back to a dumb buffer, and that fallback refuses
anything but cursor and scanout shapes (EINVAL), while the scanout shape needs
`DRM_IOCTL_MODE_CREATE_DUMB`, which Burrow's virtual KGSL node does not implement (ENOTTY). That is
Chromium's "every GpuMemoryBuffer format Software only" in a vendor session, and it is why the two
sessions' shared-image routes differ - not a capability the vendor stack claims and cannot do.

The fd `gbm_bo_get_fd` returns on failure is -1 with **no errno of its own**, so Chromium prints
whatever the last call left there: "Failed to export buffer to dma_buf: Inappropriate ioctl for
device" reads as a failed ioctl and is not one. `linux/hwvideo/mesa-patches/gbm-says-which-buffer`
makes both steps say what happened, once per process, and leaves `ENOSYS` instead of a stale errno.

## The desk run (the owner, in the desktop's terminal)

```
bash ~/cbt/r109/desk.sh          # facts, both drivers offscreen, Chrome 40 s, Firefox 40 s, logs
```

One driver session per run (Settings -> Linux -> Vulkan driver); the session that was measured is
the first `INFO session:` line of `summary.txt`, and the other session is the same command again.
`desk.sh facts|driver|chrome|firefox` runs one part. Nothing in it needs a prompt, no ADB is used,
and it kills only the browsers it started.

It writes `~/cbt/r109/out/<stamp>/`:

- `summary.txt` - one `RESULT` line per measurement; the four numbers are the `scene_ms`,
  `small_ms`, `clear_ms` of each browser's `ev=done` beacon, plus `gpu_ms`/`handoff_ms`/`path_ms`
  computed from them by the page itself,
- `facts.txt` - driver, Mesa, X extensions (DRI3/Present/MIT-SHM), screen, `_XDESX_FRAME_CAP`, and
  the session's own environment (`XDESX_KOPPER`, `VK_DRIVER_FILES`, `vblank_mode`, ...) read from a
  process the session started,
- `driver.txt` - `glbench2` through this session's driver and through Turnip from the same session,
- `chrome/` - `fps.log` (beacons), `chrome.log` (`--v=1`: `GL_RENDERER`, `GpuMemoryBuffer`,
  `CreateSharedImage`, `gbm_wrapper`, `readback`), `windows.txt` (the window title once a second, so
  the fps is confirmed without the beacon), `path.txt` (the greps),
- `firefox/` - `fps.log`, `firefox-moz.log` (`MOZ_LOG=gfx:5,Widget:4,DMABUF:5`), `windows.txt`,
  `path.txt`.

## How to read the four numbers

`path_ms` is the same number for both browsers if it is the session's path that dominates, and
different if it is the browser's own handoff:

| what the run shows | what it means |
|---|---|
| `path_ms` ~50 ms for both browsers | the session's present path costs three vsyncs per frame; the browser does not matter |
| `path_ms` ~50 ms for one browser only | that browser's own handoff (shared image, readback) |
| `gpu_ms` ~10 ms and `scene_ms` ~80 ms | the canvas' contents are being copied - `handoff_ms` is the copy |
| `gpu_ms` > `scene_ms` - `path_ms` | the scene is GPU-bound and the path is free |

The candidates, and where each would be fixed, are in the round's report; the run above decides
which one it is, per combination, in one session each.

## Rebuilding the probes on the phone

The image has `libgbm1` and `gbm.h`, but no `libEGL.so`/`libGLESv2.so` development symlinks and no
EGL/GLES headers. In `~/cbt/r109` they are borrowed from the hybris tree of an older round:

```
gcc -O2 -Iinc probes/glbench2.c -o glbench2 -l:libEGL.so.1 -l:libGLESv2.so.2 -lm
gcc -O2 probes/gbm-export-probe.c -o gbm-export-probe -lgbm
EGL_PLATFORM=surfaceless ./glbench2 2560 1600            # this session's driver
env -u VK_DRIVER_FILES -u VK_ICD_FILENAMES -u XDESX_VENDOR_VULKAN -u LD_LIBRARY_PATH \
    -u VK_LAYER_PATH -u XDESX_AHB_WSI EGL_PLATFORM=surfaceless ./glbench2 2560 1600   # Turnip
```

`linux/check/webglperf-check.sh` does this and prints PASS/FAIL/NOTE per item.
