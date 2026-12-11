# Qualcomm Vulkan presentation on xdesx

The Ubuntu process loads the device's Vulkan HAL through the glibc ICD from [taowen/libhybris](https://github.com/taowen/libhybris/tree/arlinux). The guest Vulkan loader supplies the XCB/Xlib surface and swapchain extensions through the patched Window System Integration layer. Keep the Android-facing libvulkan out of the glibc loader search path.

## Ubuntu driver selection in 0.3.6

Turnip is the default on supported Adreno devices. On Android 11 or later with KGSL and a readable Qualcomm HAL, open the Ubuntu graphics driver settings and choose **Test Qualcomm driver**. The probe, desktop, and managed SSH sessions pass the host Android API level to libhybris. The guest loads the packaged ICD and X11 layer, checks the proprietary driver identity, and reads back red and green frames before and after resizing a small window. A pass unlocks the Qualcomm option for the next Ubuntu session. The successful result and the selected driver survive xdesx updates on the same Android build, including results saved by earlier releases. After an Android build fingerprint change, test again to resume a saved Qualcomm choice. Failure leaves Turnip available and writes diagnostics to the app's Linux log directory in `vendor-probe.log`.

Ubuntu Chrome supports VA-API hardware video decoding with the vendor renderer on compatible devices. The graphics test checks window presentation only. [Verified Xiaomi AV1 playback](../../release-notes/xdesx-0.2.0.md)

## Build the guest layer

Start from the X11-capable Window System Integration source in the DroidDeck system-vulkan-xclipse component. The tested licenses/wsi-source.tar.zst has SHA-256 `c4e12c7996672ef6e54f72ec441c12e19af107567e02ea3efffa84f6a5204d13`. From that extracted source tree:

```sh
git apply "$XDESK_SRC/linux/vendor-wsi/window-system-integration.patch"
cp "$XDESK_SRC/linux/vendor-wsi/xdesx-ahb.inc" wsi/x11/
cmake -S . -B out -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DVULKAN_CXX_INCLUDE="$VULKAN_HEADERS/include" \
  -DBUILD_WSI_X11=ON -DBUILD_WSI_HEADLESS=OFF -DBUILD_WSI_WAYLAND=OFF \
  -DBUILD_WSI_DISPLAY=OFF -DSELECT_EXTERNAL_ALLOCATOR=dma_buf_heaps \
  -DWSIALLOC_MEMORY_HEAP_NAME=system -DKERNEL_HEADER_DIR=/usr/include
cmake --build out
```

Use the resulting layer library and JSON in an isolated launch directory. Set the manifest's library_path to the built library, VK_LAYER_PATH to that directory, VK_INSTANCE_LAYERS to VK_LAYER_window_system_integration, VK_DRIVER_FILES to the glibc vendor ICD manifest and XDESK_AHB_WSI to 1 only for the test process. Run it in the dedicated vendor test Burrow session with the X server's Android UID. Ordinary Linux apps retain their configured driver.

Each RGBA8 swapchain image gets one AHardwareBuffer allocation and one DRI3 import. The X server checks the socket peer UID, buffer shape, pixel format and usage. Present completion and idle handling come from the X11 layer. The presentation thread waits on the render fence before presenting (round 111 moved that wait after the present and gave the server a fence of its own — see below). Alpha-capable Chrome windows require support for X depth 32 on both ends of the import, even though RGB and ARGB windows both use 32 bits per pixel.

## The server waits on a fence, not on the client's thread (round 111)

The X server here never scans our buffer out: it copies the pixmap into the window (lorie's `present_execute_copy`, a GPU blit of the AHardwareBuffer). A Present that carries no wait fence therefore has to be sent *after* the rendering is finished, and the old code got that by having the presentation thread wait for the render fence first — the server only learned about the frame one client wake-up after the GPU was done, and every frame spent that gap.

`PresentPixmap` takes a wait fence, and lorie honours it the way the X present extension is defined to: the vblank is queued, `present_execute_wait` holds it until the fence triggers, and the copy runs then. So each swapchain image now carries an X Sync fence of its own (`xcb_sync_create_fence`, made in `xdesx-ahb.inc`), `dri3_presenter::present_image` resets it and sends the present with it, and the presentation thread waits for the render fence *after* the present has gone out and triggers the X fence (`dri3_presenter::trigger_wait_fence`). The frame is with the server before the GPU has finished, the server starts its copy the moment the GPU has, and the application never waits. The fence is created triggered and every present resets it — `SyncResetFence` refuses a fence that never fired.

A driver that cannot export a fence (`VK_KHR_external_fence_fd`) keeps the old shape: the base waits before the present and the present carries no fence, which the swapchain's log line says (`xdesx-ahb: present fences: …`). Cost when it is on: two round trips per frame, both `_checked` with the reply discarded, so nothing reaches the application's event queue — the same rule the pixmap and SHM requests follow.

## Xiaomi 15 Ultra, Adreno 830

Ubuntu ARM64 Chrome, ANGLE Vulkan, X11, identical launch flags, local [WebGL Aquarium assets](https://github.com/WebGLSamples/WebGLSamples/tree/6d56695888ec72b1ef2674498e307f1ab4310226/aquarium). The WebGL drawing buffer measured 1024 × 1024 and the live scene contained 20,000 fish. The native Chrome X11 swapchain measured 2560 × 1551 on the vendor path. Times below are intervals between page animation callbacks over 20 seconds, including presentation pacing. GPU-only time and power were not measured.

| Run order | Driver | xdesx beta | Frames | FPS | Median ms | P95 ms |
|---|---|---|---:|---:|---:|---:|
| 1 | Turnip | 7 | 309 | 15.43 | 66.7 | 83.4 |
| 2 | Turnip | 7 | 322 | 16.10 | 66.6 | 83.4 |
| 3 | Qualcomm 512.800.71 | 8 | 405 | 20.25 | 50.0 | 66.7 |
| 4 | Qualcomm 512.800.71 | 8 | 401 | 20.05 | 50.0 | 66.7 |
| 5 | Turnip | 8 | 320 | 15.97 | 66.6 | 83.4 |

Both drivers were identified through Chrome and the live WebGL context. The vendor log recorded three successful DRI3/AHB imports and no GPU-process restart during the successful run. Pairs of XGetImage samples of the Aquarium client confirmed moving textured fish. [Turnip window sample](aquarium/turnip.png) · [Qualcomm window sample](aquarium/qualcomm.png). Camera and animation phases differ between captures.

## The placed alias is a dma-buf, and the GPU and the CPU agree on it (round 106)

Round 105 left the loss looking like placed memory, because it was the only variant that rendered: without the layer
DXVK cannot map anything (below). Round 106 measured the memory itself, with `probes/placed-memory-probe.c` — no
Wine, no game, one 4 MiB buffer that takes the layer's blob path, mapped the way Wine maps it:

| what | measured |
|---|---|
| the blob's backer | `fstat` of the AHardwareBuffer's first fd: `dev 0:9`, `/proc/self/fd/N -> /dmabuf:AHardwareBuffer pid [N]`, `size` = the allocation, `mode 0600`. A dma-buf, never a file in `/dev/shm` |
| the low alias | `mmap(pPlacedAddress, length, PROT_READ\|WRITE, MAP_SHARED\|MAP_FIXED, m->fd, 0)` where `m->fd` is a `F_DUPFD_CLOEXEC` of that dma-buf, found by matching the driver's own mapping in `/proc/self/maps` by (dev, inode) with `st_size >= size`. No memfd, no ftruncate, no mremap |
| what the GPU reads | the CPU's pattern, byte for byte, at 64 KiB, 1 MiB, 4 MiB, 16 MiB, 64 MiB and 256 MiB, and after a `vkCmdCopyBufferToImage`/`vkCmdCopyImageToBuffer` round trip |
| the other direction | the GPU's `vkCmdFillBuffer` mark, read back through the alias |

So Burrow's `/dev/shm` cap cannot be what makes the GPU's view and the CPU's view diverge: the cap weighs only
`ftruncate`/`fallocate`/`truncate` of descriptors whose `/proc/self/fd` path is under the `/dev/shm` binding
(`src/shm.c`, `is_shm()`/`shm_resize()`), and a dma-buf's path is `/dmabuf:AHardwareBuffer`, which is not under any
binding; its `ftruncate` — like every other one in the guest — takes the trap, is looked at, and is passed through. A
truncated or capped object could not be silent either: `import_blob()` refuses an AHardwareBuffer whose
`props.allocationSize` is smaller than the allocation it is asked to back.

Two corrections to round 105, both from the phone:

* **`small` was not small.** `-screen-width 1280 -screen-height 800 -screen-fullscreen 0` is ignored by Unity, whose
  own settings file says `<fullscreen>true</fullscreen>`: the window `xwininfo` recorded in `small.txt` is
  `2550x1509`, i.e. the game made a screen-sized window and a screen-sized swapchain. The size question is still open.
* **`noplaced` never rendered.** Its `Player.log` (kept now as `Player-prev.log`) ends in
  `d3d11: failed to create buffer (target 0x1 mode 0 size 20) [0x80070057]` and `Crash!!!`: a 20-byte constant
  buffer, the first thing Unity creates after its device. The vendor ICD offers no `VK_EXT_map_memory_placed`
  (measured: `extension VK_EXT_map_memory_placed not offered`) and the layer is the only thing that supplies it, so
  "without the placed layer" is a different bug, not a control.

What is left to separate: whether the loss needs the screen-sized swapchain (`<fullscreen>false</fullscreen>` is the
switch that works, not the command line), and whether it needs the layer's *device-local* blobs — every buffer the
layer blobs keeps `blob_bits` and then `adjust_req()` narrows a buffer's requirements to it, so DXVK's device-local
buffers are AHardwareBuffers in system memory too, which DXVK's images are not. Round 106's `~/cbt/r106/desk.sh`
runs both, plus the reference, and ends itself.

## The game runs inside Steam's container, and the GPU is fine in there (round 107)

A game has not run on this phone's own `/usr` since 12-10: `DroidDeck-Proton 11-14.2`'s tool manifest carries
`require_tool_appid 4185400`, Steam installed **Steam Linux Runtime 4.0 - Arm64** *during* a Townscaper launch on
12-10 17:53 (`content_log`: `1291340 missing required app 4185400 - trying to install now`), and the game's session
that day (18:04:46 → 18:06:03) already ran through `SteamLinuxRuntime_4-arm64/_v2-entry-point`. What changed at
**12-10 23:00** is that runtime's own update: `pressure-vessel-wrap` and `capsule-capture-libs` rebuilt
(`pressure-vessel 0.20261110.0`), and the platform `steamrt4_platform_4.0.20261021.265997` replaced by
`4.0.20261110.268882`. What that container does to the vendor stack, measured by running a shell inside it
(`~/cbt/r107/desk.sh pv`, `pressure-vessel-wrap`'s own log):

| piece | inside the container |
|---|---|
| `VK_DRIVER_FILES`, `VK_ICD_FILENAMES` | rewritten to pressure-vessel's copy, `/usr/lib/pressure-vessel/overrides/share/vulkan/icd.d/vendor.json`, whose `library_path` is `/run/host/usr/local/lib/xdesx-gpu/<id>/hybris/libhybris-vulkan-icd.so.0.0.0` — the host's own file, bound read-only, byte for byte |
| our WSI layer | `/etc/vulkan/implicit_layer.d/xdesx-vendor-wsi.json` is captured into `overrides/share/vulkan/implicit_layer.d/0-aarch64-linux-gnu.json`, name `VK_LAYER_window_system_integration`, library `/run/host/.../libVkLayer_window_system_integration.so` — so a game in the container does get it |
| `VK_LAYER_PATH` | set to `overrides/share/vulkan/explicit_layer.d`; `LD_LIBRARY_PATH` replaced with `overrides/lib/aarch64-linux-gnu/aliases` |
| libc, libstdc++, libdrm, libvulkan | pressure-vessel captures the **newer** of the two: the client gets the host's glibc **2.43** from `/run/host/usr/lib/aarch64-linux-gnu/` (the runtime's own, in `steamrt4_platform_4.0.20261110.268882/files/lib/aarch64-linux-gnu/`, is Debian's 2.41 and is not used), and the host's `libstdc++`, `libdrm`, `libgallium` and `libvulkan.so.1.4.341` from the same overrides. The same bytes as outside |
| devices | `/dev/kgsl-3d0` (0666), `/dev/dri/renderD128`, `/dev/shm` (the same 4 GB f2fs binding as outside), `/vendor/lib64/hw/vulkan.adreno.so` — all present and readable |

So the driver is not being loaded against a different set of libraries in there. It also does not die: round 106's
probe, run inside the container with the placed layer in front of it, reproduces its PASS (`alias`
at the caller's address, `gpu-read` 0 of 4 194 240 bytes wrong, `tex-roundtrip` 0 of 262 144), and its new
`--hold 90` — the same transfer plus a fresh 256×256 image, over and over — finished **29 362 rounds in 90 s**
inside the container (30 140 outside) with no failure. A device that is going to be lost "on its own" in there
does not survive thirty thousand submissions.

One real defect did fall out of it. `VK_ADD_LAYER_PATH` is not a way to add a layer once anything sets
`VK_LAYER_PATH`: measured on the host, the same manifest is found with `VK_ADD_LAYER_PATH` alone and is *not*
found when `VK_LAYER_PATH` points anywhere at all, even at an empty directory. pressure-vessel always sets
`VK_LAYER_PATH`, so a layer added the other way is invisible to a client that starts inside the container — the
loader says `Layer "VK_LAYER_XDESX_wine_placed" was not found but was requested by env var VK_INSTANCE_LAYERS`.
`xdesx-wine-vulkan` therefore prepends `VK_LAYER_PATH` and never uses `VK_ADD_LAYER_PATH`. (A Steam game does not
depend on that: pressure-vessel captures explicit layers from `VK_ADD_LAYER_PATH` too, which is why round 105's
log has `DD_PLACED` lines at all. A probe, a script, or any launcher that is not pressure-vessel does.)

What is left needs the display, and `~/cbt/r107/desk.sh` asks it: `present` runs the 2560×1600 present outside the
container (round 105's PASS) and inside it; `game` repeats the loss and records what the container gave the game
process; `tiny` asks the windowed question round 105 and 106 both failed to ask; `nopv` runs the same Proton against
the same prefix with no container at all. If `present-in` fails, the present path is the container's victim and the
AHB swapchain is where to look; if `nopv` survives, the container is the variable and the fix is a launch path that
does not need it.

## The layer backs device-local memory with a blob — and that is the only thing left (round 108)

Round 107 handed four questions to the desk. Three came back answered, and one of them was answered by the run
*not* being what it claimed:

| step | result | what it settles |
|---|---|---|
| `present` | PASS, 300 frames at 2560×1600 in 4 803 ms outside the container (62.5/s) and 4 863 ms inside it (61.7/s), the last frame's pixels on the window | the present path is not the victim, inside the container or out |
| `game` | **LOST at 20 s** — `Command submission failed: VK_ERROR_DEVICE_LOST` ×10, after four 2560×1600 AHB swapchain images | the reference |
| `tiny` (`<fullscreen>false</fullscreen>`) | **LOST at 20 s** — with a swapchain of 2560×1600 again: Unity's "window" is the screen | the screen-sized swapchain is **not** the variable. A genuinely small swapchain remains unasked: Unity keeps no resolution in `Sett.ings` (only `<fullscreen>`), so it would have to be a registry edit in the prefix |
| `nopv` (no container) | **EXITED at 10 s**, `Failed to map Vulkan memory: VK_ERROR_OUT_OF_HOST_MEMORY`, *no placed layer in the process* (`VK_INSTANCE_LAYERS` and `VK_ADD_LAYER_PATH` absent from the game's environment, and the launcher the desk recorded was a `python3`) | **not a control**: the run was the old bug (round 106: without the layer the vendor ICD has no `VK_EXT_map_memory_placed`), so "the container" is still unmeasured, not exonerated |

The logcat of both losing runs says nothing about why. Re-run over the whole 312 882-line buffer with word-level
patterns, there is **no `kgsl`, `hangcheck`, `iommu`, `gpu fault`, `zap`, `reset` or OOM line** in either window —
the loss is decided in userspace, as round 106 suspected. Two things it does show, both new:

* **Two Vulkan devices in the one `Townscaper.exe` process** (pid 31209). `AdrenoVK-0` logs two instances for it:
  `Application Name: Townscaper.exe, Engine Name: DXVK, Api Version 0x00403000`, then `Application Name: (null),
  Api Version 0x00400000` — Unity creates a second D3D11 device for Media Foundation video decode, so DXVK makes a
  second Vulkan device in the same process. The placed layer activates on both (`DD_PLACED device active` twice),
  which is also why round 107's step file shows the line twice.
* `W/SnapAlloc: GetGpuPixelFormat: No map for format: 0x21` (0x21 = `AHARDWAREBUFFER_FORMAT_BLOB`) is printed for
  every BLOB allocation — including round 106's probe runs, which pass every coherence check. Noise. The last BLOB
  of the game's run is allocated at 12:41:00.2, five seconds before the loss.

### What the layer does that nothing else in the stack does

`adjust_req()` narrows **every** exportable buffer's requirements to the driver's BLOB memory types:

```
DD_PLACED device active backend=android-blob page=4096 host_bits=00000078 blob_bits=00000012
```

`blob_bits` = 0x12 = memory types **1 and 4**. Type 1 is `DEVICE_LOCAL` and *not* host-visible; type 4 is
`DEVICE_LOCAL HOST_VISIBLE HOST_COHERENT` (the probe prints the whole table). So DXVK's device-local buffers —
index, vertex, uniform, storage — are bound to memory **the driver provides for an imported AHardwareBuffer**,
i.e. a dma-buf in system memory that the GPU reaches through a mapping the driver made, while its *images* are the
driver's own memory. No swapchain image, no probe image and nothing else in the stack does that; a device loss is
exactly what a buffer the GPU cannot reach looks like.

### The knob, and that it works

`XDESK_PLACED_BLOB_TYPES` (hex mask) narrows which of those types a blob may back, so the two can be told apart
without a layer build. Measured on the phone with round 106's probe and the layer this round ships
(`~/cbt/r108/probe-mask.sh`, `~/cbt/r108/probe-*.txt`):

| mask | layer's device line | what the probe bound | result |
|---|---|---|---|
| unset | `blob_types=00000012` | type 4 (host) for the host-visible buffer, type 1 (device-local) for the device-local one | PASS, every step |
| `0x10` | `blob_types=00000010` | type 4 for all three, `DD_PLACED blob … type=4 host=1` | PASS, every step — the alias still lands at the caller's `0x10000000` |
| `0x02` | `blob_types=00000002` | type 1, not host-visible | `STEP map FAIL the CPU's pointer is 0x7329b47000 (above 4 GiB: no 32-bit code could hold it)` — with no host-visible blob type left, the layer cannot place a map at all |

So `0x10` is "the device-local allocation stays the driver's own memory" (round 106's `ahost`, now one variable
instead of a second layer), and `0x02` is not a variant but a measurement of the layer's contract: a mask that
keeps no `HOST_VISIBLE` type leaves a 32-bit client nowhere to put its pointer.

### What the desk asks now

`~/cbt/r108/desk.sh all` (~12 min, 7 Steam restarts, no prompts) runs the same game with one variable changed at a
time, and judges each run by whether the device is lost *and* whether the title screen actually painted
(`~/cbt/r108/paint.c`: the game's own window, found by `_NET_WM_PID`, sampled on a 64×64 grid — an "alive" that
painted nothing is not a pass; DXVK logs no present count at info level):

| step | change | ALIVE means |
|---|---|---|
| `game` | none (the bundle's own layer) | the reference; should lose |
| `same` | the round-108 layer build, no mask | the build is equivalent to the bundle's; if this survives, nothing below means anything |
| `host` | `XDESK_PLACED_BLOB_TYPES=0x10` | the device-local blob import is the trigger, and the fix is the memory-type policy (set the mask's default, or narrow `buffer_policy`) |
| `gpl` | `dxvk.enableGraphicsPipelineLibrary = False` | graphics pipeline libraries (and the driver's lazy pipeline compile) are where the loss starts |
| `rawssbo` | `dxvk.useRawSsbo = True` | typed SSBO views are |
| `barriers` | `d3v11.relaxedBarriers = True` | D3D11 barrier semantics are |
| `chunk` | `dxvk.maxChunkSize = 4` (4 MB allocations) | a large device-local chunk is — the blob path allocates one AHB per chunk, and a game's chunk is up to 256 MB |

A DXVK knob that turns out to matter is a per-driver quirk (`vendor-wsi/compute-fix` is the same shape and already
gated on this vendorID/deviceID/driverVersion), not a layer change. A mask that survives is the layer's own policy
question, and the honest fix then is a default rather than a variable.

## A Vulkan game's first frame loses the device (round 105)

Under the vendor driver a DXVK game (Townscaper, Steam 1291340, Unity 2020.3, D3D11 through DXVK 3.1) gets as far as
loading its textures. Proton's log then shows the layer doing its job on the game's swapchain —

```
xdesx-ahb: create fmt=37 flags=196 usage=18 dri3=1
xdesx-ahb: attach 2560x1600 depth=24 usage=18 api=1
DD_PLACED unsupported host allocation chain sType=1000129003      (this is has_import()'s AHB import, once per image)
xdesx-ahb: imported swapchain pixmap 2560x1600                    (four times, image count 4)
```

— and about seven seconds later `DxvkSubmissionQueue: Command submission failed: VK_ERROR_DEVICE_LOST`, after which
every thread waits forever: `dxvk-frame`, `dxvk-submit`, `dxvk-queue` and the eight `dxvk-shader` threads are all in
futex_wait with nothing left to wake them. The swapchain this time is the screen: four 2560x1600 AHardwareBuffers of
16 MB each instead of a browser's. The same game ran under this driver at beta.42, and the installed bundle's layer,
compute fix, placed layer and ICD are byte-identical to beta.42's (the tarball's hash is not: it is rebuilt at every
beta, with the manifest's directory token substituted).

Three things are ruled out and must not be re-tested. A present into a window with nothing on screen completes (300
presents, round 103's `--unmapped` — the X server is not what stalls). Nothing in the guest spins after the loss: every
thread is in poll/futex, so this is not a busy loop. And the driver itself reports the loss, which is kgsl's answer —
not the X server's, not the loader's.

What measures it next: `present-probe --size 2560x1600` (the same present without DXVK), the game at a smaller window
(`-screen-width`), the game with the placed-memory layer dropped, the game with DXVK's pipeline compiler on one thread,
and the game on Turnip — all five in round 105's `~/cbt/r105/desk.sh`, which also collects the pass/no-loss verdict,
the shader rewrites the WSI layer made, and the phone's clock at the loss so kgsl's own logcat lines can be found.
The placed layer now prints `blob_bits` on its device line and, under `XDESK_GPU_DIAGNOSTICS`, one `DD_PLACED blob`
line per allocation it backs with an AHardwareBuffer instead of the driver's memory: which allocations the GPU is
given that way is the first thing a device loss asks.

## beta.9 integration

Linux settings select the driver for the next Ubuntu graphical session. The beta enables the Qualcomm choice on Xiaomi xuanyuan running Android 16 with KGSL and a readable vendor HAL. Only a selected graphical session receives the Android system mounts. The packaged guest libraries are unpacked on first use. Apps launched by the session inherit the vendor ICD and X11 WSI. The ARM64 build inputs are in build-runtime.sh. On images with the packaged Chrome Zink libraries, Chrome uses ANGLE/OpenGL and Zink over the selected Qualcomm Vulkan ICD. Other images use ANGLE/Vulkan. The vendor Chrome profile uses software video decode for this beta. Turnip retains the existing Chrome configuration. Use Ubuntu restart after saving work to apply a change immediately.

The earlier isolated Chrome video experiment selected the hardware AV1 decoder through Zink but failed to import the output into Chrome's SharedImage. The direct ANGLE/Vulkan experiment used software decoding. The hardware video path and end-to-end beta.9 menu launch require on-device validation. [CPU, GPU and GBM import probes](probes/README.md)

## Per-process Vulkan selection (P0, based on beta.21)

From an Ubuntu desktop terminal, use `xdesx-gpu-run inherit|vendor|turnip PROGRAM [ARG ...]`.
This starts a fresh process. In a vendor-enabled session the two explicit choices
can run side by side. A Turnip-only session lacks the vendor system mounts and an
explicit vendor request reports an error. Start a vendor-enabled session to use both.
The desktop's saved preference continues to control the default for new applications.

On Xiaomi 15 Ultra, two XCB vkcube processes loaded the Qualcomm HAL and
libvulkan_freedreno respectively. Both rendered changing pixels after resize
and after entering and leaving fullscreen on the 2560×1600 HDMI desktop.
Closing the Turnip window left the Qualcomm window rendering. The launcher
was staged in the running beta.21 Ubuntu session for this test. Application
profiles, Chrome and Steam overrides have not been tested through this launcher.

## Application profiles (beta.22)

Open **Compatibility** from a Linux app's launcher context menu, or open
**Compatibility Profiles** in the Linux application list. Linux desktop entries
use their full desktop-file ID. Steam games use their numeric AppID independently
of the Steam client. For a standard Steam library entry set its Launch Options to
`xdesx-run -- %command%`. A custom compatibility tool can call xdesx-run before
switching HOME/XDG_CONFIG_HOME to its game prefix.

```sh
xdesx-run --app desktop:blender.desktop -- blender
xdesx-run --gpu turnip -- blender
xdesx-run profile show steam:1291340
xdesx-run profile export steam:1291340 Townscaper.toml
xdesx-run profile import Townscaper.toml
xdesx-run profile reset steam:1291340
```

Files are editable in `~/.config/xdesx/profiles/` (or under XDG_CONFIG_HOME).
Phone imports and exports use the authorized `/mnt/phone/Download` folder;
enable phone storage in Linux settings and restart Ubuntu if it is not mounted.
Copying a profile transfers settings. Games, local Proton tools, DLLs and saves
stay in their own locations. Close all instances of a single-instance app before
testing a new selection.

## The loss is DXVK's version, and the driver's extension list is where it comes from (round 114)

Round 110 left three candidates (the second Vulkan device, the pressure-vessel update, Burrow) and a desk step for
each. What settled it instead was a two-line experiment the owner ran by hand: the official DXVK **2.6.2** 32-bit
`d3d11.dll`/`dxgi.dll` in the game directory make Townscaper run on the vendor driver; delete them and Proton's own
DXVK ships the game straight back into `VK_ERROR_DEVICE_LOST`. Same driver, same container, same game, same session —
the only changed component is DXVK. Turnip runs 3.1.1 fine, so this is the vendor stack's reaction to what 3.1 does,
not a DXVK bug.

Two things had to be measured before anything could be masked.

**What the driver offers.** `probes/list-extensions.c`, no layer and no game: `Adreno (TM) 830`, api 1.3.284, driver
0x80320047, **170 extensions**. Among them `VK_EXT_descriptor_buffer` — the round's prime suspect — and the driver
even logs `Unknown struct type … provided to DescriptorBufferProp` while DXVK queries it. That suspect is dead:
DXVK's own log line for the game is `Binding model: Legacy`. Descriptor buffers and descriptor heaps are both
gated on the driver ID (`VK_DRIVER_ID_MESA_*`/NVIDIA/AMD), so on this driver DXVK 3.1 binds descriptors exactly the
way 2.6.2 did.

**What DXVK 3.1 enables that 2.6.2 never used.** DXVK logs its whole feature and extension table at `info` level, so
the game's own Proton log answers this without a guess. Of the extensions the driver offers, the ones 3.1.1 enables
here and 2.6.2 does not know at all:

| extension | what DXVK 3.x does with it |
|---|---|
| `VK_EXT_sample_locations` | disables MSAA on MSAA pipelines: a centered 1×1 sample-location grid per draw |
| `VK_KHR_dynamic_rendering_local_read` | input-attachment reads — **unused here**, it needs `VK_KHR_maintenance10`, which the driver does not offer |
| `VK_KHR_shader_float_controls2` | float-control decorations from the 3.0 (dxbc-spirv) compiler |
| `VK_KHR_shader_subgroup_uniform_control_flow` | subgroup-uniform marks on built-in shaders |
| `VK_EXT_border_color_swizzle` | D3D's border colour on samplers |
| `VK_EXT_present_timing`, `VK_KHR_present_id2`, `VK_KHR_present_wait2`, `VK_{EXT,KHR}_swapchain_maintenance1` | frame pacing and swapchain maintenance in DXVK 3.x's presenter |

Two of these are already measured innocent: `VK_EXT_sample_locations` (below) and `dynamic_rendering_local_read`
(not enabled in practice). The rest are what the desk's mask steps separate.

**The MSAA path, isolated.** `probes/sample-locations-probe.c` needs no window, no Wine and no Steam, so it runs over
SSH: 4× MSAA colour (and, in a second variant, a sample-locations-compatible depth target), dynamic rendering, the
centered grid `vkCmdSetSampleLocationsEXT` per frame, 300 frames. Control, sample locations on, and with depth: all
**PASS** on the vendor driver. So the extension DXVK 3.x picked up for MSAA is not, by itself, what kills the device —
the remaining suspects are the shader-compiler decorations, the border-colour swizzle and the present path, plus
DXVK's own non-extension changes (2.7's resource eviction, 3.1's tiler render-area restriction).

**The fix, and why it lives in this layer.** A client only enables an extension it is told about, so a layer that
stops advertising the broken ones fixes every client that links this driver — no per-game setting, no DXVK shim.
`vendor-extension-mask.patch` does exactly that: `wsi_layer_vkEnumerateDeviceExtensionProperties` drops the names in
`layer::is_masked_device_extension()` for the client's own query (a query for another layer is forwarded untouched),
and nothing else in the layer changes. The list is the 3.1-only set above minus `VK_EXT_sample_locations` (measured
PASS) and minus `VK_KHR_dynamic_rendering_local_read` (unused), and it needs no driver test of its own: this layer's
manifest pins `enable_environment` to the bundle's `vendor.json`, so the layer only ever runs with the vendor ICD.
A build with the patch compiles clean (`cmake`/`ninja`, the four patches applied in order, round 114).

> **Round 115 withdrew that patch, and corrected this section.** Three of the claims above did not survive being
> measured:
>
> * the "170 extensions" figure was the ICD **plus this layer**: the ICD alone offers 160, and the ten that only
>   appear with the layer are the ten presentation/swapchain extensions this layer implements itself
>   (`VK_EXT_present_timing`, `VK_{EXT,KHR}_swapchain_maintenance1`, `VK_KHR_present_id2`, `VK_KHR_present_wait2`,
>   `VK_KHR_present_id`, `VK_KHR_present_wait`, `VK_{EXT,KHR}_present_mode_fifo_latest_ready`,
>   `VK_KHR_swapchain_mutable_format`). Five of the eight names the patch hid are in that group, so a layer in
>   front of this one can hide the name but not the capability: this layer still answers their features as
>   supported.
> * dropping names is not hiding an extension. A client chains the feature struct of every extension it knows and
>   asks for what the driver reported, so with only the names dropped it still requests those features; the
>   round-114 probe measured exactly that (names gone, all seven features still `1`). A mask has to unlink the
>   feature and property structs from `vkGetPhysicalDeviceFeatures2`, `vkGetPhysicalDeviceProperties2` and
>   `vkCreateDevice` as well, and a fix inside this layer has to clear those features in its own query answers.
> * the masks never proved they reached the game: the check that was meant to show the masked names in DXVK's
>   `Enabled extensions` list matched nothing, so every count it printed was vacuously zero (and the desktop's own
>   loader, 1.4.341, ignores `VK_INSTANCE_LAYERS`, which is all the round-114 steps passed).
>
> So the patch is out of the build until a mask step names an extension (`probes/extmask-layer.c` is the
> instrument, `desk.sh m_*` the steps), and the round-115 section below has the measurements.

What it would cost if a mask were proven and kept: the client falls back to the 2.6.2-era path for that extension,
which is exactly the behaviour the game had when it worked. `probes/extmask-layer.c` is the instrument that asks the
question of an already-built stack, without rebuilding the bundle.

Measured on the built layer (aarch64 26.04, lavapipe as the ICD): the client sees **184** device extensions without the
layer and **180** with it, and `comm` of the two lists is exactly the four names of the mask that lavapipe happens to
advertise (`VK_EXT_border_color_swizzle`, `VK_KHR_shader_float_controls2`, `VK_EXT_swapchain_maintenance1`,
`VK_KHR_swapchain_maintenance1`) — nothing else is added or removed. *(That measurement holds for what it measured —
name filtering — but not for hiding an extension; see the correction above.)*

`~/cbt/r114/desk.sh all` (round 114's desk, superseded by `desk.sh`) moved the two game-local DLLs aside for the whole
run (restored by the last step and by the trap) and ran `facts`, `probe`, `ref`, `m_rest`, the four single masks,
`k_defrag`, `k_tiler`, `ctrl262`. Its game results stand as recorded — `ref` LOST at 25 s, `m_sample`/`m_fc2`/`m_bcs`/
`m_present`/`k_defrag`/`k_tiler` LOST, `ctrl262` ALIVE with a 2560x1600 swapchain, `m_rest` unable to create a device
at all — but the masks it applied were name-only, and the round-115 section says what that is worth.

## Hiding an extension takes its features with it, and five of the eight names are this layer's own (round 115)

Round 114 ended with a mask that was never proven to load, a claim that "the driver offers 170 extensions" that
counted this layer's own ten, and a test whose success condition (`DXVK still saw the masked names` = 0) was
vacuously true because the grep matched nothing. Round 115 measured the mechanism itself, without the game.

**Round 114 could not show that its mask ever loaded.** This desktop's loader is 1.4.341, and it ignores
`VK_INSTANCE_LAYERS` (removed in 1.4); a layer has to be named in `VK_LOADER_LAYERS_ENABLE`. Measured both ways on
the vendor ICD: `VK_INSTANCE_LAYERS` → 170 extensions, no `extmask: hiding` line, and the loader's own trace says
`Requested layer "VK_LAYER_XDESX_extmask" failed to load`; with `VK_LOADER_LAYERS_ENABLE` → 162 for eight masked
names plus the layer's one stderr line. Inside Steam's container the loader is older (1.3.239, which still honours
`VK_INSTANCE_LAYERS`), so the round-114 game steps may or may not have had the mask — nothing in their output says,
because the "masked names still enabled = 0" check was computed over a list that the grep never found. `desk.sh`'s
masked steps set both variables, and every game step prints whether the layer's own line reached the game.

**Names are not capabilities.** `probes/mask-probe.c` is a client shaped like DXVK: it chains all seven 3.1-only
feature structs into `vkGetPhysicalDeviceFeatures2`, creates a device asking for whatever came back, and enables
every advertised extension.

| run | extensions | the seven features | `vkCreateDevice` |
|---|---|---|---|
| no mask | 170 | all `1` | `VK_SUCCESS` |
| round 114's layer, 8 names masked | 162 | **all `1`** | `VK_SUCCESS` |
| this round's layer, 8 names masked, WSI layer on | 162 | the three ICD-owned ones `0`, the five present ones `1` | `VK_SUCCESS` |
| this round's layer, 8 names masked, `DISABLE_WSI_LAYER=1` | 157 | all `0` | `VK_SUCCESS` |

So round 114's mask removed the names and left every capability in place — a client that asks for what the driver
reports still asks for all of it. Hiding an extension means three things, and `probes/extmask-layer.c` now does all
three: drop the name from `vkEnumerateDeviceExtensionProperties`, unlink the extension's feature and property structs
from `vkGetPhysicalDeviceFeatures2`, `vkGetPhysicalDeviceProperties2` (both spellings, core and `KHR`) and from
`vkCreateDevice`'s chain, and answer the properties query as if the struct were absent.

**Five of the eight names belong to this layer, not to the driver.** `desk.sh facts` prints both lists: the ICD alone
advertises **160** device extensions, and with this layer in front of it **170** — the ten it implements itself are
`VK_EXT_present_timing`, `VK_{EXT,KHR}_swapchain_maintenance1`, `VK_KHR_present_id`, `VK_KHR_present_id2`,
`VK_KHR_present_wait`, `VK_KHR_present_wait2`, `VK_{EXT,KHR}_present_mode_fifo_latest_ready` and
`VK_KHR_swapchain_mutable_format`. Five of the eight names round 114 masked are in that group. A layer in front of
this one can hide a name but not the capability, because `populate_supported_layer_features` answers those features
from the layer's own implementation — which is exactly what the third row above shows.

**The device-creation failure of round 114's `m_rest` is not reproduced.** With eight names masked, a DXVK-shaped
client that requests `VK_KHR_shader_float_controls2`, `VK_KHR_shader_subgroup_uniform_control_flow`,
`VK_EXT_border_color_swizzle`, `VK_EXT_present_timing`, `VK_KHR_present_id2`, `VK_KHR_present_wait2` and
`VK_EXT_swapchain_maintenance1` as `VK_TRUE` creates a device on this driver (rows 2 and 3). The r114 failure needs
something DXVK does beyond that (its full request set, its queue families), and it stays an open question; what is
certain is that the mask that produced it was not hiding anything.

**The vendor-layer patch is withdrawn.** `vendor-extension-mask.patch` dropped names only, so in this stack it would
have shipped the second row of that table: every client told an extension is absent while the layer keeps reporting
its features as supported, for eight extensions and without a proven trigger. Its removal is one line in
`build-runtime.sh`. A fix inside this layer has to do the same three things the probe does — the name filter it
already had, plus clearing the masked features in its own `populate_supported_layer_features`/`post_query` answers,
plus unlinking the structs in `wsi_layer_vkCreateDevice` the way `clear_unsupported_polygon_mode` already does for
one Mali feature. That is worth writing when a desk step names an extension, and not before.

**`desk.sh` (this round's desk, ~15 min, one Steam restart per step, no prompts)** moves the two game-local DLLs
aside for the whole run (restored by `ctrl262` and by the trap), and:

| step | question |
|---|---|
| `facts` | the session, both DXVKs, the extension lists (ICD alone vs ICD+layer), and who offers each 3.1-only name |
| `verify` | the three rows above, headless — the mask layer's own correctness, before 15 minutes of game steps |
| `ref` | 3.1.1, nothing masked — should be LOST at ~20 s |
| `m_all` | all eight names masked. ALIVE ⇒ an extension is the trigger and the next round bisects it; LOST ⇒ none is |
| `m_suc` / `m_swm` | `VK_KHR_shader_subgroup_uniform_control_flow` alone; both `swapchain_maintenance1` names alone |
| `m_sample` / `m_fc2` / `m_bcs` | the round-114 singles, now with a mask that loads |
| `k_layout` | `DXVK_CONFIG="dxvk.enableUnifiedImageLayouts = False"` — 3.x's image-layout model (it also changes the opportunistic paths a driver without `VK_KHR_unified_image_layouts` takes) |
| `k_comp` | `dxvk.numCompilerThreads = 1;d3d11.maxFeatureLevel = 11_0` — 3.x's new (dxbc-spirv) compiler |
| `k_lat` | `dxvk.latencySleep = False` — 3.x's frame-pacing sleep |
| `k_debug` | `DXVK_LOG_LEVEL=debug`: the last 400 kB before the loss is kept as `<step>.tail.txt` |
| `ctrl262` | the two DLLs back: 2.6.2, the control that must be ALIVE with a 2560x1600 swapchain |

A step is judged from DXVK's own log — `VK_ERROR_DEVICE_LOST`, the swapchain's buffer size out of
`Presenter: Actual swapchain properties`, and `InitializeEngineGraphics failed` for a device that was refused (that
one is not a loss, and round 114 scored it ALIVE), plus the title screen's non-black share. `desk.sh all` runs
`facts`, `verify`, `ref`, `m_all`, and only if `m_all` is not healthy the three remaining masks and the four switches,
then `ctrl262`.

## DXVK itself, version by version: the ladder, the switches, and the SPIR-V diff (round 116)

Round 115 closed the extension axis and the two DXVK 3.x switches it could test (unified image layouts, one compiler
thread at feature level 11_0, latency sleep): the device still died at 21–23 s, with a mask that provably hid the
eight 3.1-only names. DXVK 2.6.2, the game's own DLLs, runs. So the difference is inside DXVK between 2.6.2 and
3.1.1, and the largest change in that range is 3.0's new shader compiler: `dxbc-spirv` replaced the GLSL generator,
and the x32 `d3d11.dll` grew from 4.9 MB (2.7.1) to 8.1 MB (3.0) when it did.

**There is no option that selects the old compiler**, so the version is the only switch for that axis. Read out of
`src/dxvk/dxvk_options.cpp` and `src/d3d11/d3d11_options.cpp` at v3.1.1, the keys that change what the new compiler
*emits* (as opposed to how DXVK uses the API) are `d3d11.maxFeatureLevel`, `dxvk.lowerSinCos`,
`d3d11.forceSampleRateShading`, `d3d11.relaxedBarriers`/`relaxedGraphicsBarriers` and `d3d11.maxTessFactor`.
`dxvk.numCompilerThreads`, `dxvk.enableUnifiedImageLayouts`, `dxvk.enableImplicitResolves`, `dxvk.tilerMode` and
`dxvk.enableDescriptor{Buffer,Heap}` do not, and `dxvk.useRawSsbo` is declared but read nowhere in 3.1.1. The three
worth a game step are the first three, and `desk.sh` runs them against the first version that loses the device.

**`dxvk-releases.sh` (host script, no adb)** stages the official releases: it downloads `dxvk-<v>.tar.gz` from the
project's GitHub releases, takes `x32/d3d11.dll` and `x32/dxgi.dll`, copies them to the guest as
`~/cbt/r116/dxvk-<v>/`, hashes both ends and writes `~/cbt/r116/versions.txt`. The x32 pair it stages for 2.6.2
hashes to `858d1a84…`/`67d7ca4a…`, which is byte for byte what the game directory held when round 116 started: the
game's "DXVK 2.6.2" is an official release build, so a staged release is the same kind of artifact as the control.

**`desk.sh`** replaces round 115's. One step per release, the DLLs copied into the game directory and hashed there,
verdict ALIVE/LOST/DEAD from DXVK's log plus the paint probe:

| step | question |
|---|---|
| `ll` / `facts` | the staged releases with hashes; the session, Proton's DXVK, the game directory as found |
| `d2_6_2` | official DXVK 2.6.2 staged by the script — the staging proof and the control |
| `ladder` | 2.7 → 2.7.1 → 3.0 → 3.0.1 → 3.0.2 → 3.1 → 3.1.1, stopping at the first version that loses the device |
| `k_lvl11` / `k_sincos` / `k_srs` | that first bad version + `d3d11.maxFeatureLevel = 11_0` / `dxvk.lowerSinCos = True` / `d3d11.forceSampleRateShading = True` |
| `spv_<v>` | that version with `DXVK_SHADER_DUMP_PATH`, i.e. the SPIR-V it generated in the seconds before the loss |
| `ctrl262` | the game's own DLLs back (2.6.2) — must be ALIVE |

Three things about the verdict changed, and the first is a bug fix: round 115 judged the swapchain from the live
log while Wine's stdout is block-buffered, so runs that did have a 2560×1600 swapchain were filed as "no swapchain".
Everything is now read from the saved log after the game is gone. A step whose loaded DXVK version is not the one that
was staged is reported as **MISMATCH** instead of being scored — a release build prints its tag exactly, Proton's fork
prints `v3.1.1-235-g<hash>-GE-Proton`, so a DLL override that did not take cannot pass as the version it was meant to
be. Steam is restarted only when the step changes its environment: version steps only change files, which is read at
launch.

**`spirv-dump-diff.py`** names the differing construct. Two dumps cannot be compared module by module (2.6.2 names a
module by DXVK's shader key, 3.x by a debug name, and the two compilers write different words for the same shader),
but they can be compared by vocabulary: which opcodes, which `GLSL.std.450` extended instructions, which capabilities
and extensions occur at all, and in how many modules. What appears on one side only is a short list, and each entry is
a construct the vendor compiler could be mishandling.

The pieces stay honest about what they are: none of this is a fix, and none of it is worth writing a rewriter for
before the ladder says which version breaks and the diff names a construct. The round-115 method (`compute-fix`) is
the shape such a rewriter would take — `wsi_layer_vkCreateShaderModule` and `wsi_layer_vkCreateGraphicsPipelines`
already swap module code for a rewritten copy when the quirk flag is set, and `bitfield-lower.inc` is the smallest
example of doing it at the word level.

## DXVK 2.7 refuses this driver before it renders, and 2.6.2 says why in one line (round 120)

Round 116's ladder stopped at the first rung that did not survive, which was **2.7**, and filed it as "the game ended
at 18 s with no device loss and no picture". That verdict was true and useless: the run's own Proton log has the
reason, and it is not a device that was lost.

```
info:  Found device: Adreno (TM) 830 (Qualcomm Technologies Inc. Adreno Vulkan Driver 0.800.71)
info:    Skipping: Device does not support required feature 'khrPipelineLibrary' (extension: VK_KHR_pipeline_library)
warn:  DXVK: No adapters found. Please check your device filter settings and Vulkan drivers. A Vulkan 1.3 capable setup is required.
err:   Failed to initialize DXVK.
err:   D3D11CreateDevice: Failed to create a DXGI factory
```

Unity then says `d3d11: failed to create factory (80004005)`, tries once more, and dies in `dxgi.dll` — an access
violation at `dxgi.dll+0xdcfd8` (2.7) / `+0xdd498` (2.7.1) in that process (`dxgi.dll` mapped at `0x76EE0000`) reading
address `0x10`, i.e. a four-valued object pointer (`cmp dword [edi+0Ch], 14h` with `EDI=0x4`) dereferenced after
DXVK's own factory call had already failed. All three crash reports of the run (`Crashes/Crash_2026-12-11_*`) are the
same fault. It is a secondary fault: no device existed, so there was nothing to paint and nothing to compile — which
is also why the SPIR-V dump that round 116 ran on 2.7 wrote **0 modules**.

**Where the requirement comes from.** 2.7 turned DXVK's advisory feature list into a hard adapter filter and put
`VK_KHR_pipeline_library` on it:

| version | `src/dxvk/dxvk_device_info.cpp` | what happens on a driver without GPL |
|---|---|---|
| 2.6.2 | no such requirement; `dxvk_state_cache.*` present, log says `DXVK: Graphics pipeline libraries not supported` | runs, caches pipelines in the state cache |
| **2.7 / 2.7.1** | `ENABLE_EXT(khrPipelineLibrary, true)` | device **rejected**: "No adapters found" |
| 3.0 / 3.1 / 3.1.1 / 3.2 | `ENABLE_EXT(khrPipelineLibrary, false)` | runs; the state cache is gone, pipelines are compiled outright |

The 2.7 release notes describe both halves without naming this one: `VK_KHR_maintenance5` became required, "Vulkan
devices that lack the required feature support to run DXVK will no longer be listed as DXGI / D3D9 adapters", and the
legacy pipeline **state cache was removed** ("largely unused since `VK_EXT_graphics_pipeline_library` in DXVK 2.0") —
so on a driver without GPL, 2.7 removed the fallback and then required GPL. 3.0 relaxed the requirement again; there
is no release between 2.6.2 and 3.0 other than 2.7 and 2.7.1.

**What the driver offers** (`probes/list-extensions`, `DISABLE_WSI_LAYER=1`, and the same query through the layer):
160 device extensions, and **neither `VK_KHR_pipeline_library` nor `VK_EXT_graphics_pipeline_library`**. Every other
name the 2.7 and 3.1.1 requirement lists ask for is there (`VK_KHR_maintenance5`, `VK_KHR_maintenance6`,
`VK_EXT_depth_clip_enable`, `VK_KHR_load_store_op_none`, `VK_EXT_robustness2`, `VK_KHR_swapchain`), and DXVK's own
ordered walk stops at `khrPipelineLibrary` — everything required before it in that list passed, including
`khrMaintenance5`. The Adreno driver binary carries both GPL name strings but does not advertise either, and the ICD
forwards the driver's own list: the 160 extensions it reports are all among the 194 `VK_*` name strings in
`vulkan.adreno.so`, and the difference is instance-level names plus the extensions the driver keeps for itself (ray
tracing, cooperative matrix, `VK_KHR_maintenance7`, GPL). This is the driver's answer, not a filter of this layer's.

**So there is no vendor-layer fix for 2.7** and none is written: a layer cannot make a driver link pipeline libraries,
and advertising the name without the capability would move the failure into `vkCreateGraphicsPipelines`. The useful
conclusion is about the ladder, not the layer: **2.7.x is unusable on this driver by construction, and it says nothing
about the device loss.** The 20 s loss is a DXVK 3.x behaviour, and the rungs that can measure it are 3.0 and up —
which round 116 never reached, because its rule stopped the walk at 2.7's no-adapter crash.

**`desk.sh` (this round's desk, ~15 min, one Steam restart per environment variant)** therefore classifies every rung
instead of stopping, and only a real `VK_ERROR_DEVICE_LOST` ends the walk:

| verdict | mean, read from the saved log |
|---|---|
| `ALIVE` | no loss, a picture |
| `LOST` | `VK_ERROR_DEVICE_LOST` — the axis this stream is about |
| `NODEV` | found the device and refused it; the log names the requirement that did it |
| `DEAD` | `InitializeEngineGraphics failed` |
| `EXITED` | process gone, no loss, no picture (Unity's `failed to create factory` is called out) |
| `MISMATCH` | the staged DLL did not load; the step measured nothing |

Steps: `facts` (session, Proton's DXVK, GPL support as `vulkaninfo` reports it, staged hashes), `ll`, `d2_6_2`, then
`ladder` over `2.7 … 3.1.1 3.2 3.2.1` — 3.2.1 is newer than Proton's 3.1.1, so it also answers "did upstream fix it".
Each step's file now carries the adapter-selection block, the driver's own answer for
`VK_KHR_pipeline_library`/`VK_EXT_graphics_pipeline_library`/`VK_KHR_maintenance5`, the placed layer's
`DD_PLACED device active` and blob histogram, and for a loss **the 40 log lines before the first
`VK_ERROR_DEVICE_LOST`**. `dbg_<v>` runs a version with `DXVK_LOG_LEVEL=debug` and `VK_LOADER_DEBUG=error` and keeps
the requirement walk plus the last 200 lines; `spv_<v>` dumps where a device existed.

The dump needed one real fix: `DXVK_SHADER_DUMP_PATH` is written through `str::topath()`, which in a Windows build is
only a UTF-16 conversion — a `/home/...` path is not translated, and NT reads a leading separator as the current
drive's root (`C:\home\...`, which does not exist). The prefix has `z: -> /`, so the desk passes
`Z:\home\xdesk\cbt\r120\dump\spv-<v>`, and it dumps the control (2.6.2) first in the same run: a canary, so "0
modules with a device present" can be told from "0 modules because there was no device".

`linux/check/vendor-wsi-check.sh` is this area's acceptance script and needs no window: the vendor session, the
extensions DXVK 3.x requires by name (a missing one is a device it refuses), graphics pipeline libraries as a
**NOTE** because their absence is this round's finding, `VK_KHR_swapchain` through the layer, the four verdict cases
run against `classify_step()` directly, the prefix's `z:` drive, and the game directory's DLL pair. On the phone it
passes; a copy with one requirement name changed fails with exit 1, so the check can fail.

## The 3.0 SPIR-V does not lose the device — 58 modules, alone and as a set (round 121)

Round 120's ladder says every 3.x loses the device and 2.6.2 does not, and 3.0 is the rung where DXVK replaced its
DXBC→SPIR-V compiler. This round asks the narrow question that follows from it: is it the *shaders*? The dumps of
both versions are the same 58 D3D shaders (`~/cbt/r120/dump/spv-2.6.2`, `spv-3.0`), each `.spv` beside the `.dxbc`
it came from, so the shaders can be paired one to one and each pair run on the driver.

**The pairing.** sha1 of the `.dxbc` names the same D3D bytecode in both dumps: 58 unique on each side, **58 pairs,
0 unpaired**, 30 vertex and 28 fragment. `spirv-dump-diff.py --pair` then asks, per pair, which opcodes,
decorations, capabilities and extensions one side's module has and its twin does not:

```
$ spirv-dump-diff.py --pair dump/spv-2.6.2 dump/spv-3.0
58 pair(s) by DXBC input, 0 module(s) unpaired

capability: only 3.0 (pairs)      only 2.6.2
  FloatControls2            58     ImageQuery            58
  RoundingModeRTE           58     SignedZeroInfNan      58
  PhysicalStorageBuffer…    58     ClipDistance          30
  Int16                     31     CullDistance          30
  RuntimeDescriptorArray    31     DrawParameters        30
extension: SPV_KHR_float_controls2  58
decoration: Component 58, Block 2, Offset 2        NoContraction 57, ArrayStride 49, Index 28
opcode: ExecutionModeId 58, FSub 44, FunctionParameter 32, ReturnValue 32,
        BitFieldUExtract 31, InBoundsAccessChain 31, TypeRuntimeArray 31, UConvert 31,
        FOrdGreaterThan 13, IsNan 11 …             TypeArray 58, VectorShuffle 53, CompositeInsert 45
```

All 58 modules on both sides pass `spirv-val --target-env vulkan1.3`, so nothing here is an illegal module: every
suspect is a construct the driver accepts and compiles.

**The instrument.** `probes/spirv-run.c` runs a dumped module (or a list of pairs) in a real Vulkan pipeline and
says whether the device survived. It reflects what the module expects — descriptor set layouts from its own
`DescriptorSet`/`Binding` decorations, a push-constant range from its push-constant variable, vertex attributes from
its `Input` locations — and binds the data a game would have: 64 KiB buffers of small finite floats, a 64×64
texture, a sampler heap of `--heap` entries (64 by default), an index from `--index` in the push constants, and
`--bound N` to leave all but the first N heap entries unwritten. `probes/shader-set.py` derives the inputs from the
dump: a vertex stub per distinct fragment input signature (a fragment module alone needs something that writes the
varyings it reads), a batch list of one pipeline per module, and `links` for every vertex/fragment pair whose
interface actually matches — 232 of them here, of which the tightest 19 are used as the game's own links.

**What was measured** (vendor ICD, Adreno 830, driver `0x80320047`, over SSH, no display):

| shape | 3.0 | 2.6.2 |
|---|---|---|
| 58 modules, one process each, 2560×1600, 60 frames | 58 PASS | 58 PASS |
| 58 pipelines in ONE device, 8 compiler threads, draws interleaved with compiles, 200 frames | PASS | PASS |
| same, 1000 frames (58 000 full-screen frames) | PASS | — |
| 19 real vertex+fragment links, 8 threads, 600 frames | PASS | PASS (60 frames) |
| sampler heap 64 / 256 / 1024, index at the top of the heap | PASS | — |
| heap of 64 with only 2 entries written, index 40 and 63 | PASS | — |
| control: a vertex stub that does not write the fragment's varyings | FAIL, exit 2, the driver's own `input … not declared in output from previous stage` | — |

The instrument can fail, and it reports what the driver said. The LOST path was exercised too — by a probe artifact:
a single submission carrying 3000 full-screen draws hangs the GPU in *both* versions (watchdog, `VK_ERROR_DEVICE_LOST`
at submit), which is why the probe submits and waits once per frame, the shape a game has.

**Ranking the suspects, and what each one got.** `PhysicalStorageBufferAddresses` + `OpMemoryModel
PhysicalStorageBuffer64` in all 58 modules with no physical pointer anywhere (the device was created with
`bufferDeviceAddress` and `vulkanMemoryModel` on, as DXVK 3 does); `FloatControls2`/`RoundingModeRTE`/
`DenormFlushToZero` with `OpExecutionModeId … FPFastMathDefault` (the driver's pipeline compiler accepts all 58);
`RuntimeDescriptorArray` with a dynamic, 16-bit-truncated index through `OpBitFieldUExtract` + two `OpUConvert`s into
a partially bound sampler heap (31 modules, exercised at 64…1024 entries and with unwritten entries);
`OpInBoundsAccessChain` (the only variant 3.0 emits; an out-of-bounds index would be undefined behaviour, and the game
cannot produce one on a driver that works); the packed varyings (`Component 0`/`2` at one location — the 19 real links
write exactly those); and helper functions (`OpFunctionParameter`/`OpReturnValue` in 32 modules). Every one of them is
inside a pipeline that was created and drawn, repeatedly, on this driver — and the device survived.

**So nothing ships.** There is no proven rewrite, and the round's conclusion is a negative one that is worth writing
down: *DXVK 3.0's SPIR-V is not what loses the device on this driver*. What the shaders do at draw time is not the
difference; the difference is in what 3.x asks of the device around them. The one axis this instrument cannot reach is
the game's own overlap of driver-side work with its rendering, and it can be reached from the game instead:
`DXVK_CONFIG="dxvk.numCompilerThreads = 1"` (3.x otherwise uses eight). If the loss disappears with one compiler thread,
it is a driver race between pipeline compilation and submission, and no layer can fix it — the report to the driver
vendor is the pipeline state plus the module set, not a shipped workaround.

`spirv-run --selftest` needs no files (a full-screen triangle and a constant colour are built in), so
`linux/check/vendor-wsi-check.sh` uses it to prove the instrument answers on any host.

## What differs for the game since it worked, and the two questions that separate it (round 110)

Round 108 left the loss inside the game's own work and named the one thing no probe exercises: the game creates
**two Vulkan devices in one process** (DXVK render + Unity's Media Foundation D3D11 video-decode device), and the
placed layer activates on both. Round 110 built the exact list of what differs for this game's process between
12-10 18:05 (beta.42, the run that worked) and now, by reading the APK history, Steam's own logs and the guest's
files rather than trusting earlier rounds:

| piece | since 12-10 18:05 | where it lives |
|---|---|---|
| Steam client | **unchanged** (version 1796769581, bins Dec 10 15:09) | `Steam/package/`, `logs/bootstrap_log.txt` |
| DroidDeck-Proton 11-14.2 | **unchanged** (1796021740, Dec 10 17:55) | `compatibilitytools.d/`, its `version` |
| FEX (bundled in Proton) + FEX rootfs | **unchanged** (`MaxInst: 500`; rootfs `fex-rootfs/Ubuntu_24_04` image-date Aug 12) | `files/share/fex-emu/`, `/usr/share/guestos/fex-mesa` |
| the four vendor binaries (WSI layer, compute fix, placed layer, ICD) | WSI/compute/ICD **byte-identical** to beta.42 (82110d18 / 11d1afe0 / 3f055315); the placed layer d2251221 → 7df677de is round 105+108's *diagnostics only* (the `DD_PLACED blob` lines and the `XDESK_PLACED_BLOB_TYPES` mask, both inert unless asked) | `~/.local/share/Steam/logs`, the bundle's sha256 |
| pressure-vessel runtime | **changed 12-10 23:00**: platform 4.0.20261021 → **4.0.20261110**, pressure-vessel 0.20261110.0; the old platform directory survives empty | `SteamLinuxRuntime_4-arm64/VERSIONS.txt` |
| Burrow | **changed** b15e791 (beta.42) → a619f9e (now), the one code delta in the game's own process | `lorie-app/src/main/jniLibs/burrow.lock` |
| lorie X server, Mesa | the X server changed (MIT-SHM work, the present revert); Mesa xdesk15→22 is GL-only and never loads in a DXVK process | the tree diff |

So the vendor Vulkan stack is byte-identical to the run that worked, and the only *changed* things in the game's
path are **Burrow**, the **pressure-vessel runtime**, and the **X server** — of which the X server and Mesa are
already ruled out (present works, DXVK never opens libgallium). Ranked by what fits "a userspace-decided device loss
that only the real game triggers" (no kgsl fault in logcat, so the driver's own code gave up, not the kernel):

1. **The Media Foundation second device sharing the placed layer.** The game is the only client with two Vulkan
   devices in one process; both activate the placed layer, both can place-map into the same <4 GB region. The loss
   is silent corruption or a cross-device sync the kernel never faults on — exactly this shape. `desk.sh mfoff`
   (`WINEDLLOVERRIDES=mfplat,mfreadwrite,mferror=d`) removes the second device and counts how many `DD_PLACED device
   active` lines remain.
2. **The 23:00 pressure-vessel update.** The only thing that changed inside the container between the run that worked
   and every run since. Round 107's probes pass inside the container, but they are one device, no shaders. `desk.sh
   nopv` runs the same Proton with no container *and* the placed layer kept (round 108's nopv had none, so it
   re-measured the old map failure, not the container).
3. **Burrow.** Can't be A/B'd without an install; round 106 measured the dma-buf path correct, but it is the only
   changed code in the process. If `mfoff` and `nopv` both still lose, Burrow is what is left.
4. The device-local blob (type 1) is **measured false as the whole cause** — round 108's `0x10` run painted 100 % and
   still lost — but it does change the first frame (0 % paint on 0x12, 100 % on 0x10).

`~/cbt/r110/desk.sh all` runs `facts game mfoff nopv fossiloff` in one pass (~10 min, no prompts), each game step
judged LOST/ALIVE *and* by the title screen's non-black share, and each records how many Vulkan devices the process
made and every placed map a variant layer logs (a two-device collision shows as two maps at the same alias). A clear
verdict from `mfoff` or `nopv` is the fix's layer; without one, Burrow is the only remaining changed component.

## The sampler heap is not it either: 18 million update-after-bind writes, no device loss (round 123)

Round 121 paired the two dumps and found the one construct 3.x has and 2.6.2 does not that reaches the driver
*twice*: every d3d11 fragment shader of the game samples through a runtime array of samplers, indexed by a 16-bit
field of the push data. 121 tested that statically — a heap bound once, a draw with an index — and the device
survived. What it did not test is what DXVK 3.x actually does with that heap: it keeps writing into it from the CPU
while the frames that index it are still on the GPU. This round does that.

**What 3.x does, from its own source.** `DxvkSamplerDescriptorHeap` holds one descriptor set of `MaxSamplerCount =
2048` sampler entries (`src/dxvk/dxvk_sampler.h`), created with `VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT |
UPDATE_UNUSED_WHILE_PENDING | PARTIALLY_BOUND` out of a `VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT` pool
(`src/dxvk/dxvk_sampler.cpp`, the `!canUseDescriptorHeap() && !canUseDescriptorBuffer()` path). It is set **0,
binding 0** of every pipeline layout — `DxvkPipelineBindings::buildDescriptorSetLayouts` starts the shader's own
sets at `baseSetIndex = 1` when the layout uses the heap — and `DxvkSamplerPool::createSampler()` writes a new entry
with `vkUpdateDescriptorSets` the moment a draw asks for a sampler that is not in the pool, which is the middle of
frame *n* while frames *n-1* and *n-2* are still executing. Slots are recycled through an LRU list, so an entry is
only overwritten when nothing references it.

**What the game log says.** Every 3.x rung of round 120's ladder prints `Binding model: Legacy` — this driver has
neither `VK_EXT_descriptor_heap` (`descriptorHeap : 0`) nor `VK_EXT_descriptor_buffer`, so the sampler heap, not
the descriptor heap extension, is what runs. 2.6.2 has no heap at all: fixed sampler bindings at 16/17 and a bit
mask. The two versions of the same fragment shader are four instructions apart in how they pick a sampler.

**What the driver offers** (vulkaninfo, vendor ICD over SSH): `maxPerStageDescriptorUpdateAfterBindSamplers =
16777216`, `maxDescriptorSetUpdateAfterBindSamplers = 16777216`, and every `descriptorBinding*UpdateAfterBind`
feature, `descriptorBindingPartiallyBound`, `descriptorBindingUpdateUnusedWhilePending`, `runtimeDescriptorArray`,
`robustBufferAccess2` and `nullDescriptor` are `true`. Nothing DXVK asks for here is a limit and nothing is a
feature the driver only half has.

**What was measured.** `spirv-run --churn` (`probes/README.md`) is the game's own fragment module, the game's own
heap shape, and this update pattern, on the vendor ICD over SSH, offscreen:

| shape | frames | heap writes | samplers | verdict |
|---|---|---|---|---|
| one pair, heap 2048, 1 update / 8 draws / frame, 2 in flight, 60 s | 414 264 | 414 264 | 414 264 | PASS |
| heap 64 (aggressive recycling), 8 updates / 16 draws / frame, 2 in flight, 45 s | 286 864 | 2 294 912 | 2 294 912 | PASS |
| heap 2048, 16 updates / 32 draws / frame, 3 in flight, 45 s | 663 253 | 10 612 048 | 10 612 048 | PASS |
| **19 real pairs, one shared heap set, different pipeline each frame, 8 compile threads, 120 s** | 1 156 204 | 4 624 816 | 4 624 816 | PASS |
| one pair, a descriptor pool per draw (4 pools × 1024 sets, reset on completion), 120 s | 1 455 102 | — | 11 640 816 sets | PASS |
| the game's rate: 60 fps, 2 in flight, 1920×1200, 120 s | 7 200 | 14 400 | 14 400 | PASS |
| **19 real pairs, one shared heap, a pool per draw (8 sets/frame), 8 compile threads, 5 min** | 3 623 315 | 14 493 260 | 28 986 520 sets | PASS |
| static heap 2048, only 4 entries ever written, index 2000 (partially bound read), 600 frames | 600 | — | — | PASS |

About 32 million update-after-bind sampler writes, 32 million sampler objects, 7.6 million frames and 40.6 million
per-draw descriptor sets, one device each, no loss, no `driver:` message. The probe can still fail — round 121's
mismatched stub is the negative control, and the churn path returns LOST on a fence that never signals.

**What this rules out.** The sampler heap as a *dynamic* mechanism: writes while the set is bound to running
command buffers, recycling of entries, partially bound reads, one heap shared by nineteen pipeline layouts, and the
3.x descriptor-pool rotation with its resets. None of them takes this driver down, at a rate thousands of times the
game's own.

**What it does not reach.** (1) The swapchain: the game's draws land in AHB-imported images through the WSI layer,
and DXVK 3.x's own blitter is a heap user too; no probe over SSH has a display, so that path is untested here.
(2) The game's pipeline state — MSAA 4×, several render targets and depth at once (round 114 tested MSAA and sample
locations standalone only). (3) The compiler/submission overlap (round 105's `dxvk.numCompilerThreads = 1` still
lost). A device that dies inside `vkQueueSubmit` after 20 s of painting needs one of those three, or a DXVK-side
state dump the owner would have to approve.

**The one game step this round adds.** `desk.sh k_desc` puts 3.1.1 back with
`DXVK_CONFIG="dxvk.enableDescriptorHeap = Disabled, dxvk.enableDescriptorBuffer = Disabled"`. They are the only
3.x settings that name a descriptor model at all (`dxvk_options.cpp`), each is a Tristate that only picks between
the two extensions and the legacy heap, and this driver has neither extension — so the step is the proof that no
config key can take the sampler heap away, not a shot at a fix. Expected: `Binding model: Legacy` in the log and
the same loss at the same place.

```sh
nohup bash ~/cbt/r123/desk.sh k_desc > ~/cbt/r123/k_desc.log 2>&1 &   # last line: done
tail -f ~/cbt/r123/k_desc.log
```

`~/cbt/r123/desk.sh` is this directory's `desk.sh`; it takes the game's own DLLs aside, puts them back in `ctrl262`
and again in its exit trap.

## Round 125: the layer's own presentation extensions get a switch, and a probe that asks them directly

Round 115 measured that ten of the 170 device extensions a Vulkan client sees here are implemented by this layer, not
by the ICD, and that a mask above the layer can drop their *names* while their *features* stay `TRUE` because
`populate_supported_layer_features` answers them from the layer itself. Five of the eight 3.1-only extensions that
round masked are in that group: `VK_KHR_present_id`, `VK_KHR_present_wait`, `VK_KHR_present_id2`,
`VK_KHR_present_wait2`, `VK_{KHR,EXT}_swapchain_maintenance1`, and `VK_EXT_present_timing`. Rounds 121 and 123 cleared
the shaders and the descriptor heap, so these are the last thing that differs between DXVK 2.6.2 (ALIVE) and DXVK 3.x
(LOST ~20 s in), and the one axis whose *capability* had never been taken away.

**What DXVK 3.1.1 does with them, read from its own source** (v3.1.1, `src/dxvk`):

| fact | where |
|---|---|
| chains `VkSwapchainPresentFenceInfoKHR` and `VkSwapchainPresentModeInfoKHR` into **every** present when maintenance1 is supported, then keeps a `VkFence` per swapchain image | `dxvk_presenter.cpp:44`, `:189`, `:221` |
| waits that fence right before it reuses the slot (`waitForSwapchainFence`), i.e. the image-free signal is the fence | `dxvk_presenter.cpp:267` |
| chains `VkPresentIdKHR` on every present and runs `vkWaitForPresentKHR` from its own `dxvk-frame` thread, with **no timeout** | `dxvk_presenter.cpp:251`, `:1339` |
| **prefers the version 1 pair**: if `presentId` is supported it clears `presentId2`/`presentWait2` — "the newer ones cause issues with external layers" | `dxvk_device_info.cpp:604` |
| enables an extension only when its feature is supported (`featureEnabled = featureSupported`, then the extension) | `dxvk_device_info.cpp:640` |
| the version 2 pair is opt-in per swapchain (`VK_SWAPCHAIN_CREATE_PRESENT_{ID,WAIT}_2_BIT_KHR`), gated by `VkSurfaceCapabilitiesPresent{Id,Wait}2KHR` | `dxvk_presenter.cpp:764`, `:875` |
| **no `dxvk.conf` key names any of this**: the descriptor keys, `dxvk.latencySleep`, `dxvk.tearFree` and the rest change what DXVK does with the API, not whether it uses the extension | `dxvk.conf`, `dxvk_options.cpp` |

So the switch has to be in the layer, and it has to cover the version 1 pair as well as version 2 — DXVK will use
version 1 here, which is the pair this round's brief named only in its version 2 spelling.

**The switch.** `presentation-switch.patch` adds `layer/xdesx-presentation.hpp` and a call to it from
`features::post_query` (the same place that already answers these features) and from the X11
`get_surface_capabilities` that reports the version 2 support. `XDESK_WSI_HIDE_EXT` is a comma-separated list:

| token | answers as absent |
|---|---|
| `present_wait` | `VkPhysicalDevicePresentIdFeaturesKHR.presentId`, `VkPhysicalDevicePresentWaitFeaturesKHR.presentWait` |
| `present_wait2` | `presentId2`, `presentWait2`, and `VkSurfaceCapabilitiesPresent{Id,Wait}2KHR` |
| `swapchain_maintenance1` | `swapchainMaintenance1` (the KHR and EXT feature structs are the same shape) |
| `present_timing` | `presentTiming`, `presentAtAbsoluteTime`, `presentAtRelativeTime` |
| `all` | all four |

Each instance prints one line to stderr - `xdesx-wsi: XDESK_WSI_HIDE_EXT=... hides present_wait:1 ...` - which is the
only proof the switch reached the process that lost the device (round 115's lesson about masks that never loaded).
The extension *names* still come from the layer manifest, which the loader reads rather than the layer; that is
exactly why round 115's mask could not remove the capability, and why this switch removes the capability instead. A
client that reads features before enabling anything - DXVK does - therefore never enables the extension at all.

**The probe does the same question without Steam.** `probes/present-probe.c` already made DXVK's presents; it now
also runs them pipelined (`--inflight N`, the fence of a slot waited when the slot is reused), for a time limit
(`--seconds N`), with either present id version (`--id2`), without present id (`--no-wait`) and without the present
fence (`--no-maintenance`), and `--features` prints the six feature structs and exits - no window needed, which is
how the switch is read over SSH. Exit codes: 0 PASS, 1 FAIL, **3 LOST**.

**Measured on the phone (vendor ICD, Adreno 830, 2026-12-11):**

| run | result |
|---|---|
| `present-probe --features` under `XDESK_WSI_HIDE_EXT` = none, `present_wait`, `present_wait2`, `swapchain_maintenance1`, `present_timing`, `all` | each token turns exactly its group to `0` and nothing else; `all` turns all six to `0`; the layer's own line appears once per process |
| the layer directory is process-local (`VK_IMPLICIT_LAYER_PATH` + `VK_DRIVER_FILES` + `XDESK_GPU_PROBE=1`) | the loader trace names only `~/cbt/r125/layers/xdesx-vendor-wsi.json`; the installed bundle and an active session are untouched |
| `present-probe --frames 60 --inflight 2` / `--id2` / `--no-maintenance` / `--no-wait` / `--inflight 3`, on an Xvfb server | all PASS (the SHM path: Xvfb has no DRI3, so the AHB path refuses by design and the probe reports 0 AHB pixmaps) |
| `--seconds 20 --inflight 2` | 57 462 frames, worst present wait 12 ms, PASS |

What is **not** measured here: the AHB swapchain itself. `XDESK_AHB_WSI=1` needs DRI3, which Xvfb does not have, and
this round had no desktop session - so the AHB path's own presents, at the game's size, are the desk's `probe` step
(`p_base` … `p_id2`), and its verdict is the AHB import count plus the probe's verdict line.

**The desk.** `desk.sh` gained `verify` (the feature table above, no display), `probe` (the four shapes, 120 s each by
default, `PROBE_SECONDS=N`), `w_ref`/`w_wait`/`w_wait2`/`w_mw`/`w_timing` (one switch each, Proton's DXVK 3.1.1 in
the game directory) and `w_scan` (the control first, then one group at a time, stopping at the first `ALIVE`).
`all` is now `facts`, `verify`, `probe`, `w_scan`, `ctrl262`. Every game step prints the switch's stderr line, so
"the switch reached the game" is a number in the step's file, and DXVK's enabled-extension list, so "the client did
not enable that group" is visible too. Two judgements stop a step from reporting something it did not measure: a
probe shape that imported no AHardwareBuffer is `INCONCLUSIVE` (it presented through the SHM path, so it says
nothing about the AHB swapchain), and a switch step with no switch line in the game's log is `NOT REACHED` (the
test layer did not load inside Steam's container). The desk also passes the AHB switch under both names it has had
(`XDESK_AHB_WSI` here, `XDESX_AHB_WSI` on an APK older than the rename) and reads the bundle directory from
whichever name the session exports, because the owner may run this on either build.

```sh
# the desktop's terminal (a vendor session), ~20 min, no prompts; last line: done
nohup bash ~/cbt/r125/desk.sh all > ~/cbt/r125/all.log 2>&1 &
tail -f ~/cbt/r125/all.log
```

**If one switch is `ALIVE`,** the loss is in this layer's implementation of that extension and hiding it is only the
fallback. The three places to look, in that order: the present fence conversion (`swapchain_base::queue_present`
signals the application's fence with an empty submit that waits on `present_fence_wait_semaphore`, which the
application's own submission signals), the import of an exported sync fd (`wsi/synchronization.cpp`, `sync_fd_fence_sync`
over `VK_KHR_external_fence_fd`), and `release_images`, which is where a release of an image that is still on the GPU
would become a bad submit. The AHB path in `xdesx-ahb.inc` arms an X wait fence per image and the presentation thread
triggers it after the render fence - that ordering is the one to verify against the present fence's own promise.

## Round 126: DXVK 3.1.1 under the Khronos validation layer

Twelve rounds have measured "the driver survives this" - the 3.1-only extensions (114/115), the new compiler's SPIR-V
(121), the sampler heap with 32 million update-after-bind writes under load (123), the layer's own present
implementations (125). All of them are negative results about *survival*, and a driver's behaviour with a violated API
contract is exactly that: undefined. It may survive ten thousand wrong calls and lose the device on the ten-thousandth.
So the question this round asks is not "does the driver survive" but **"are DXVK's calls legal at all"**, which is what
`VK_LAYER_KHRONOS_validation` answers, and the control is the version that does not lose the device: the answer is the
*difference* in VUIDs between DXVK 3.1.1 and DXVK 2.6.2, not a list.

**The layer, and how it gets into Steam's container.** Ubuntu 26.04's `vulkan-validationlayers` 1.4.341.0-1 (aarch64)
is downloaded and unpacked into `~/cbt/r126/vvl` - never installed. Two details decide whether it is loaded at all:

- the package's manifest names its library by soname (`library_path: libVkLayer_khronos_validation.so`), which inside
  pressure-vessel resolves against the *runtime's* library path, where nothing of ours is; the copy this round installs
  rewrites it to the absolute path of the unpacked `.so`;
- the manifest is installed on the loader's **user** path, `~/.local/share/vulkan/explicit_layer.d/`, not through
  `VK_LAYER_PATH`. The home is shared into the container, so the loader finds our manifest on both sides of
  pressure-vessel; `VK_LAYER_PATH` is written by the runtime, and a layer that only exists because of it is a layer
  whose absence a run cannot tell from "nothing to report". The manifest is removed by the desk's trap.

`VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation` turns it on, because DXVK does not ask for a layer. The manifest's
`api_version` is left at the package's 1.4.341: measured, the loader neither refuses a layer whose manifest is **newer**
than itself (tested with 1.9.999 under the 1.4.341 loader: loaded, VUIDs reported) nor one that is older (1.0.0: one
warning, still loaded), so no version gate has to be worked around.

**Settings.** The layer reads `vk_layer_settings.txt`, one flat key per line, prefixed with the manifest's layer name,
found through `VK_LAYER_SETTINGS_PATH` (a directory or the file itself). The desk writes one directory per step so
every step gets its own message file:

```
khronos_validation.validate_core = true
khronos_validation.validate_sync = true
khronos_validation.report_flags  = error,warn,info
khronos_validation.debug_action  = VK_DBG_LAYER_ACTION_LOG_MSG,VK_DBG_LAYER_ACTION_CALLBACK
khronos_validation.log_filename  = ~/cbt/r126/out/<stamp>/<step>.vvl.log
```

Two settings traps are worth recording because a silent misconfiguration produces a run with no VUIDs that looks like
an answer: the file is **not** ini (a `[khronos_validation]` section header is ignored, the prefix is part of the key),
and `VK_LAYER_SETTINGS_PATH` must name an existing path - a nonexistent one falls back to the current directory without
a word. `report_flags = ...info` is not decoration: it makes the layer print its own banner at instance creation,
`Khronos Validation Layer Active: Current Enables: VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT`, which
is the only proof that synchronization validation is on rather than merely requested.

**The instrument is checked before the game runs** (`desk.sh vvl`, no display needed). `probes/validation-check.c` is a
client that breaks two rules on purpose - `vkCreateBuffer` with `usage = 0` and a sampler with `minLod > maxLod` - and
reports whether the layer named them. Deliberately *not* "draw with no pipeline bound": that is undefined behaviour a
driver may crash on, which would prove nothing about the layer. Measured on the phone, 2026-12-11:

| chain | device | result |
|---|---|---|
| host loader 1.4.341, Mesa lavapipe | llvmpipe, api 1.4.335 | exit 0, 2 VUIDs (`VUID-VkBufferCreateInfo-None-09500`, `VUID-VkSamplerCreateInfo-maxLod-01973`) |
| host loader 1.4.341, the vendor ICD | Adreno 830, api 1.3.284 | exit 0, 2 VUIDs |
| loader 1.3.239 (Debian bookworm's `libvulkan1`, staged in `~/cbt/r126/ldr1239`), lavapipe | llvmpipe | exit 0, 2 VUIDs |
| **inside Steam's container**: `SteamLinuxRuntime_4-arm64/run --batch --` + the vendor ICD | Adreno 830, api 1.3.284 | exit 0, 2 VUIDs |

The fourth row is the one that matters, and it is worth knowing that it can be asked over SSH at all: the runtime's
own entry point starts a real pressure-vessel container and runs our client in it, so the container's **1.4.309**
loader loads this 1.4.341 layer against the **2.41** libc / **6.0.33** libstdc++ of the runtime, the vendor ICD comes
up inside it, and the manifest on the user path is found - while the same run shows pressure-vessel rewriting
`VK_LAYER_PATH=/usr/lib/pressure-vessel/overrides/share/vulkan/explicit_layer.d`, i.e. exactly the variable a
`VK_LAYER_PATH`-based installation would have lost. Running the runtime's `libvulkan.so.1` binary directly on the host
does not work (it aborts on a bus error), which is why the chain is asked this way.

The brief expected the container's loader to be 1.3.239. It is not any more: `SteamLinuxRuntime_4-arm64` (steamrt4
4.0.20261110.268882) ships **1.4.309** and the host has 1.4.341. The 1.3.239 row is kept because a machine on an older
runtime would still be in that state, and the layer's maximum requirement (`GLIBC_2.38`, `GLIBCXX_3.4.32`) is below
every loader/runtime pair here.

**The desk.** `desk-r126.sh` (installed as `~/cbt/r126/desk.sh`) sources round 120's desk for the machinery it shares
(DLL swap with hash checks and a trap, Steam restart only when the environment changes, verdicts from the saved log,
the paint probe) and adds only the validation steps:

| step | question |
|---|---|
| `vvl` | the chain, above: the layer must name a deliberately wrong client on every loader/driver pair |
| `v_31` | Proton's own DXVK 3.1.1 (the game's two DLLs moved aside), core + synchronization validation |
| `v_262` | the game's own DXVK 2.6.2, same validation - the control that must stay `ALIVE`; also the step that puts the pair back |
| `v_turnip` | DXVK 3.1.1 under validation on Turnip - skipped with the reason when Turnip cannot be reached inside the container (see below) |
| `compare` | what the layer names for 3.1.1 and not for 2.6.2 - VUIDs **and** `SYNC-HAZARD-*`, since synchronization validation names its findings the second way - with the message text, plus the tail of the message file (there are no timestamps, so the last messages are the ones nearest the loss) |
| `v_31_core` | 3.1.1 with **core only**, not in `all`: if core+sync is too slow to reach the loss, this separates "the layer hid it" from "the layer was heavy" |
| `all` | `facts`, `vvl`, `v_31`, `v_turnip`, `v_262`, `compare` - about 15 minutes, ~110 s per game run |

Every game step is `NOT REACHED` instead of "no VUIDs" when its message file has no `Khronos Validation Layer Active`
banner: round 125's lesson, applied to a layer instead of a switch. One limitation to keep in mind when reading the
VUIDs: the validation layer is an *explicit* layer, so the loader puts it above the implicit ones - it sees DXVK's calls
and the parameters DXVK passes, but not the driver calls this layer makes while implementing them (an AHB import, a
present-fence submit). If a VUID names `vkCreateImage`/`vkQueueSubmit` with our layer's own arguments, that is a
different question and needs the layer loaded as the first explicit layer.

**Turnip cannot be reached inside the container, and that was measured rather than assumed.** Turnip itself works on
this guest (`VK_DRIVER_FILES=~/cbt/r126/turnip/freedreno.json` gives `Adreno (TM) 830v1`, api 1.4.363, over SSH), and
the ICD json can live in the home because the home is shared into the container. But the driver the json names is a
host library, and pressure-vessel only captures the drivers of the *host's own* ICD directories - it does not read an
ICD named from `$HOME`. Inside the container the loader says so in one line:

```
[Vulkan Loader] ERROR: /usr/lib/aarch64-linux-gnu/libvulkan_freedreno.so: cannot open shared object file
```

So `v_turnip` asks first (a few seconds with the same client) and reports
`SKIPPED - Mesa's Vulkan driver is not in Steam's container`, instead of spending a game launch to be told "no
adapter". Making Turnip available in there needs a Mesa Vulkan ICD in `/usr/share/vulkan/icd.d` on the guest, which is
a package install and out of scope for this stream.

```sh
# the desktop's terminal (a vendor session), ~15 min, no prompts; last line: done
nohup bash ~/cbt/r126/desk.sh all > ~/cbt/r126/run.log 2>&1 &
tail -f ~/cbt/r126/run.log
```

