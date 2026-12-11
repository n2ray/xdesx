# Round 138 - the capture layer above the WSI layer, and captures that survive being cut

## What was actually wrong

`VK_LAYER_window_system_integration` **takes `vkCreateSwapchainKHR` over** for the surface types it
supports (`layer/swapchain_api.cpp:46`):

    if (!device_data.should_layer_create_swapchain(surface)) {
        if (!device_data.can_icds_create_swapchain(surface)) return VK_ERROR_INITIALIZATION_FAILED;
        return device_data.disp.CreateSwapchainKHR(device_data.device, pSwapchainCreateInfo, ...);
    }
    auto sc = wsi::allocate_surface_swapchain(surface, device_data, pAllocator);
    ...
    *pSwapchain = reinterpret_cast<VkSwapchainKHR>(sc.release());

and while it owns a swapchain it answers the whole present path itself - `vkGetSwapchainImagesKHR`
(the layer's own images), `vkAcquireNextImageKHR`, `vkQueuePresentKHR`, `vkReleaseSwapchainImages*`
(ownership-tested, `swapchain_api.cpp:105`, `swapchain_maintenance_api.cpp:49`),
`vkDestroySwapchainKHR` - without calling down. Round 137 put the GFXReconstruct capture layer where an
*explicit* layer goes, which on this guest is **below** that implicit layer, so:

* **no `vkCreateSwapchainKHR` was ever recorded.** Measured, not argued: the same shape rebuilt this
  round (`desk.sh tiny_below`) writes a capture with `gfxrecon-convert` showing **0** occurrences of
  `vkCreateSwapchainKHR`, `gfxrecon-info` reporting **Total frames: 0**, 16 KB - the round 137 game
  capture was 0 frames / 0.2 MiB.
* **no presents were recorded either** - the layer drops them - so the file has no frame delimiters at
  all. A capture of this shape cannot be replayed as a swapchain capture by anything.
* The capture layer also stopped being told about objects it never saw created. That is the
  `vulkan_wrappers::GetWrapper() couldn't find Handle: 0x...'s wrapper` line in
  `cap311.capture.log` (`framework/encode/vulkan_handle_wrapper_util.h:111`): a call that *does* reach
  the capture layer carrying one of the layer's handles (a `VkSwapchainKHR` or one of its images - the
  value's shape, `0x560c225750`, is the same as the image handles this round measured,
  `0x560671e730`). Which call it was cannot be read out of the round 137 file: it is cut inside an LZ4
  block (`frame 0 block 1195`), and the readable part ends inside DXVK's format probing, before the
  first swapchain call.

So the round 137 step was not "the capture layer is too slow" or "the game loses its device": the
capture layer was **on the wrong side of a layer that owns the swapchain**, which is unfixable from
below - only ordering fixes it.

### Why it could not be reproduced with the real layer off the desktop

The layer's swapchain path needs the phone's own X server. Measured:

* From SSH `DISPLAY=:19` does not connect: each Burrow session has a private `/tmp` (this round:
  `/tmp/.X11-unix` absent in the SSH session while the desktop's `xfwm4`/`xdesx-x11` are running), and
  the app's X server is `xdesx-x11`, a custom implementation.
* On a stock X server the layer starts its swapchain and then fails: `Xvfb :21` + `vkcube` with the
  layer gave `xdesx-ahb: create fmt=44 flags=0 usage=16 dri3=0` and
  `VK_ERROR_FEATURE_NOT_PRESENT` (`window-system-integration.patch`: `if (!m_use_dri3) return
  VK_ERROR_FEATURE_NOT_PRESENT;`) - the AHB path also needs the custom DRI3 modifier the xdesx server
  understands (`0x58443333`/`0x58443335` in `xdesx-ahb.inc`).

So the verification uses a **stand-in for the layer's one structural habit** on a surface the vendor ICD
does support: `probes/testwsi-layer.c` intercepts `vkCreateSwapchainKHR`, creates its own images and
memory, hands them up and drops presents, exactly as the wsi layer does; `probes/headless-swapchain.c`
is the client (headless surface, swapchain, a clear per frame, present, and `--recreate` for the second
`vkCreateSwapchainKHR` that hands the first back as `oldSwapchain`). Both are test doubles, staged only
under `~/cbt/r138`.

Measured on the phone's vendor driver (Adreno 830), capture layer above vs below the stand-in:

| chain | frames | `vkCreateSwapchainKHR` in the capture | gfxrecon-info | replay |
|---|---|---|---|---|
| `testwsi:gfxreconstruct` (round 137's order) | **0** | **0** | exit 0, 0 frames | not attempted (nothing to replay) |
| `gfxreconstruct:testwsi` (this round's) | **6** | **2** | exit 0, 6 frames | `--swapchain offscreen --sync`: exit 0, 6 frames, no device loss |

`desk.sh tiny` runs both and prints `REPRODUCED` / `FIXED`.

## The fix: the capture layer as an *implicit* layer

The loader does allow the capture layer to sit above the installed implicit wsi layer, and the desk now
does it with a manifest instead of `VK_INSTANCE_LAYERS`:

* implicit layers are inserted above explicit ones (round 137 measured the chain; unchanged);
* implicit manifests are discovered in **search-path order**, and `VK_ADD_IMPLICIT_LAYER_PATH` is
  searched first (`LoaderLayerInterface.md`, Linux layer discovery) - so a manifest in that directory
  lands on top of `/etc/vulkan/implicit_layer.d/xdesx-vendor-wsi.json`;
* measured twice: with `VK_ADD_IMPLICIT_LAYER_PATH` pointing at a test directory, that layer is first
  in the chain whatever its name (`VK_LAYER_aaa_*` and `VK_LAYER_zzz_*` both came out above
  `VK_LAYER_window_system_integration`).

One trap, measured and now documented in the script: **naming the same layer in `VK_INSTANCE_LAYERS` as
well demotes it** - it is then activated as an explicit layer and lands below the wsi layer again:

    VK_ADD_IMPLICIT_LAYER_PATH=…/implicit VK_INSTANCE_LAYERS=…gfxreconstruct:…wine_placed
        VK_LAYER_window_system_integration / VK_LAYER_MESA_device_select /
        VK_LAYER_LUNARG_gfxreconstruct / VK_LAYER_XDESX_wine_placed        <- gfxreconstruct below
    VK_ADD_IMPLICIT_LAYER_PATH=…/implicit VK_INSTANCE_LAYERS=…wine_placed
        VK_LAYER_LUNARG_gfxreconstruct / VK_LAYER_window_system_integration /
        VK_LAYER_MESA_device_select / VK_LAYER_XDESX_wine_placed           <- gfxreconstruct above

`desk.sh chain` prints that chain from `vulkaninfo` with the capture environment and answers
`ABOVE`/`BROKEN`; every capture step prints the chain the *game* got (from the Proton log's
`VK_LOADER_DEBUG=layer` block, via Proton's `user_settings.py`), and a capture whose chain is below is
reported `CHAINWRONG` instead of `CAPTURED` - the round 137 failure could not be seen from its verdict
line, which is what made it expensive.

The one link that cannot be checked without starting Steam: whether pressure-vessel forwards
`VK_ADD_IMPLICIT_LAYER_PATH` into the game's container. Round 130/137 proved it forwards
`VK_LAYER_PATH` to a `$HOME` path, and this variable is passed through the same way; if it is not, the
step's chain line will say `below the wsi layer` (or `no chain`), not silently produce a 0-frame file.

## Captures that end in a kill are readable - if they are uncompressed

`GFXRECON_CAPTURE_FILE_FLUSH=1` was already on in round 137 and did not help, because an LZ4 block is
all-or-nothing: `cap262.gfxr` was cut *inside* a block and `gfxrecon-info` answered
`LZ4 decompression failed with error -71 … frame 0 block 1195` and then aborted with `bad_alloc`.
Uncompressed packets are independent, so a cut file is complete up to its last whole packet. Measured
on the phone (8-frame capture, `GFXRECON_CAPTURE_COMPRESSION_TYPE=none`, cut with `head -c`):

| cut | gfxrecon-info | frames reported | replay |
|---|---|---|---|
| 70 % | exit 0 | 4 | - |
| 90 % | exit 0 | 6 | exit 0, 6 frames |
| 98 % | exit 0 | 7 | - |

So: **`GFXRECON_CAPTURE_COMPRESSION_TYPE=none` for both capture steps**. The control additionally asks
for a frame range (`GFXRECON_CAPTURE_FRAMES=1-600`, ~10 s of title screen): at the end of the range the
layer closes the file itself (`Finished recording graphics API capture`) and names it
`<base>_frames_1_through_600.gfxr`, long before `stop_game` sends its SIGTERM - so the control capture
cannot be cut at all. `capture_path()` in the desk resolves both names; measured with a copy of a
16 KB capture under the trimmed name: `desk.sh info` found it and reported its 6 frames.

Cost: a `cap311` file of a few tens of MiB instead of a few MiB. The guest has 62 GB free.

## The two smaller round 137 bugs

* **Version check.** `run_game` in the library compares the whole DXVK line against `v$WANT_VERSION`,
  so Proton's `v3.1.1-235-gf90f1bf180f4135-GE-Proton(dirty)` was called a `MISMATCH`. The desk no
  longer sets `WANT_VERSION`; it checks the log itself with a prefix match
  (`v3.1.1` or `v3.1.1-*`) and keeps the same `MISMATCH` verdict text. Measured in the guest:
  the three cases `v3.1.1-235-g…(dirty)`, `v2.6.2`, `v3.1.0` answer MATCH / MISMATCH / MISMATCH.
* **`user_settings.py` ownership.** Round 137 wrote the file once and removed it only in the trap, so
  `cap262` saw `cap311`'s file and logged "exists (not ours)" - and the step then ran without loader
  debug. Now: the file carries `# written by ~/cbt/r138/desk.sh`; `us_ours` tests that line; a leftover
  file of ours is removed and rewritten; a file of someone else's is never touched; `us_remove` runs at
  the end of **every** step and again in the trap. So one owner per step, and no step inherits another
  step's file.

## The desk (`linux/vendor-wsi/desk-r138.sh` -> guest `~/cbt/r138/desk.sh`)

Sources `~/cbt/r126/desk-lib.sh` unchanged (`take_orig`/`restore_orig` with the pinned 2.6.2 hashes,
`place_version`, `run_step`/`run_game`, `start_steam`, `classify_step`, the paint probe).

| mode | what it does |
|---|---|
| `cap311` | Proton's DXVK 3.1.1, capture layer **above** the wsi layer, no compression, whole run |
| `cap262` | the game's 2.6.2, same capture, frames 1-600 then the layer closes the file - the control |
| `chain` | the loader's layer order with the capture environment, no game: `ABOVE` or `BROKEN` |
| `tiny` / `tiny_below` / `tiny_above` | the stand-in + headless client, capture layer below (0 frames) and above (frames, replay) - no game, no owner, no X |
| `info [file]`, `ll`, `facts` | what is staged, what a capture contains |
| `replay311 [f]`, `replay311_win [f]`, `replay262 [f]` | replay, offscreen / windowed / control |
| `quit_at <n>`, `dump_range <a-b>` | the narrowing steps, unchanged |
| `all` | `facts`, `chain`, `cap311`, `cap262`, `info` (~8 min) |

Capture environment, one function so both steps are provably the same except for DXVK:

    VK_ADD_IMPLICIT_LAYER_PATH=$root/implicit     written by the step: the capture layer as implicit
    VK_INSTANCE_LAYERS=VK_LAYER_XDESX_wine_placed  wine_placed only (see the trap above)
    GFXRECON_CAPTURE_FILE=$root/capture/<step>.gfxr
    GFXRECON_CAPTURE_FILE_TIMESTAMP=0
    GFXRECON_CAPTURE_FILE_FLUSH=1
    GFXRECON_CAPTURE_COMPRESSION_TYPE=none
    GFXRECON_LOG_LEVEL=info
    GFXRECON_LOG_FILE=$out/<step>.capture.log
    GFXRECON_LOG_FILE_FLUSH_AFTER_WRITE=1
    (+ GFXRECON_CAPTURE_FRAMES=1-600 for cap262; CAP_EXTRA=<one more VAR=value> at the command line)

Verdicts: the library's `LOST`/`ALIVE`/`MISMATCH`/…, plus `CAPTURED`, `NOCAPTURE`, `NOTREACHED`,
`UNREADABLE` (gfxrecon-info exit ≠ 0), `EMPTY` (parses, 0 frames - the round 137 shape) and
`CHAINWRONG` (frames, but the capture layer was below the wsi layer: the swapchain is not in the file).

Replay is unchanged except for one comment that is now true: `DISABLE_WSI_LAYER=1` for the offscreen
replay, because the capture is now *above* the wsi layer and its swapchain calls are the
application's; replaying them through that layer again would make it build an AHB swapchain of its own
for a replay that has no X display. `REPLAY_WSI=1` keeps the layer for a windowed run.

## What was exercised on the phone (no game, no Steam, no owner)

* `bash -n` clean; `desk.sh bogus` -> usage, rc 2.
* `desk.sh chain` -> `VK_LAYER_LUNARG_gfxreconstruct / VK_LAYER_window_system_integration /
  VK_LAYER_MESA_device_select / VK_LAYER_XDESX_wine_placed`, verdict `ABOVE`.
* `desk.sh tiny` -> `tiny_below REPRODUCED` (0 frames, 0 `vkCreateSwapchainKHR`) and `tiny_above
  FIXED` (6 frames, 2 `vkCreateSwapchainKHR`, replay `SURVIVED`, 6 frames).
* `desk.sh info <file>` on a capture under the trimmed `cap262_frames_1_through_600.gfxr` name.
* `desk.sh cap311` over SSH -> `NO DISPLAY - run this step in the desktop's own terminal`, with no
  Steam started (`pgrep` empty).
* The staged script: `ls -l ~/cbt/r138/desk.sh` -> `-rwxr-xr-x` (round 137's was copied without the
  execute bit).
* Not run here: the game, Steam, any windowed replay, and the container's handling of
  `VK_ADD_IMPLICIT_LAYER_PATH` (see above).

What the owner's run should show, and what to read if it does not:

| line in `summary.txt` | meaning |
|---|---|
| `RESULT cap311 CAPTURED - N frame(s) … uncompressed` | the fix took: the swapchain calls are in the file |
| `RESULT cap311 EMPTY - … 0 frames (the capture layer was below the wsi layer …)` | `VK_ADD_IMPLICIT_LAYER_PATH` did not reach the container; the chain block above it says so |
| `RESULT cap311 CHAINWRONG …` | frames were recorded but the chain block shows the capture layer below the wsi layer |
| `RESULT cap262 CAPTURED - 600 frame(s)` | the control ended at its own frame boundary, as designed |
| `desk.sh replay311` -> `REPRODUCED` | the device loss replays without the game: the bisect (`quit_at`, `dump_range`) is the next step |

## What is uncertain

* **The exact call that logged the round 137 `GetWrapper` warning.** The ordering defect is proven and
  the warning's mechanism is in the source (`vulkan_handle_wrapper_util.h:111`, called from the state
  tracker on acquire/present/create-with-`oldSwapchain`), but the game's file is cut mid-block, so the
  call site is inference, not measurement. The desk now prints any `GetWrapper()`/`GetWrappedId()` line
  from each step's capture log, so the next run names it.
* **Whether the game's own run keeps its frames.** The capture layer also page-guards buffer memory
  (`GFXRECON_PAGE_GUARD_ALIGN_BUFFER_SIZES`), which changes DXVK's allocation sizes; if `cap311` comes
  out EMPTY or the game dies earlier than without the layer, the next knobs are
  `CAP_EXTRA=GFXRECON_PAGE_GUARD_ALIGN_BUFFER_SIZES=0` and then
  `CAP_EXTRA=GFXRECON_MEMORY_TRACKING_MODE=assisted` - both unchanged from round 137.
* **The stand-in is not the layer.** `testwsi` reproduces "a lower layer owns the swapchain" and nothing
  else: not AHB, not DRI3, not the layer's present thread. It is enough to decide the ordering question
  (which is a question about the chain, not about pixels), not to predict the game's behaviour.
* **File size.** Uncompressed capture is a few times larger; 62 GB free on the guest is ample for one
  run of each step, but a long ladder would not be.

## Files

- `linux/vendor-wsi/desk-r138.sh` - the phone side, copied to `~/cbt/r138/desk.sh` (`-rwxr-xr-x`)
- `linux/vendor-wsi/probes/headless-swapchain.c` - the no-window client (headless surface, swapchain,
  clear, present, `--recreate`)
- `linux/vendor-wsi/probes/testwsi-layer.c`, `probes/VkLayer_testwsi.json` - the stand-in layer
- `linux/vendor-wsi/probes/README.md` - the section "Where the capture layer has to sit (round 138)"
- `~/cbt/r138/` (guest): `desk.sh`, `gfxr/{layer,bin}` (copied from r137), `include/` (Vulkan headers
  from the VM: the guest has no `libvulkan-dev`), `headless-swapchain{,.c}`, `testwsi{,.c}`,
  `implicit/` (written per capture step), `capture/`, `out/<run>/` (each `desk.sh` run's summary, logs,
  chain block, info reports); `~/cbt/r138/x/` holds this round's scratch, including the `Xvfb` run
- `~/cbt/r137/` untouched (read only)
