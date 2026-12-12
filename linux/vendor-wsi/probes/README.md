# Measuring the Chrome path

Use a dedicated Chrome profile and a loopback CDP endpoint. Record the browser version, renderer, X11 drawable extent, WebGL viewport, display refresh, orientation, power and temperature. Keep the same Aquarium assets, camera settings, output size and window state. Alternate run order. The Android Chromium build may also differ from Ubuntu Chrome.

On the test host, forward the dedicated endpoint, open the local Aquarium page with numFish=20000, canvasWidth=1024, canvasHeight=1024 and fitWindow=false. Run:

```sh
python3 capture.py 43872 trace.json > sample.json
python3 chrome-trace.py trace.json > stages.json
```

The capture requires Python websocket-client. It reloads the Aquarium tab, warms up for ten seconds, captures twenty seconds, removes its instrumentation and reloads. Capture a second run without tracing to check measurement overhead. GPU timer results are available only when the WebGL implementation exposes the disjoint-timer extension. Sampling includes commands in the instrumented animation callback; downstream Viz, X11 and display work need separate measurements. Callback wall time includes waits. Thread CPU values are reported only for events providing thread duration, and nested event totals cannot be added together.

Compare Ubuntu ANGLE/Vulkan on Turnip and Qualcomm, then ANGLE/OpenGL via Zink where output is correct. Compare Android Chrome at the same resolution with the same trace. Look at renderer main-thread submission, GPU-process command handling, frame completion and X Present idle. A long submit call alone does not establish CPU saturation. Compare warm-frame medians and tails across runs before changing synchronization.

## X11 presentation, one client, every wait bounded

`present-probe.c` asks the X11 side of the same stack a game uses: does a Vulkan client get a surface, a swapchain
and its images back, under whichever driver and layers the session has. It asks the way DXVK (v3.1.x) does -
`minImageCount + 1` images, FIFO, colour-attachment and transfer-destination usage, a `VkPresentIdKHR` per present, a
`VkSwapchainPresentFenceInfoKHR` present fence, `vkWaitForPresentKHR` afterwards, and `vkAcquireNextImageKHR` for the
next image - so a path that works for a browser's GL client but not for a game shows up here.

Every wait it makes has a timeout, and the verdict says which one expired: `acquire` (the swapchain stopped handing
images back, i.e. a presented image whose `PresentIdleNotify` never came), `fence` (the present fence never
signalled), `present_wait` (the present id was never delivered), `gpu` (the submit fence never signalled), `pixels`
(the last frame never reached the window). Nothing hangs: a stall is a FAIL line and an exit code.

Build it on the phone - the image has `libvulkan1`, not `libvulkan-dev`, so the Khronos headers go in a directory of
their own (round 103 used `~/cbt/r103/inc/vulkan`, `vulkan_xlib.h` included):

```sh
gcc -O2 -Wall -Wextra -Wno-missing-field-initializers -std=gnu11 -I ~/cbt/r103/inc \
    -o present-probe present-probe.c -l:libvulkan.so.1 -lX11
./present-probe --frames 300          # a visible 320x200 window at 48,48
./present-probe --frames 300 --unmapped   # into a window the server never maps
./present-probe --frames 300 --size 2560x1600   # the swapchain a fullscreen game gets
```

Round 125 added the shapes that make it a switch tester as well (`--id2`, `--no-wait`, `--no-maintenance`,
`--inflight N`, `--seconds N`, `--features`; exit code 3 for `VK_ERROR_DEVICE_LOST`), and the desk's `probe` step is
the four of them against the layer with `XDESK_WSI_HIDE_EXT` - see the round-125 section of the area's README for the
tokens and the measurements.

`--unmapped` is not a curiosity: Unity creates its swapchain before it maps its window, and an X11 Present into a
window with nothing on screen is the one case where the server has no copy to make.

`--size` is the other half of the same question (round 105): a fullscreen game's four swapchain images are four
AHardwareBuffers the size of the screen, and the vendor path allocates, imports and X-server-composites each one. At
320x200 that path is measured on 256 kB per image instead of 16 MB (`xdesx-ahb: attach 2560x1600` in the client's
stderr is that allocation). Nothing about the GPU work changes with the size, so a verdict that differs from the small
run is the allocation, not the present.

## The placed layer's memory, measured by the GPU

`placed-memory-probe.c` asks the question a device loss asks, with no Wine and no game in the way: the pages the CPU
writes through the placed layer's low alias, are they the pages the GPU reads? It allocates the way DXVK does (a
buffer whose requirements the layer adjusts, `VK_EXT_map_memory_placed` enabled, so the layer's emulation is on),
maps the CPU-visible one the way Wine does — `vkMapMemory2` with `VK_MEMORY_MAP_PLACED_BIT_EXT` and an address the
caller reserved below 4 GiB — and then submits two transfers and a texture: the GPU copies what the CPU wrote into
driver memory, fills a mark the CPU reads back through the alias, and finally the CPU's pixels go through a
`vkCmdCopyBufferToImage`/`vkCmdCopyImageToBuffer` pair, which is the pair a Unity texture load is.

```sh
gcc -O2 -Wall -Wextra -Wno-missing-field-initializers -std=gnu11 -I ~/cbt/r106/inc \
    -o placed-memory-probe placed-memory-probe.c -l:libvulkan.so.1
./placed-memory-probe                              # the driver's own memory: the control
xdesx-wine-vulkan ./placed-memory-probe             # the bundle's placed layer
./placed-memory-probe --size 268435456              # 256 MiB, the chunk size a game's buffers come in
./placed-memory-probe --hold 90                     # keep submitting for 90 s
```

`--hold` is the answer to "does the device die on its own where the game runs" (round 107): after the first pass it
repeats the transfer and a fresh 256×256 image round trip until the time is up, printing only the failing round, and
ends with one `STEP hold` line and the round count. Inside Steam's pressure-vessel container, with the placed layer in
front of it, 29 362 rounds in 90 s pass; outside, 30 140. A loss that needs the game's own work therefore cannot be
reproduced by holding the device busy in that environment.

Inside the container the layer has to be named in `VK_LAYER_PATH` (`VK_LAYER_PATH="$XDESK_GPU_DIR/placed" ./placed-memory-probe`):
pressure-vessel sets `VK_LAYER_PATH` itself, and the loader ignores `VK_ADD_LAYER_PATH` when it is set.

Needs a vendor session's environment (`VK_DRIVER_FILES`, `XDESK_GPU_DIR`, `ANDROID_ROOT`) and no display. On the
Xiaomi 15 Ultra (the bundle built after round 105 — placed layer `7df677de…`, `blob_bits=0x12`) every size from
64 KiB to 256 MiB passes, and the CPU's pointer is the address the caller reserved. With `XDESK_GPU_DIAGNOSTICS=1`
the layer's own lines say what it did (`DD_PLACED blob size=… type=… host=…`, `DD_PLACED map size=… alias=… native=…`).

The same probe without the placed layer is the control for the other half of round 105: the driver does not offer
`VK_EXT_map_memory_placed` at all (`extension VK_EXT_map_memory_placed not offered`), which is why a 32-bit Wine
process cannot map Vulkan memory there, and why "the game without the placed layer" never renders.

## The dedicated-allocation contract an AHB buffer carries (round 133)

`ahb-dedicated-probe.c` asks the question validation asked: the placed layer creates DXVK's buffers with
`VkExternalMemoryBufferCreateInfo{handleTypes = ANDROID_HARDWARE_BUFFER}` and binds them at offsets into an
imported AHB, which the driver reports as needing a *dedicated* allocation - `VUID-vkBindBufferMemory-buffer-01444`
on every bind, in DXVK 2.6.2 and 3.1.1 alike. Three measurements, no Wine: what the driver reports per usage
(with and without that chain), whether the data survives at offsets 0..¾ of an allocation for 64 KiB..64 MiB and
both blob types, and the same with plain buffers. Reads back through a GPU copy into driver staging memory (works
for the device-local blob type), `vkMapMemory`, and the placed-style dma-buf alias below 4 GiB:

```sh
gcc -O2 -Wall -Wextra -Wno-missing-field-initializers -std=gnu11 -I ~/cbt/r133/inc \
    -o ahb-dedicated-probe ahb-dedicated-probe.c -l:libvulkan.so.1 -ldl
./ahb-dedicated-probe                    # 25 STEP lines, exit 0 when every case passed
./ahb-dedicated-probe --only props       # just the contract, per usage
./ahb-dedicated-probe --only export      # the alternative route; the driver refuses it (see below)
```

Measured on the Xiaomi 15 Ultra (vendor driver, `blob_bits=0x12`): every DXVK buffer usage is
`EXPORTABLE|IMPORTABLE` as an AHB, `DEDICATED_ONLY` is *not* in those properties, and the buffer created with the
chain reports `requires/prefers = 1/1` while the same buffer without it reports `0/0` - the contract is the chain,
not the driver's policy. Both shapes keep the data correct at every offset and size (the driver tolerates the
violation as well as the plain shape), so the difference is which one an application can honour: DXVK suballocates
and cannot allocate one `VkDeviceMemory` per buffer. The driver's own memory cannot be exported instead
(`OPAQUE_FD`: `EXPORTABLE|IMPORTABLE|DEDICATED_ONLY`, and the bind is refused with
`VK_ERROR_INVALID_EXTERNAL_HANDLE` even when the allocation is dedicated; `DMA_BUF_EXT`: not exportable), so an
AHB import - which `VUID-VkBindBufferMemoryInfo-memory-02985` exempts from matching the buffer's handle types -
is the only route to the low alias, and the layer must not ask the buffer to be external. That is what
`placed/qualcomm.patch` now does.

One trap in this stack: Khronos validation cannot follow an AHB import made by the *application* - it jumps to
address 0 inside the import (`CRASH signal 11 at (nil)` from the probe's own handler), so the VUIDs are
reproduced at application level through the layer, and a probe that imports an AHB itself must run without it.

## What DXVK 3.x uses that DXVK 2.6.x never did (round 114)

Three probes for one question: Townscaper loses the device (`VK_ERROR_DEVICE_LOST`, ~20 s in) with Proton's DXVK
3.1.1 and runs with the game-local DXVK 2.6.2, on the same driver, the same container and the same game. DXVK
enables every extension it knows about that the driver offers, so the way to ask "which one does this driver break?"
is to stop advertising it.

`list-extensions.c` prints what the loaded ICD actually offers — device, API and driver version, then one name per
line — because DXVK's own choices depend on that list, not on ours. No window, no layer, no game:

```sh
gcc -O2 -Wall -Wextra -std=gnu11 -I ~/cbt/r115/inc list-extensions.c -l:libvulkan.so.1 -o list-extensions
./list-extensions                          # ICD + the vendor WSI layer: Adreno (TM) 830, api 1.3.284, 170 extensions
DISABLE_WSI_LAYER=1 ./list-extensions      # the ICD alone: 160; the ten in between are the layer's own
./list-extensions --names                  # just the names of the first device
```

`extmask-layer.c` hides named device extensions from the client — the name, and the feature and property structs that
carry its capabilities, out of `vkGetPhysicalDeviceFeatures2`, `vkGetPhysicalDeviceProperties2` and `vkCreateDevice`.
It is the only way to answer the question for a client that is already built: DXVK picks its paths at device creation,
and no configuration option covers most of them. Naming the layer only in `VK_INSTANCE_LAYERS` does nothing on loader
1.4 and later (it was removed); it has to be in `VK_LOADER_LAYERS_ENABLE`:

```sh
gcc -O2 -Wall -Wextra -Werror -std=gnu11 -fPIC -fvisibility=hidden -shared -I ~/cbt/r115/inc \
    extmask-layer.c -ldl -lpthread -o libVkLayer_xdesx_extmask.so
XDESX_EXTMASK=VK_EXT_sample_locations VK_LAYER_PATH=$PWD \
  VK_LOADER_LAYERS_ENABLE=VK_LAYER_XDESX_extmask ./client
```

It carries its own layer name (`VK_LAYER_XDESX_extmask`), so the bundle's WSI layer stays exactly as shipped and the
mask is one extra layer in front of it. Its manifest is `VkLayer_xdesx_extmask.json`; inside Steam's pressure-vessel
container the path has to be in both `VK_LAYER_PATH` and `VK_ADD_LAYER_PATH` (see `../README.md`). It prints one line
per process to stderr (`xdesx-extmask: hiding N extension(s), unlinking M struct type(s)`) — that line in a log is the
only proof that a mask reached a process.

`mask-probe.c` is the client that asks whether a mask is *complete*: it chains all seven 3.1-only feature structs into
`vkGetPhysicalDeviceFeatures2`, creates a device asking for what came back, enables every advertised extension, and
prints which names are advertised, which features each struct holds, the sample-locations properties and the
`vkCreateDevice` result. It needs no window:

```sh
gcc -O2 -Wall -Wextra -std=gnu11 -I ~/cbt/r115/inc mask-probe.c -l:libvulkan.so.1 -o mask-probe
./mask-probe                                                     # the driver alone
XDESX_EXTMASK=<names> VK_LAYER_PATH=$PWD VK_LOADER_LAYERS_ENABLE=VK_LAYER_XDESX_extmask \
  ./mask-probe                                                   # through the mask
DISABLE_WSI_LAYER=1 ... ./mask-probe                              # and with the layer's own ten extensions gone
```

Round 115's numbers: a mask that only drops names leaves every feature at `1`; the version in this directory makes the
three ICD-owned ones `0`, and the five the vendor WSI layer implements itself stay `1` until the WSI layer is out of
the chain too. `desk.sh verify` runs the three combinations.

`sample-locations-probe.c` isolates the one DXVK 3.x path that a game with MSAA hits on its first frames: 4× MSAA in
dynamic rendering with the centered `vkCmdSetSampleLocationsEXT` grid DXVK asks for when a game's MSAA pipeline must
not actually multisample. It needs no window, so it runs over SSH, and its three variants separate the extension from
the MSAA work itself:

```sh
gcc -O2 -Wall -Wextra -std=gnu11 -I ~/cbt/r114/inc sample-locations-probe.c -l:libvulkan.so.1 -o sample-locations-probe
./sample-locations-probe --no-sample-locations --frames 300      # the control
./sample-locations-probe --frames 300                            # what DXVK 3.1 does
./sample-locations-probe --frames 300 --depth                     # + a sample-locations-compatible depth target
```

300 frames in each variant pass on the Adreno 512.800.71 stack (round 114), so `VK_EXT_sample_locations` alone is not
the loss; `desk.sh probe` runs all three, and the game-side `m_sample` step asks the same question in the game's own
shape.

## Did the game paint its title screen

`paint.c` is the desk's independent half of a verdict: a window grab of the game's own window on a 64×64 grid,
because "no device loss" and "the game is alive" are not the same as "there is a picture".

```sh
gcc -O2 -Wall -Wextra -std=gnu11 paint.c -lX11 -o paint
./paint --pid 31209            # the largest window that pid owns
./paint --name Townscaper      # by WM_NAME when the pid is not known
./paint --all                  # every viewable window, one line each
```

One line per window — `paint 0x5200001 pid=31178 name="Townscaper" size=2560x1600 nonblack=100.0% colours=12
mean=2c595e` — and exit 0 when something was sampled. It needs the session's DISPLAY, so it runs in the desktop
terminal as part of `desk.sh`, not over SSH.

## Running a dumped shader on the driver (round 121)

`spirv-run.c` is the shader-level half of "the game loses the device with DXVK 3.x and not with 2.6.2": it runs a
dumped module in a real graphics pipeline on whatever ICD is loaded and says whether the device survived. A dumped
module is not a triangle — it expects descriptor sets where it decorates them, a push-constant block, and varyings at
the locations it reads — so the probe reflects all of that out of the module itself and binds the data a game would
have. `shader-set.py` derives its inputs from a `DXVK_SHADER_DUMP_PATH` dump (a vertex stub per fragment input
signature, a batch list, and every vertex/fragment link whose interface matches).

```sh
cc -O2 -std=gnu11 -pthread -I ~/cbt/inc -o spirv-run spirv-run.c -l:libvulkan.so.1   # libvulkan1, not -dev
./spirv-run --selftest --frames 30                    # no files: does this host answer at all
./spirv-run --spv fs.spv --spv stub.vert.spv --frames 60 --size 2560x1600
./spirv-run --batch list.txt --threads 8 --frames 200 --size 2560x1600   # the game's shape: 8 compiler
                                                                        # threads, each pipeline drawn as
                                                                        # soon as its compile lands
```

`--heap N` is how many descriptors a runtime sampler array gets (64 by default; the game's heap is bound once and
only some entries point at a sampler), `--index N` the index pushed in the push constants, `--seed N` the fill
pattern of the uniform buffers, `--bound N` writes only the first N heap entries and leaves the rest unwritten (the
layout is `PARTIALLY_BOUND`, as DXVK's is).

Exit status: 0 PASS, 3 LOST (the device died), 2 a pipeline or draw was rejected, 1 could not set up. The driver's
own words arrive as `driver:` lines when it has `VK_EXT_debug_utils` — the Adreno compiler's linker errors are how
the probe's interface reflection is checked ("input … not declared in output from previous stage").

A single submission carrying thousands of full-screen draws hangs the GPU on this stack (watchdog, in *every* DXVK
version), so the probe submits and waits once per frame; that is also the shape a game has.

## The sampler heap, churned the way DXVK 3.x churns it (round 123)

DXVK 3.x keeps every sampler in **one** update-after-bind descriptor set of 2048 entries
(`src/dxvk/dxvk_sampler.h`, `MaxSamplerCount`), declares it `UPDATE_AFTER_BIND |
UPDATE_UNUSED_WHILE_PENDING | PARTIALLY_BOUND` from an update-after-bind pool
(`src/dxvk/dxvk_sampler.cpp`, the legacy path this driver takes), puts it at set 0 binding 0 of every
pipeline layout, and rewrites entries with `vkUpdateDescriptorSets` from the CPU whenever a draw needs a
sampler the pool has not seen — i.e. while the frames that index the heap are still executing. `--churn`
does exactly that to a module the game itself produced:

```sh
./spirv-run --spv vs.spv --spv fs.spv --churn --seconds 120 --heap 2048 \
            --updates 1 --draws 8 --inflight 2 --size 1280x800
./spirv-run --batch batch-real-3.0.txt --threads 8 --churn --seconds 120 --heap 2048 \
            --updates 4 --draws 8 --inflight 3     # 19 pipelines, one shared heap set
./spirv-run --spv vs.spv --spv fs.spv --churn --seconds 120 --pool-sets 8 --draws 8
```

`--churn` writes new samplers into the heap slots round-robin (a sampler is destroyed only when its slot
comes round again, which is what DXVK's refcounted samplers guarantee), draws with those slots while
earlier frames are in flight, and waits on a fence only when reusing a command buffer. With `--batch`,
all pipelines share one heap set the way one DXVK device does, and a different pipeline is drawn every
frame. `--pool-sets N` additionally allocates N sets per frame from four pools of 1024 sets and resets a
pool only after its frames have fenced (`dxvk_descriptor_pool.cpp`'s rotation).

`--selftest` now runs both shapes: the constant-colour pair through the static path, then a built-in
heap pair (`heap-selftest.vert/.frag`, the same runtime-sampler-array + push-constant index DXVK emits,
pre-compiled into `heap-selftest.h`) through 300 frames of churn — so the churn path is proven on any
host, without a shader dump.

## Does the validation layer see the client at all (round 126)

`validation-check` is the client that proves the chain before a game run is trusted: it creates an instance and
a device, then breaks two rules on purpose - `vkCreateBuffer` with `usage = 0` and a sampler with
`minLod > maxLod` - and exits 0 only if the layer named at least one VUID. Deliberately not "draw with no
pipeline bound": that is undefined behaviour a driver may crash on, which would say nothing about the layer.

```sh
# headers: apt-get download libvulkan-dev && dpkg-deb -x libvulkan-dev*.deb vkh
cc -O2 -Wall -Wextra -I vkh/usr/include -o validation-check validation-check.c -ldl
VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation VK_LAYER_SETTINGS_PATH=<dir> ./validation-check
```

It prints what the loader found (`loader N layer(s)`, one line per layer), the environment it was given, the
instance and device it got, each VUID as the layer words it, and `messages N error(s) ... M with a VUID`.
`--layer NAME` enables a layer explicitly instead of through `VK_INSTANCE_LAYERS`. Exit codes: 0 the layer saw
the client, 3 no validation message at all, 2 no instance or device.

The settings file it is meant to run under is `vk_layer_settings.txt`, flat keys with the layer's name as the
prefix (`khronos_validation.validate_core = true`), found through `VK_LAYER_SETTINGS_PATH`; a `[section]`
header is silently ignored, which is how a run can look configured and validate nothing.

## Hardware video import

Build the optional diagnostic on Ubuntu with the GBM development headers:

```sh
cc -O2 -Wall -Wextra -fPIC -shared gbm-import.c -ldl -o gbm-import.so
```

For a dedicated Chrome video test, prepend the absolute probe path to LD_PRELOAD after configuring the VA and graphics paths. It reports failed GBM imports with their format, modifier, usage, strides and offsets, and preserves the original result and errno. A caller resolving GBM symbols directly from a library handle can bypass a preload. In that case instrument the library itself. Cross-check Chrome's per-player decoder name with Android MediaCodec and displayed frame count. Successful VA initialization alone does not prove that a frame can be presented.

## Where the capture layer has to sit (round 138)

`VK_LAYER_window_system_integration` takes `vkCreateSwapchainKHR` over for the X11 surfaces it supports
(`layer/swapchain_api.cpp`: `should_layer_create_swapchain()`, then its own `wsi::swapchain`, its own images, and
no call down), and it answers `vkGetSwapchainImagesKHR`, `vkAcquireNextImageKHR`, `vkQueuePresentKHR` and
`vkDestroySwapchainKHR` itself while it owns the swapchain. A GFXReconstruct capture layer placed *below* it
therefore records no swapchain creation, no swapchain images and no presents: the round 137 capture of
Townscaper came out as 0 frames, 0.2 MiB, with one `vulkan_wrappers::GetWrapper() couldn't find Handle` warning.

The two files here measure that without the game, the owner or an X display:

* `testwsi-layer.c` (+ `VkLayer_testwsi.json`) is a stand-in for that one habit: it intercepts
  `vkCreateSwapchainKHR`, creates its own images and memory, hands them up as the swapchain, drops presents and
  signals acquires. It is a test double, not part of the stack.
* `headless-swapchain.c` is the client: instance, `VK_EXT_headless_surface` (which the vendor ICD supports, so no
  X server is needed), swapchain, one clear per frame, present, and `--recreate` for the second
  `vkCreateSwapchainKHR` that hands the first back as `oldSwapchain`.

```sh
# headers: the guest's /usr/include has none; copy vulkan/ and vk_video/ from the VM's Vulkan-Headers
cc -O1 -I include -o headless-swapchain headless-swapchain.c /usr/lib/aarch64-linux-gnu/libvulkan.so.1
cc -O1 -shared -fPIC -I include -o testwsi/libVkLayer_testwsi.so testwsi-layer.c
VK_LAYER_PATH=$PWD/testwsi:$PWD/gfxr/layer VK_INSTANCE_LAYERS=VK_LAYER_XDESX_testwsi:VK_LAYER_LUNARG_gfxreconstruct \
  GFXRECON_CAPTURE_FILE=capture/below.gfxr GFXRECON_CAPTURE_COMPRESSION_TYPE=none ./headless-swapchain --recreate
gfxrecon-info capture/below.gfxr        # 0 frames, no vkCreateSwapchainKHR in the file
```

Swap the two names in `VK_INSTANCE_LAYERS` (`gfxreconstruct:testwsi`) and the same run records 6 frames, both
swapchain creations, reads with `gfxrecon-info` and replays with `--swapchain offscreen`. `desk.sh tiny` in
`linux/vendor-wsi/desk-r138.sh` runs both and reports `REPRODUCED` / `FIXED`.

Two loader facts the round measured, both needed for the fix: implicit layers are inserted above explicit ones,
and implicit manifests are discovered in search-path order (`VK_ADD_IMPLICIT_LAYER_PATH` first) - so a copy of
the capture layer's manifest placed there lands on top of the installed wsi layer. Naming the same layer in
`VK_INSTANCE_LAYERS` as well *demotes* it into the explicit group, below the wsi layer again, so the capture
environment names `wine_placed` only.

## The allocation the capture layer adds to `vkAllocateMemory` (round 142)

Round 138's control (DXVK 2.6.2) captured 600 frames under the capture layer; its 3.1.1 step died at 17 s with 0
frames, 0 allocations and a Proton log holding one line about it:

```
err:vulkan:vkAllocateMemory Exception 0xc0000005 in Unix call.
```

The one measured difference between the two steps is DXVK's own feature line: 3.1.1 prints
`bufferDeviceAddress : 1`, 2.6.2 prints `: 0`. That is the switch for the capture layer's only change to
`vkAllocateMemory`: when the application enables `bufferDeviceAddress` and the driver reports
`bufferDeviceAddressCaptureReplay` (this one does), `EnableRequiredBufferDeviceAddressFeatures`
(`framework/graphics/vulkan_device_util.cpp`) turns the capture-replay half on at `vkCreateDevice`, and
`OverrideAllocateMemory` (`framework/encode/vulkan_capture_manager.cpp`) then adds
`VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_CAPTURE_REPLAY_BIT` to the application's `VkMemoryAllocateFlagsInfo` and asks
for the allocation's opaque capture address.

That bit cannot be honoured for the memory DXVK gets. DXVK's buffers come from memory types 1 and 4 (`Memory type
mask for buffer resources: 0x12` in its log), which are the placed layer's blob types (`blob_types=00000012`), and
the placed layer satisfies those by importing an `AHardwareBuffer` - an import has no device address to keep.

`capture-replay-probe.c` makes exactly that call, in whatever chain it is given, so this can be re-measured and the
fix verified without a game. It enables `VK_EXT_map_memory_placed` + `VK_KHR_map_memory2` (the one thing the
placed layer asks of its client - without them it does nothing, and the probe would measure the driver alone),
then allocates a buffer's memory once per memory type with the flags the chain produces:

```sh
cc -O1 -I include -o capture-replay-probe capture-replay-probe.c /usr/lib/aarch64-linux-gnu/libvulkan.so.1
# the application's own call (bufferDeviceAddress on, no capture-replay request - DXVK's shape)
./capture-replay-probe --replay 0 --type 4
```

| chain | flags at the driver | `type 4` (blob, host-visible) | `type 0`/`3` (not blob) |
|---|---|---|---|
| `wine_placed` only | `DEVICE_ADDRESS` | `VK_SUCCESS` | `VK_SUCCESS` |
| capture layer above the wsi layer | `DEVICE_ADDRESS \| CAPTURE_REPLAY` (the layer adds it) | `VK_ERROR_INVALID_OPAQUE_CAPTURE_ADDRESS` | `VK_SUCCESS` |
| the same, with `GFXRECON_DISABLE_ADDRESS_CAPTURE_REPLAY=1` | `DEVICE_ADDRESS` | `VK_SUCCESS` | `VK_SUCCESS` |

So the driver is fine and the import is what cannot keep an address; and the capture layer is the only thing
adding the bit. `desk.sh probe` in `linux/vendor-wsi/desk-r142.sh` runs the four shapes and reports
`REPRODUCED and FIXED`. The capture file is *not* where the added bit can be seen, though: gfxreconstruct
records the application's arguments, so both shapes' files hold `flags 0x2` and only the recorded return value
differs (`VK_ERROR_INVALID_OPAQUE_CAPTURE_ADDRESS` vs `VK_SUCCESS`, with `Total allocations` 0 vs 1).

Two notes for whoever runs the placed layer by hand: the layer's opt-in variable is `XDESK_WINE_PLACED` (one X),
which `xdesk-wine-vulkan` sets - `XDESX_WINE_PLACED` is not read by anything; and `--type N` in the probe asks
for that memory type even when the buffer's `typeBits` do not allow it, because the point is the allocation, not
a bind.

