# Round 142 - why DXVK 3.1.1 exits at its first allocation under the capture layer

## What was wrong

Round 138's cap311 ran for 17 s, painted nothing, lost no device and wrote a capture with **0 frames and 0
allocations**. Its Proton log has one line about it and the capture layer has none, because the call never
returned:

    err:vulkan:vkAllocateMemory Exception 0xc0000005 in Unix call.

The two steps differed in exactly one thing that touches `vkAllocateMemory` - DXVK's own feature line:

    cap311  (DXVK 3.1.1)   info:    bufferDeviceAddress            : 1
    cap262  (DXVK 2.6.2)   info:    bufferDeviceAddress            : 0

With `bufferDeviceAddress` enabled and a driver that reports `bufferDeviceAddressCaptureReplay` - this vendor
ICD does, `vulkaninfo` says `bufferDeviceAddressCaptureReplay = true` - the capture layer does two things:

* `framework/graphics/vulkan_device_util.cpp`, `EnableRequiredBufferDeviceAddressFeatures`: it turns the
  **capture-replay half of the feature on itself** at `vkCreateDevice`, whether or not the application asked
  for it;
* `framework/encode/vulkan_capture_manager.cpp`, `OverrideAllocateMemory`: for every
  `VkMemoryAllocateFlagsInfo` with `VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT` it **adds**
  `VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_CAPTURE_REPLAY_BIT`, calls down, and then asks for the allocation's
  opaque capture address.

On this stack the added bit cannot be honoured, because DXVK's buffers are not the driver's memory. DXVK's
own log names the types it allocates buffers from - `Memory type mask for buffer resources: 0x12`, i.e. types
1 and 4 - and the placed layer's line names the same two as its blob types - `blob_types=00000012`. For those
the placed layer imports an `AHardwareBuffer` (`placed/ahb.inc`, `import_blob`), and an import has no device
address to keep: `vkAllocateMemory` answers `VK_ERROR_INVALID_OPAQUE_CAPTURE_ADDRESS`.

So under the capture layer a DXVK that enables `bufferDeviceAddress` cannot make **any** allocation. DXVK gets
no buffer, the device is unusable, Unity has no swapchain, and the game is gone before its first frame. That
is round 138's cap311 precisely - and it also explains the shape of that capture: 1111 recorded calls of
format probing, then nothing.

## How it was measured, without the game

`probes/capture-replay-probe.c` (`linux/vendor-wsi/probes/`) makes that one call in whatever layer chain it is
given: instance, device with `bufferDeviceAddress` on and - with `--replay 0`, which is DXVK's shape - no
capture-replay request, a buffer, and then one `vkAllocateMemory` per memory type the buffer allows, with a
`VkMemoryAllocateFlagsInfo` holding `DEVICE_ADDRESS` (`+ CAPTURE_REPLAY` only if asked). It also enables
`VK_EXT_map_memory_placed` + `VK_KHR_map_memory2`, which is the one thing the placed layer asks of its client
- without them the layer does nothing at all and the probe would have measured the driver alone (that trap
cost an hour this round: the same probe in the same chain printed no `DD_PLACED device active` line until the
two extensions were in the device).

Measured on the phone's vendor driver (Adreno 830, api 1.3.284):

| chain | flags reaching the driver | type 4 (blob, host-visible) | type 1 (blob, device-local) | type 0 / 3 (not blob) |
|---|---|---|---|---|
| `wine_placed` only | `DEVICE_ADDRESS` | `VK_SUCCESS` | `VK_SUCCESS` | `VK_SUCCESS` |
| capture layer above the wsi layer | `DEVICE_ADDRESS \| CAPTURE_REPLAY` (added by the layer) | **`VK_ERROR_INVALID_OPAQUE_CAPTURE_ADDRESS`** | **`VK_ERROR_INVALID_OPAQUE_CAPTURE_ADDRESS`** | `VK_SUCCESS` |
| the same + `GFXRECON_DISABLE_ADDRESS_CAPTURE_REPLAY=1` | `DEVICE_ADDRESS` | `VK_SUCCESS` | `VK_SUCCESS` | `VK_SUCCESS` |

Three things that table settles, one at a time:

* the **driver** is fine with the capture-replay bit - types 0 and 3 accept it, with the layer in the chain;
* the **import** is what cannot keep an address - types 1 and 4 refuse it, and they are exactly DXVK's buffer
  types;
* the **capture layer is the only source of the bit** - the probe never asks for it (`--replay 0`), and
  turning the layer's half off makes the same call succeed.

`gfxrecon-convert` on the probe's own captures adds one fact that matters for anyone reading a capture later:
**the capture records the application's arguments, not the layer's modification.** Both shapes' files hold
`vkAllocateMemory` with `"flags": "0x00000002"` (the application's `DEVICE_ADDRESS`) and
`"memoryTypeIndex": 4`; what differs is only what the call came back with - `"return":
"VK_ERROR_INVALID_OPAQUE_CAPTURE_ADDRESS"` in the failing shape, `"return": "VK_SUCCESS"` and
`Total allocations: 1` in the fixing one. So the added bit is invisible in the file by design, and no amount of
reading round 138's cap311 with `gfxrecon-convert` could have found it: the capture of a failing step looks
like a correct application call that the driver refused, and the game's file did not even get that far (the
layer writes a call's packet after the call returns, and Wine's exception meant it never did).

What the probe cannot explain, and does not pretend to: the game's log says **access violation**, the probe
gets a **VkResult**. Same call, same invalid combination reaching the placed layer; the difference is Wine's
SEH around the unix call and a 32-bit process under FEX, and the shape of DXVK's own allocations (dedicated
memory, exportable mappings). The probe reproduces the mechanism and the fix, not Wine's rendering of the
failure.

## The fix: one option, one patch in `gfxr/build.sh`

    GFXRECON_DISABLE_ADDRESS_CAPTURE_REPLAY=1

read by the round 142 build of the capture layer. `linux/vendor-wsi/gfxr/build.sh` applies it to
`framework/graphics/vulkan_device_util.cpp` (idempotent, next to the round 137 placed-address fix):

    if (!util::platform::GetEnv("GFXRECON_DISABLE_ADDRESS_CAPTURE_REPLAY").empty())
        return VK_FALSE;        // bufferDeviceAddressCaptureReplay stays as the application asked for it

`VK_FALSE` propagates into `result.feature_bufferDeviceAddressCaptureReplay`, so `OverrideAllocateMemory`
neither adds the bit nor asks for an opaque address - `vkAllocateMemory` becomes the call the game really
makes. The layer logs a warning when the option is set, which is also how the desk proves the variable reached
the game's process (`NOTAPPLIED` otherwise).

An environment variable rather than a layer setting because it changes nothing for stacks whose driver can do
this, and because the round's whole question was whether this is a stack defect rather than a capture
misconfiguration. What is given up: the opaque capture addresses. Every call and every address the
application used is still recorded, and replay switches itself to address replacement when a capture has no
capture-replay addresses (`vulkan_replay_consumer_base.cpp`, `UseAddressReplacement`) - which is the same
position a capture on a driver without the feature has always been in.

Built in the `mesa2604` VM by `~/r142/build.sh` (`WORK=$HOME/r137`, `JOBS=2`): the source tree and the CMake
build directory have to stay where CMake created them (a copied build directory fails with "the current
CMakeCache.txt directory is different"), so the build is incremental over round 137's tree - 9 ninja steps, one
rebuilt object. Products in the VM at `~/r142/out/`:

    layer/libVkLayer_gfxreconstruct.so   5516872  65b006690d62da49...   (was 41d7ea4048df09aa...)
    bin/gfxrecon-{replay,info,convert,optimize}     (rebuilt, same versions: 1.0.5-unknown (df6c07a*))

`desk.sh facts` prints the occurrence count of the option's name in the staged layer, so "is this the round 142
build" is a number and not a hope.

## The desk (`linux/vendor-wsi/desk-r142.sh` -> guest `~/cbt/r142/desk.sh`)

Sources `~/cbt/r126/desk-lib.sh` unchanged. Round 138's capture environment, its ordering (capture layer as an
implicit manifest above the wsi layer), its uncompressed+flushed captures and its verdicts are kept, with:

| mode | what it does |
|---|---|
| `cap311` | Proton's DXVK 3.1.1, capture above the wsi layer, the option on, 60 s, whole run captured |
| `cap311_off` | the same step **without** the option - the A/B that makes the fix a measurement in the game |
| `cap262` | the game's 2.6.2, same capture, frames 1-600 then the layer closes the file - the control |
| `probe` | `capture-replay-probe` in four shapes: placed only / capture without the option / with it / type 1 - no game, no owner |
| `vcheck [logdir]` | the version test against round 138's saved logs (see below) - the desk bug this round fixed |
| `capenv` | the environment a capture step hands Steam, both shapes, diffed - no game |
| `chain`, `tiny`, `tiny_below`, `tiny_above` | unchanged from round 138: the loader's order, and the swapchain-owning stand-in |
| `info [f]`, `ll`, `facts` | what is staged, what a capture contains |
| `replay311 [f]`, `replay311_win [f]`, `replay262 [f]`, `quit_at <n> [f]`, `dump_range <a-b> [f]` | replay, offscreen / windowed, and the narrowing steps |
| `all` | facts, chain, probe, vcheck, then cap311, cap311_off, cap262, info (~6 min: 60 + 60 + 90 s of game); the no-display checks run first, so a run in the wrong terminal still reports before it refuses |

New verdicts: `NOTAPPLIED` (frames, but the layer's log has no line about the option, so it never reached the
game's process) next to round 138's `EMPTY` / `CHAINWRONG` / `UNREADABLE` / `NOTREACHED` / `NOCAPTURE`. A run
that paints is still judged by the library's `LOST`/`ALIVE` plus the paint probe, and `CAPTURED` reports the
frame count and the file size.

One more fix, forced by this round: `replay_env` now sets **`XDESK_WINE_PLACED`** (one X) - that is the
variable the placed layer reads (`strings` on the bundle's `libxdesx-wine-placed.so`, and `xdesk-wine-vulkan`
sets it). Round 137/138's `XDESX_WINE_PLACED` is read by nothing, and it is why those replays needed the layer
to be named in `VK_INSTANCE_LAYERS` to do anything. Both are set now, so the old behaviour of a replay is
unchanged.

And one that the first run of `chain` exposed: `chain_mode` loads the capture layer on purpose (that is the
order being measured) but named no capture file, so the layer wrote a default-named capture of `vulkaninfo`
into the current directory - round 138 left two of those behind. It now points the layer at `$out/chain.gfxr`
and prints its size, so a chain check leaves nothing outside its own run directory.

## The desk bug the brief named: cap262's "MISMATCH"

Round 138's version test took the **first** `DXVK: v...` line of the Proton log and compared it. One
`PROTON_LOG` covers every process of the prefix, and Proton's own DXVK - the Media Foundation device, version
3.1.1 - prints its line before the game's 2.6.2 does:

    cap262.proton.log   v3.1.1-235-gf90f1bf180f4135-GE-Proton(dirty)     <- Proton's own
                        v2.6.2                                            <- the game's, what was placed

The check is now "does any of the lines start with the placed version" (`dxvk_lines` / `version_check` in the
desk), and each step prints all the lines it saw. Exercised against round 138's saved logs rather than only on
a run that costs two minutes of game (`desk.sh vcheck`):

    cap262           asking 2.6.2  expect match  got match   v3.1.1-235-gf...-GE-Proton(dirty) v2.6.2
    cap262-ask311    asking 3.1.1  expect match  got match   (the same two lines)
    cap311           asking 3.1.1  expect match  got match   v3.1.1-235-gf...-GE-Proton(dirty)
    cap311-ask262    asking 2.6.2  expect no     got no
    cap311-ask310    asking 3.1.0  expect no     got no
    cap262-ask263    asking 2.6.3  expect no     got no
    RESULT vcheck PASS

The limit that leaves, stated in the desk too: a step that placed 2.6.2 in a prefix whose log also names 3.1.1
is accepted on the strength of the 2.6.2 line, and nothing in the log alone proves which device that line
belongs to. `facts`/`ll` carry the hashes of what was placed, and the step now prints every line.

## What was exercised on the phone (no game, no Steam, no owner)

* `bash -n` clean; `desk.sh bogus` -> usage, rc 2; `desk.sh ll` -> the game directory holds the pinned 2.6.2
  pair.
* `desk.sh probe` -> `REPRODUCED and FIXED`: placed `VK_SUCCESS`, capture without the option
  `VK_ERROR_INVALID_OPAQUE_CAPTURE_ADDRESS`, with the option `VK_SUCCESS` on type 4 and on type 1; the fixing
  shape's own capture holds 1 allocation, the failing shape's 0.
* `desk.sh tiny` -> `tiny_below REPRODUCED` (0 frames, 0 `vkCreateSwapchainKHR`) and `tiny_above FIXED`
  (6 frames, 2 `vkCreateSwapchainKHR`, replay `SURVIVED`) - the new layer did not regress round 138's ordering
  fix or the replay path.
* `desk.sh chain` -> `VK_LAYER_LUNARG_gfxreconstruct / VK_LAYER_window_system_integration /
  VK_LAYER_MESA_device_select / VK_LAYER_XDESX_wine_placed`, verdict `ABOVE`.
* `desk.sh vcheck` -> `PASS` (the table above).
* `desk.sh capenv` -> 10 assignments with the fix, 9 without; the diff is exactly
  `GFXRECON_DISABLE_ADDRESS_CAPTURE_REPLAY=1` plus the step's own file names.
* `desk.sh facts` -> layer `65b006690d62da49`, "1 occurrence(s) of the option's name in the staged layer: the
  round 142 build".
* `desk.sh cap311` over SSH -> `NO DISPLAY - run this step in the desktop's own terminal`, with `pgrep`
  confirming no Steam and no `Townscaper.exe` was started.
* `desk.sh all` over SSH -> facts, chain, probe and vcheck all run and report (`option count 1 ... the round
  142 build`, `chain ABOVE`, `probe REPRODUCED and FIXED`, `vcheck PASS`) and the run then stops at
  `NO DISPLAY` without starting anything - the owner's order, half of it exercised here.
* `ls -l ~/cbt/r142/desk.sh` -> `-rwxr-xr-x`.
* Staged in `~/cbt/r142/`: `desk.sh`, `capture-replay-probe.c` + `bin/capture-replay-probe`, `gfxr/` (the round
  142 build; round 138's copy moved to `gfxr-r138/`), `include/` (Vulkan headers **and** `vk_video/` - the
  headers r138 staged lack the video ones, so nothing compiles against them without this),
  `headless-swapchain.c`, `testwsi.c` + `testwsi/`, `implicit/` (written per capture step), `capture/`, `out/`.

## What is uncertain

* **Whether the game now paints and reaches the device loss.** The allocation the layer broke no longer breaks,
  and nothing else this round changed, but only a run can say. If `cap311` comes out `EMPTY` again, read the
  layer log for the option's warning line first: with it present and still 0 frames, the next knobs are round
  137's `CAP_EXTRA=GFXRECON_PAGE_GUARD_ALIGN_BUFFER_SIZES=0` and then
  `CAP_EXTRA=GFXRECON_MEMORY_TRACKING_MODE=assisted` (page guard aligns buffer memory requirements to 4096
  instead of 256, measured in the probe's output, which changes DXVK's allocator sizes).
* **Whether the option reaches the game's process.** Pressure-vessel forwards the environment as it does for
  `VK_LAYER_PATH`/`VK_ADD_IMPLICIT_LAYER_PATH` (round 130/138 measured those), but this variable has never been
  forwarded anywhere. The layer's own warning line is the test, and the desk reports `NOTAPPLIED` if it is
  missing instead of quietly capturing without the fix.
* **The exact instruction that faults in the game.** Measured: the call, the chain, and the stack's answer to it
  (`VK_ERROR_INVALID_OPAQUE_CAPTURE_ADDRESS` on the blob types). Not measured: where Wine's `0xc0000005` comes
  from - whether the driver faults on a later, DXVK-retried allocation shape or whether DXVK's own failure path
  does. A capture of the failing step cannot answer it either, because the layer writes a call's packet after
  the call returns.
* **The capture is not the game's device-fault any more.** With the option on, the capture layer no longer asks
  for opaque addresses, so a replay of cap311 replays through address replacement rather than capture-replay
  addresses. That is the standard path for drivers without the feature, but it means a replay's BDA values are
  remapped rather than preserved - worth knowing before bisecting a loss that involves buffer device addresses.
* **Two DXVK lines in one log.** The version test accepts any line, so it cannot tell Proton's Media Foundation
  device from the game's when both are present (round 138's cap262 log). The file hashes remain the only proof
  of what was placed.
* **Not run here:** the game, Steam, any windowed replay, and any replay at all - this round ends at a capture
  that has to be made first.

## Files

- `linux/vendor-wsi/desk-r142.sh` - the phone side, copied to `~/cbt/r142/desk.sh` (`-rwxr-xr-x`)
- `linux/vendor-wsi/gfxr/build.sh` - the round 137 decoder fix and the round 142 capture-replay fix
- `linux/vendor-wsi/probes/capture-replay-probe.c` - the allocation, in whichever chain it is given
- `linux/vendor-wsi/probes/README.md` - the section "The allocation the capture layer adds to vkAllocateMemory"
- `~/cbt/r142/` (guest): `desk.sh`, `bin/capture-replay-probe`, `gfxr/{layer,bin}` (round 142 build),
  `gfxr-r138/` (round 138's, kept for comparison), `include/`, `implicit/`, `capture/`, `out/<run>/`
- `~/r142/` (mesa2604 VM): `build.sh`, `build.log`, `out/` (the build products; the tree and CMake build
  directory are round 137's, `~/r137/{src,build}`)
- `~/cbt/r138/` untouched (read only: its logs are `vcheck`'s fixture)
