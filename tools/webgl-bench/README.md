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

## The page: five phases instead of one number

`bench.html` draws one deterministic scene - 20000 instanced quads with a procedural fragment
shader, instance data from a fixed seed, animation driven by the frame index, drawing buffer fixed
per phase - and measures five phases of 8 s:

| phase | what it draws | what its frame time is |
|---|---|---|
| `fb` | the same 20000 instances into an offscreen 1920x1080 framebuffer; the canvas does not change | the browser's own GPU time, no handoff |
| `scene` | the same draw on a 1920x1080 canvas | GPU time plus the handoff of a full frame |
| `copy` | the same offscreen draw, then that finished image blitted onto the canvas in one quad | GPU time plus the handoff, without the scene's own canvas fragments |
| `small` | the same draw calls into a 480x270 canvas, same window | the handoff with ~16x fewer fragments |
| `clear` | the canvas cleared, nothing drawn | the frame path alone |

with `ms = 1000 / fps`:

- `gpu_ms ~ ms(fb)` - the driver inside the browser,
- `path_ms ~ ms(clear)` - what every frame costs whatever is drawn (copies, readback, present),
- `handoff_ms ~ ms(scene) - ms(fb)` - what a full canvas costs beyond the GPU,
- `canvas_own_ms ~ ms(scene) - ms(copy)` - how much of that is the scene's own drawing landing in the
  canvas rather than what the browser does with a finished frame. If `scene` and `copy` are the same,
  the cost is the frame's way to the screen; if `copy` sits near `fb`, it is the canvas' own drawing.
  `copy` needs `blitFramebuffer` (WebGL2); the page drops it, and says `copy (n/a)`, on WebGL1, and
  drops it too if the blit itself errors, so a refused blit cannot pass for a fast phase.


The scene is sized from the fill rate measured below (~4 Gpx/s at 2560x1600), so `scene` is about
9 ms of GPU on either driver: a fast frame path lands near 60-100 fps, and every per-frame copy or
stall shows as a number well below it.

It reports through three channels at once: `document.title` (xprop, a tab strip), `console.log`
(Chrome `--enable-logging=stderr`, Firefox: `devtools.console.stdout.content` in its profile,
which is what puts page console lines in `firefox/firefox.err`), and a beacon `GET` to `logger.py`
(`?run=...&ev=...`), which is an image load and so needs no CORS. `logger.py` serves the page and
appends one line per beacon, so the numbers survive a run whose browser window nobody looked at.

The beacon goes to the origin that served the page (`location.port`), so the logger's port does not
have to be agreed on in two places: a run whose logger picked another port was silently deaf once
(the page was told 8791 and nothing else), and `desk.sh` now picks a free port per run. A page opened
as a file has no origin to ask and falls back to 8791. A tab in the background gets no animation
frames at all, so the page also says `ev=hidden` when it starts hidden, and `desk.sh` dumps every
mapped window's name and class each second rather than trusting a title that never appears.

`desk.sh` also dumps `chrome://gpu` (headless, `--use-angle=gl`) into `chrome/gpu.txt`: whether canvas
and compositing are hardware-accelerated in *this* session, which the `--v=1` log does not say. Read
the `GL_RENDERER` line there first - a SwiftShader line means the answer is not this driver's.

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
bash ~/cbt/r109/desk.sh          # facts, both drivers offscreen, Chrome 85 s, Firefox 85 s, logs
```

One driver session per run (Settings -> Linux -> Vulkan driver); the session that was measured is
the first `INFO session:` line of `summary.txt`, and the other session is the same command again.
`desk.sh facts|driver|chrome|firefox` runs one part. Nothing in it needs a prompt, no ADB is used,
and it kills only the browsers it started. The logger picks a free port per run and the page beacons
back to the port that served it.

It writes `~/cbt/r109/out/<stamp>/`:

- `summary.txt` - one `RESULT` line per measurement; the numbers are the `scene_ms`, `copy_ms`,
  `small_ms`, `clear_ms` of each browser's `ev=done` beacon, plus `gpu_ms`/`handoff_ms`/`path_ms`/
  `canvas_own_ms` and the window's inner size, computed from them by the page itself,
- `facts.txt` - driver, Mesa, X extensions (DRI3/Present/MIT-SHM/SYNC), screen, `_XDESX_FRAME_CAP`,
  and the session's own environment (`XDESK_KOPPER`, `VK_DRIVER_FILES`, `vblank_mode`, ...) read
  from a process the session started,
- `driver.txt` - `glbench2` through this session's driver and through Turnip from the same session,
- `chrome/` - `fps.log` (beacons), `chrome.log` (`--v=1`: `GL_RENDERER`, the beacon URLs it sent,
  `GpuMemoryBuffer`, `CreateSharedImage`, `gbm_wrapper`, `readback`), `gpu.txt` (`chrome://gpu`'s
  feature status in this session), `windows.txt` (every mapped window's name and class once a
  second, so the fps is confirmed without the beacon), `path.txt` (the greps),
- `firefox/` - `fps.log`, `firefox.err` (the page's own `console.log` lines, with
  `devtools.console.stdout.content`), `console.txt` (those lines and any error), `firefox-moz.log`
  (`MOZ_LOG=gfx:5,Widget:4,DMABUF:5`), `windows.txt`, `path.txt`.

## How to read the numbers

`path_ms` is the same number for both browsers if it is the session's path that dominates, and
different if it is the browser's own handoff:

| what the run shows | what it means |
|---|---|
| `path_ms` ~50 ms for both browsers | the session's present path costs three vsyncs per frame; the browser does not matter |
| `path_ms` ~50 ms for one browser only | that browser's own handoff (shared image, readback) |
| `gpu_ms` ~10 ms and `scene_ms` ~80 ms | the canvas' contents are being copied - `handoff_ms` is the copy |
| `gpu_ms` > `scene_ms` - `path_ms` | the scene is GPU-bound and the path is free |
| `scene_ms` ~ `copy_ms` | the extra cost is what happens to a finished frame; the scene's own drawing is not it |
| `copy_ms` ~ `gpu_ms` | the handoff is cheap and the canvas' own drawing is what costs |

The candidates, and where each would be fixed, are in the round's report; the run above decides
which one it is, per combination, in one session each.

## Rebuilding the probes on the phone

The image has `libgbm1` and `gbm.h`, but no `libEGL.so`/`libGLESv2.so` development symlinks and no
EGL/GLES headers. In `~/cbt/r109` they are borrowed from the hybris tree of an older round:

```
gcc -O2 -Iinc probes/glbench2.c -o glbench2 -l:libEGL.so.1 -l:libGLESv2.so.2 -lm
gcc -O2 probes/gbm-export-probe.c -o gbm-export-probe -lgbm
EGL_PLATFORM=surfaceless ./glbench2 2560 1600            # this session's driver
env -u VK_DRIVER_FILES -u VK_ICD_FILENAMES -u XDESK_VENDOR_VULKAN -u LD_LIBRARY_PATH \
    -u VK_LAYER_PATH -u XDESK_AHB_WSI EGL_PLATFORM=surfaceless ./glbench2 2560 1600   # Turnip
```

`linux/check/webglperf-check.sh` does this and prints PASS/FAIL/NOTE per item.
