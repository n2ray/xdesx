# Round 137 - the Townscaper device loss recorded with GFXReconstruct, and replayed without the game

## What was built, and where

GFXReconstruct pinned at **`vulkan-sdk-1.4.341.0`** (commit `df6c07abdf95f9b37245dcf08b81fb4fdecbf3cb`,
2026-01-26), built in the `mesa2604` Lima VM by `linux/vendor-wsi/gfxr/build.sh`. The tag's own
Vulkan-Headers submodule is **1.4.341**, the same version as the guest's `libvulkan-dev`, so the layer
knows every extension the loader and the vendor driver can offer - including
`VK_EXT_map_memory_placed`, which is the whole problem on this stack.

The glibc question answered itself: the guest is `ldd (Ubuntu GLIBC 2.43-2ubuntu2.8)`, the VM is the
same `2.43-2ubuntu2.8`, so no sysroot and no container build was needed. Measured on the result, not
on the source: the layer needs no symbol newer than **GLIBC_2.38** and **GLIBCXX_3.4.32**, and the
guest's `libstdc++.so.6` exports up to `GLIBCXX_3.4.35`; `ldd` in the guest reports nothing missing for
any of the five files, and the layer has already been `dlopen`ed there (the probe runs below).

Options: `-O2` (Release would be `-O3`), `BUILD_WERROR=OFF` (GCC 15 is newer than the tag's CI),
`GFXRECON_ENABLE_OPENXR=OFF`, `GFXRECON_TOCPP_SUPPORT=OFF`, `BUILD_WSI_WAYLAND_SUPPORT=OFF`, XLIB and
XCB support ON (that is the window replay opens), LZ4 ON (the default capture compression).
`libxcb-keysyms1-dev` had to be installed in the VM - the only package the image did not already have.

**`-j6` does not build this tree in the VM**: `cc1plus: Killed signal terminated program` on
`framework/decode/vulkan_replay_consumer_base.cpp` - the generated Vulkan consumers are single 5-10 MB
translation units. `build.sh` defaults to `JOBS=2`; the whole tree then takes about ten minutes.

In the guest at `~/cbt/r137/gfxr/`:

    layer/libVkLayer_gfxreconstruct.so      5516672  41d7ea4048df09aa...  (with debug info, not stripped)
    layer/VkLayer_gfxreconstruct.json           832  name VK_LAYER_LUNARG_gfxreconstruct, library_path ./
    bin/gfxrecon-replay                    17058200  5cba948d9e8ada1f...
    bin/gfxrecon-info                       8730616  f8d610bfad34d12c...
    bin/gfxrecon-convert                   11868528  423d320018816fe8...
    bin/gfxrecon-optimize                   8957080  a8570f4e0f02db17...

`gfxrecon-replay --version` in the guest prints `GFXReconstruct Version 1.0.5-unknown (df6c07a*)
Release / Vulkan Header Version 1.4.341` - the `*` is the one-line change below.

## The one change: gfxreconstruct cannot replay `VK_EXT_map_memory_placed` upstream

Two measurements, in this order:

1. Captured the round 133 probe (`placed-memory-probe`, which maps a 4 MiB buffer with
   `vkMapMemory2KHR` + `VkMemoryMapPlacedInfoEXT` at `0x10000000`, the call Wine makes for a 32-bit
   process) through the capture layer, then replayed it with wine_placed in the chain. The capture is
   right - `gfxrecon-convert` shows `"sType": "VK_STRUCTURE_TYPE_MEMORY_MAP_PLACED_INFO_EXT",
   "pPlacedAddress": 268435456` - but the replay died:

       [gfxrecon] FATAL - API call at index: 34 ... vkMapMemory2 returned error value
       VK_ERROR_MEMORY_MAP_FAILED that does not match the result from the capture file: VK_SUCCESS

2. A throwaway build of wine_placed with one `fprintf` in its placed branch (kept in the guest at
   `~/cbt/r137/layerdbg/`, never installed) said why: `DD_DBG map2: active=1 placed=1 m=0x... exportable=1
   native=(nil) found=1 addr=(nil) off=0 size=18446744073709551615 flags=1` - the chain node is found,
   the address is **NULL**.

The source says the same: `framework/generated/generated_vulkan_struct_decoders.cpp`,
`DecodeStruct(... Decoded_VkMemoryMapPlacedInfoEXT ...)` reads the address into its wrapper and then
assigns `value->pPlacedAddress = nullptr;`. Nothing ever copies it back, in this tag or in the newer
one (checked `vulkan-sdk-1.4.341.0` and the current tree: the string appears only in generated code).
`--remove-unsupported` does not help: it only zeroes *features* at `vkCreateDevice`
(`framework/decode/vulkan_replay_consumer_base.cpp:2910`, `generated_vulkan_feature_util.cpp`), it does
not touch a pNext chain. So on this stack - where every map the app makes is placed - **no option
replays a capture made above `wine_placed`**.

The address is not a pointer replay can translate: it is the reservation the application made in its
own address space, and the number itself is the whole request. `build.sh` therefore keeps it (one line,
applied by the build script, idempotent):

    -    value->pPlacedAddress = nullptr;
    +    value->pPlacedAddress = reinterpret_cast<void*>(wrapper->pPlacedAddress);

With that line the same capture replays cleanly (exit 0, `DD_PLACED map size=4194304 alias=0x10000000`),
against the installed bundle layer and against the round 133 build alike. `gfxrecon-info` and
`gfxrecon-convert` are unaffected by the change.

## The layer chain, measured in the guest

`VK_INSTANCE_LAYERS=VK_LAYER_LUNARG_gfxreconstruct:VK_LAYER_XDESX_wine_placed`, `VK_LOADER_DEBUG=layer`,
the loader's own callstack block:

    <Application> || <Loader> || VK_LAYER_window_system_integration (Implicit)
                                VK_LAYER_MESA_device_select (Implicit)
                                VK_LAYER_LUNARG_gfxreconstruct (Explicit, VK_INSTANCE_LAYERS)
                                VK_LAYER_XDESX_wine_placed (Explicit, VK_INSTANCE_LAYERS)
                                <Drivers>

Two facts worth naming, because they shape the replay:

* The capture layer **is above wine_placed**, as the brief asks, and the wsi layer is above both: the
  loader inserts implicit layers first in this stack. So the capture holds the calls the *wsi layer*
  made into the driver, not the ones DXVK made into the wsi layer.
* Because of that, an offscreen replay runs with `DISABLE_WSI_LAYER=1` - replaying those calls through
  the wsi layer again would apply its surface/swapchain handling a second time. Nothing is lost: with
  the layer disabled the vendor ICD still offers `VK_KHR_xlib_surface` (2), `VK_KHR_xcb_surface` (2),
  `VK_KHR_surface` (3) - measured with `vulkaninfo` both ways.

`xdesx-wine-vulkan` prepends wine_placed to `VK_INSTANCE_LAYERS` unless the name is already there, which
is why the desk passes both names with the capture layer first (round 130's trick, unchanged).

## The desk script (`linux/vendor-wsi/desk-r137.sh` -> guest `~/cbt/r137/desk.sh`)

Sources `~/cbt/r126/desk-lib.sh` (sha256 `45b6c37d…`, byte-identical to `linux/vendor-wsi/desk.sh`):
`take_orig`/`restore_orig` with the pinned 2.6.2 hashes (`858d1a84…`/`67d7ca4a…`), `place_version`,
`run_step`/`run_game`, `start_steam`, `classify_step`, the paint probe, and the EXIT/INT/TERM/HUP trap
(extended here to also remove Proton's `user_settings.py`, which the script writes for
`VK_LOADER_DEBUG` and which is the only way loader debug reaches the game's process inside the
container - round 127/130's mechanism).

| mode | what it does |
|---|---|
| `cap311` | the game's 2.6.2 pair moved aside so Proton's own DXVK **3.1.1** loads; capture layer above wine_placed; whole run recorded to `capture/cap311.gfxr` |
| `cap262` | the game's own **2.6.2** back in place, same capture, 90 s wait - the control |
| `all` | `facts`, `facts_gfxr`, `cap311`, `cap262`, `info` (~8 min) |
| `tiny` | capture + replay the round 133 probe - no game, no owner, no Steam |
| `replay311 [f]` / `replay311_win [f]` / `replay262 [f]` | replay, offscreen / windowed / the control |
| `quit_at <n> [f]`, `dump_range <a-b> [f]` | the narrowing steps below |
| `info [f]`, `ll`, `facts` | what is staged, what a capture contains, what the game directory holds |

Capture environment, one function so both steps are provably the same except for DXVK:

    VK_LAYER_PATH=$root/gfxr/layer
    VK_INSTANCE_LAYERS=VK_LAYER_LUNARG_gfxreconstruct:VK_LAYER_XDESX_wine_placed
    GFXRECON_CAPTURE_FILE=$root/capture/<step>.gfxr
    GFXRECON_CAPTURE_FILE_TIMESTAMP=0        deterministic name (the default appends a timestamp)
    GFXRECON_CAPTURE_FILE_FLUSH=1            flush after every packet: the process is about to lose
                                             its device, and the file has to be complete up to the loss
    GFXRECON_LOG_LEVEL=info
    GFXRECON_LOG_FILE=$out/<step>.capture.log
    GFXRECON_LOG_FILE_FLUSH_AFTER_WRITE=1

`GFXRECON_LOG_FILE` is also the proof that the layer reached the game's process: the file's first lines
are the layer's own `Settings Loader: Found option ...` (measured), so a step with no log file is
`NOTREACHED`, not "nothing to report". `CAP_EXTRA` adds one more assignment, e.g.
`CAP_EXTRA=GFXRECON_PAGE_GUARD_ALIGN_BUFFER_SIZES=0`.

Verdicts: the library's `LOST`/`ALIVE` plus `CAPTURED` (`gfxrecon-info` parses the file: frames,
allocations, size), `NOCAPTURE` (layer loaded, no file - the disk, not the driver), `NOTREACHED` (no
layer log). Each step prints the capture's size, frames, allocations, pipelines, the exe name, and the
first lines of the layer's log.

**What was exercised on the phone** (the game was not started, per the brief): `bash -n`; dispatch
(`desk.sh bogus` -> usage, rc 2); `desk.sh ll` (read-only, game directory holds the pinned 2.6.2 pair);
`desk.sh cap311` over SSH -> `NO DISPLAY - run this step in the desktop's own terminal`, with `pgrep`
confirming no Steam was started; `desk.sh tiny` end to end (below); `desk.sh info <file>`;
`desk.sh replay311 <file>`.

## The tiny capture: the tooling measured, not assumed

`~/cbt/r137/tiny/` - `placed-memory-probe --size 4194304` recorded with the capture layer above
wine_placed and then replayed:

    capture   ~26 KiB (26508-26519 bytes over runs; the probe's own allocations vary a little),
              gfxrecon-info exit 0, frames 0 (the probe presents nothing), allocations 4
              LZ4, device Adreno (TM) 830, target API 1.2.0
    capture   the probe's own 13 STEP lines all PASS under the capture layer - the layer does not
              disturb the placed map it is recording
    replay    exit 0, 1 placed map at 0x10000000 (`DD_PLACED map size=4194304 alias=0x10000000`),
              0 lines of VK_ERROR_DEVICE_LOST

The same capture without the decoder fix is the riddle above (rc 255, `VK_ERROR_MEMORY_MAP_FAILED`), so
the test discriminates.

## The replay step, exactly

Run over SSH (the shell already has the vendor session's environment: `XDESX_GPU_DIR`,
`VK_DRIVER_FILES`), from `~/cbt/r137`:

    # 1. the capture that matters, no window, frame-boundary sync
    bash desk.sh replay311            # -> capture/cap311.gfxr
    # equivalent, by hand:
    env XDESX_WINE_PLACED=1 XDESX_GPU_DIAGNOSTICS=1 DISABLE_WSI_LAYER=1 \
        VK_LAYER_PATH=$XDESX_GPU_DIR/placed \
        VK_INSTANCE_LAYERS=VK_LAYER_XDESX_wine_placed \
        ~/cbt/r137/gfxr/bin/gfxrecon-replay --log-level info \
        --swapchain offscreen --sync capture/cap311.gfxr

    # 2. the control capture - must survive
    bash desk.sh replay262            # -> capture/cap262.gfxr

    # 3. the same replay with a real window (needs the desktop terminal's DISPLAY=:19)
    bash desk.sh replay311_win

Options and why:

* `--swapchain offscreen` - gfxreconstruct fakes the surface and swapchain handles and drops presents,
  but the swapchain images are real driver allocations (`vulkan_offscreen_swapchain.cpp`,
  `CreateSwapchainResourceData`), so the draws, dispatches and copies run unchanged. No X server
  needed, which is what makes this runnable over SSH.
* `--sync` - "synchronize after each queue submission with `vkQueueWaitIdle`" (the tool's own help).
  Without it the device loss is noticed whenever the next wait happens, and the frame it is attributed
  to is not the frame that caused it.
* `DISABLE_WSI_LAYER=1` - see the chain section: the capture is already post-wsi.
* `-m remap`/`--memory-translation` is deliberately **not** used: it moves the captured device
  addresses, and the placed addresses are exactly what wine_placed is asked to honour.
* `--remove-unsupported` is not needed while wine_placed is present (it advertises the same features
  the capture enabled). If `vkCreateDevice` fails in the replay with
  `VK_ERROR_FEATURE_NOT_PRESENT`/`VK_ERROR_EXTENSION_NOT_PRESENT`, that is the first thing to add -
  and then to distrust, because it silently drops captured state (`--remove-unsupported` removes
  unsupported extensions and features from instance and device creation parameters).

What the outcomes look like:

| result line | meaning |
|---|---|
| `REPRODUCED` | `VK_ERROR_DEVICE_LOST` in `out/<run>/replay311.log` - the same loss without Wine, Unity or Steam; `gfxrecon` also prints `API call at index: N ... vkQueueSubmit returned error value VK_ERROR_DEVICE_LOST` |
| `SURVIVED` | exit 0, no loss: the capture is below the wsi layer, or the offscreen swapchain removed the work that kills it - try `replay311_win` next |
| `BROKEN` | a non-device-lost failure (a `[gfxrecon] FATAL` line): `vkMapMemory2 ... VK_ERROR_MEMORY_MAP_FAILED` = the old decoder or wine_placed missing; `vkCreateDevice` errors = features |
| capture `NOTREACHED` | no `$out/<step>.capture.log`: the layer did not load in the game's process |
| capture `NOCAPTURE` | layer log present, no/empty `.gfxr`: the disk, not the driver |

## Narrowing, once the replay reproduces the loss

1. **Which frame.** `bash desk.sh quit_at N` replays with `--quit-after-frame N --sync`, which stops
   after the replay has passed frame N (`--quit-after-frame` takes a value in this tag but is missing
   from `--help`; the documented spelling of the same thing is
   `--measurement-frame-range <start>-<end> --quit-after-measurement-range`, plus
   `--flush-measurement-range` to flush and wait at both ends of the range). Walk N over the last
   frames of the capture (the capture's frame count is in `info`); the first N whose log has
   `VK_ERROR_DEVICE_LOST` is the frame containing the killer submission, the last N that survives is
   the last good frame. Interactive variant: `--paused` (or `--pause-frame N`) and step frame by frame
   from that terminal.
2. **A smaller capture, if replaying from frame 1 is slow or unstable.** Re-run the game once with
   `GFXRECON_CAPTURE_FRAMES="<a>-<b>"` (comma-separated ranges, 1-based, each range becomes its own
   file). This is a second game run, so it is the fallback, not the first move.
3. **Which call.** `bash desk.sh dump_range <a-b>` runs
   `gfxrecon-convert --frame-range a-b --output <json>`; note that convert's frames are **zero-indexed
   and inclusive** and that frame 0 must be included to get the trim trace state. It counts
   `vkCmdDraw*`/`vkCmdDispatch*` and prints the last twenty with the API-call index next to each. The
   killer is almost always a draw or dispatch in the last command buffer of the dead frame, so that
   window is where to look.
4. **What was in that draw.** `gfxrecon-replay --dump-resources <file>.json --dump-resources-dir
   out/dump` - the json names the blocks (draw/dispatch index ranges and per-block options) and
   gfxrecon dumps the pipeline, descriptors, buffers and images of each call in them; format in
   `docs/vulkan_dump_resources.md` of the tag. Compare the dumped inputs of the last surviving draw
   against the first killing one.
5. **Two controls while narrowing.** `replay262` (the 2.6.2 capture) must survive: if it also loses the
   device in replay, the capture or the replay path is wrong, not the game. And an offscreen
   reproduction should be checked once against `replay311_win` before being believed - the present path
   is the one thing offscreen does not replay.

## What is uncertain

* **Whether the capture layer leaves the bug intact.** It is an interposing layer with page-guard
  memory tracking. Measured: with it loaded, buffer memory requirements come back page-aligned (4096
  instead of 256 for the probe's buffers, `GFXRECON_PAGE_GUARD_ALIGN_BUFFER_SIZES=1` by default), which
  changes the sizes and offsets DXVK's allocator works with. That alone could move the loss. If
  `cap311` gets no `LOST` verdict, the next run is `CAP_EXTRA=GFXRECON_PAGE_GUARD_ALIGN_BUFFER_SIZES=0`,
  then `CAP_EXTRA=GFXRECON_MEMORY_TRACKING_MODE=assisted` (no page guard at all, but it trusts
  `vkFlushMappedMemoryRanges` and can miss coherent writes).
* **Two Vulkan clients, one capture file.** `GFXRECON_CAPTURE_FILE` is not per-process, and Steam's
  environment reaches `steamwebhelper` too. `GFXRECON_CAPTURE_PROCESS_NAME` cannot separate them here:
  the layer matches `/proc/self/cmdline[0]` exactly (`capture_manager.cpp:250`), which under Wine is
  the wine binary, not `Townscaper.exe`. So: read `gfxrecon-info`'s `Application exe name` in the
  capture report before trusting the file. (The Media Foundation DXVK device of a Proton prefix lives
  in the game's own process, so that one is not a second writer.)
* **The game inside the container.** The layer is built on the guest's glibc (2.43) and the container
  uses the host's libraries in this stack - round 130 proved it for a host-built validation layer. That
  is precedent, not proof for this binary; `ldd` in the guest is clean, but only the run loads it
  through pressure-vessel.
* **Whether the loss reproduces in replay at all.** The capture is below the wsi layer, and offscreen
  replay drops presentation. If `replay311` survives and `replay311_win` does not, the loss involves the
  present path and the bisect has to be done on the windowed variant.
* **`gfxrecon-optimize` was built, not used.** For a loss capture it buys little (it optimizes for
  replay speed, not size) and it would need the decoder fix to survive the placed maps; it is there
  because the brief asked for it.
* **Not run here:** the game, Steam, and any windowed replay (no X server on this SSH session
  `DISPLAY` - `xdpyinfo :19` fails from SSH, the desktop's own terminal has it).

## Files

- `linux/vendor-wsi/gfxr/build.sh` - the VM build, and the one-line decoder change it applies
- `linux/vendor-wsi/desk-r137.sh` - the phone side, copied to `~/cbt/r137/desk.sh`
- `~/cbt/r137/gfxr/{layer,bin}/` - the built capture layer, manifest, and tools (guest)
- `~/cbt/r137/tiny/` - the tiny capture and its replay logs (guest)
- `~/cbt/r137/layerdbg/` - the throwaway wine_placed build with the `DD_DBG` line that named the
  decoder bug (guest; never installed)
