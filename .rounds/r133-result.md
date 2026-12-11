# Round 133 - wine_placed: the dedicated-allocation contract it creates, and DXVK does not honour it

## What was asked, answered

1. **What does the driver report for AHB external buffers, for the usages DXVK uses?** For all fifteen
   usages measured (single bits and the combinations DXVK's allocator builds): the AHB handle type is
   `EXPORTABLE | IMPORTABLE` and the only compatible handle. `DEDICATED_ONLY` is **not** in those
   properties - the dedicated requirement appears one layer later: a buffer *created* with
   `VkExternalMemoryBufferCreateInfo{handleTypes = ANDROID_HARDWARE_BUFFER}` reports
   `requiresDedicatedAllocation = VK_TRUE`, `prefersDedicatedAllocation = VK_TRUE`, and memory types
   `0x13` (the blob's two, 1 and 4, plus 0). The same usage created **without** the handle type reports
   `0/0` and types `0x41` (`0x49` when `TRANSFER_DST` is in the usage). So the whole contract comes from
   the chain the layer adds in `l_CreateBuffer` - not from anything the application asked for, and not
   from the external-memory properties.

2. **An AHB imported as `VkDeviceMemory` without dedicated info, N buffers at different non-zero
   offsets: is the data correct?** Yes, everywhere measured - 64 KiB to 64 MiB, memory types 1 and 4,
   four buffers at 0 / ¼ / ½ / ¾ of the allocation, first half written by `vkCmdFillBuffer`, second half
   by a compute shader's storage write, read back three ways. Every byte correct, every offset, every
   size, both types. The driver accepts the shape and does the right thing with it, which is exactly why
   the game never noticed.

3. **The same with plain buffers (no AHB handle type) in the same imported memory?** The driver accepts
   the bind at every offset and the data is correct there too; the buffers report `requiresDedicated =
   0/0`. What it does *not* report is a memory type the AHB can be imported into: plain requirements are
   `0x41`/`0x49` (types 0, 3, 6), the AHB's are `0x12` (types 1, 4) - no overlap. So a plain buffer in
   blob memory is accepted by the driver and is the shape
   `VUID-VkBindBufferMemoryInfo-memory-02985` explicitly exempts (a memory imported from an Android
   hardware buffer does not have to match the buffer's handle types), but it is a memory type the driver
   did not list for that buffer.

Both shapes are driver-tolerated; only one of them asks the *application* to honour something it cannot
see. That decided the change.

The fourth measurement, which closes the alternative: the driver's own memory **cannot** be exported to
get the same low alias. `OPAQUE_FD` is reported `EXPORTABLE | IMPORTABLE | DEDICATED_ONLY` (compatible
`0x1`), and a buffer created with that chain and bound to an exported allocation is refused with
`VK_ERROR_INVALID_EXTERNAL_HANDLE` - also when the allocation is made dedicated to it. `DMA_BUF_EXT` is
not exportable at all (`vkAllocateMemory` -> `VK_ERROR_OUT_OF_HOST_MEMORY`). The AHB route is the only
one this driver gives, which is why the upstream layer's `OPAQUE_FD` path could not work here.

## The probe

`linux/vendor-wsi/probes/ahb-dedicated-probe.c`, five parts, no display, no Wine:

| part | what it does |
|---|---|
| `props` | per usage: `vkGetPhysicalDeviceExternalBufferProperties` for the AHB handle type, then one buffer *with* the AHB chain and one *without*, each queried with `VkMemoryDedicatedRequirements` |
| `ext` | the layer's shape: allocate an AHB (same `blob_desc` as `placed/ahb.inc`), import it as memory with `VkImportAndroidHardwareBufferInfoANDROID` and no dedicated info, create N buffers *with* the AHB chain, bind them at spread offsets, GPU-write both halves, read back |
| `plain` | the same with buffers created without the chain |
| `dedicated` | control: the same import *with* `VkMemoryDedicatedAllocateInfo::buffer`, one buffer at offset 0 |
| `export` | the alternative: driver memory with `VkExportMemoryAllocateInfo`, `vkGetMemoryFdKHR`, the fd mmapped below 4 GiB |

Readbacks, all three per case: (a) `vkCmdCopyBuffer` of each buffer into a staging buffer the driver
allocated itself - works for a device-local type, which has no CPU view; (b) `vkMapMemory` of the imported
memory when its type is host-visible; (c) a placed-style alias - the blob's dma-buf, found by matching the
driver's own mapping in `/proc/self/maps` by (dev, inode) as `ahb.inc` does, mmapped at a fixed address
below 4 GiB with `MAP_SHARED | MAP_FIXED_NOREPLACE`, which is what the layer does for Wine. Patterns are
per-buffer (`vkCmdFillBuffer` mark + `seed ^ (i * 2654435761)` from the compute shader), so a buffer that
lands on another buffer's bytes fails rather than passes.

Build and run in the guest (vendor session's environment is already in the managed SSH shell; nothing
outside `~/cbt/r133` is written):

```sh
gcc -O2 -Wall -Wextra -Wno-missing-field-initializers -std=gnu11 -I ~/cbt/r133/inc \
    -o ahb-dedicated-probe ahb-dedicated-probe.c -l:libvulkan.so.1 -ldl
./ahb-dedicated-probe                       # every size, every AHB memory type, parts props/ext/plain/dedicated
./ahb-dedicated-probe --sizes 65536,67108864
./ahb-dedicated-probe --type 4 --buffers 6
./ahb-dedicated-probe --only export         # the alternative that the driver refuses
```

`~/cbt/r133/inc` is round 106's header set (Ubuntu's `libvulkan-dev` 1.4.341, `vulkan_android.h`
included), which is what the guest's own probes use. The full run is 25 `STEP` lines and takes a few
seconds; the log of the run quoted below is `~/cbt/r133/out/probe.log`.

## Measured: part 1, the contract per usage

`compat=00000400` is the AHB handle type, `ded=r/p` is
`requiresDedicatedAllocation/prefersDedicatedAllocation`, `types` is `memoryTypeBits`.

```
usage      AHB properties                 | with AHB chain:  ded    types    | without:  ded   types
src        EXPORTABLE IMPORTABLE compat=400 | VK_SUCCESS    1/1   00000013  | VK_SUCCESS 0/0  00000041
dst        EXPORTABLE IMPORTABLE compat=400 | VK_SUCCESS    1/1   00000013  | VK_SUCCESS 0/0  00000049
staging    EXPORTABLE IMPORTABLE compat=400 | VK_SUCCESS    1/1   00000013  | VK_SUCCESS 0/0  00000041
vbo        EXPORTABLE IMPORTABLE compat=400 | VK_SUCCESS    1/1   00000013  | VK_SUCCESS 0/0  00000041
ibo        EXPORTABLE IMPORTABLE compat=400 | VK_SUCCESS    1/1   00000013  | VK_SUCCESS 0/0  00000041
vb-ib      EXPORTABLE IMPORTABLE compat=400 | VK_SUCCESS    1/1   00000013  | VK_SUCCESS 0/0  00000041
vb-ib-dst  EXPORTABLE IMPORTABLE compat=400 | VK_SUCCESS    1/1   00000013  | VK_SUCCESS 0/0  00000049
ubo        EXPORTABLE IMPORTABLE compat=400 | VK_SUCCESS    1/1   00000013  | VK_SUCCESS 0/0  00000041
ubo-dst    EXPORTABLE IMPORTABLE compat=400 | VK_SUCCESS    1/1   00000013  | VK_SUCCESS 0/0  00000049
ssbo       EXPORTABLE IMPORTABLE compat=400 | VK_SUCCESS    1/1   00000013  | VK_SUCCESS 0/0  00000041
ssbo-dst   EXPORTABLE IMPORTABLE compat=400 | VK_SUCCESS    1/1   00000013  | VK_SUCCESS 0/0  00000049
indirect   EXPORTABLE IMPORTABLE compat=400 | VK_SUCCESS    1/1   00000013  | VK_SUCCESS 0/0  00000041
ssbo-ind   EXPORTABLE IMPORTABLE compat=400 | VK_SUCCESS    1/1   00000013  | VK_SUCCESS 0/0  00000041
unified    EXPORTABLE IMPORTABLE compat=400 | VK_SUCCESS    1/1   00000013  | VK_SUCCESS 0/0  00000041
generic    EXPORTABLE IMPORTABLE compat=400 | VK_SUCCESS    1/1   00000013  | VK_SUCCESS 0/0  00000049
```

`unified` = VERTEX|INDEX|UNIFORM|STORAGE|TRANSFER_SRC|TRANSFER_DST, `generic` = TRANSFER_DST|UNIFORM|
STORAGE|VERTEX|INDEX. Two facts worth naming: the AHB is exportable for *every* buffer usage DXVK uses
(so `buffer_policy` returns 1 for all of them), and `DEDICATED_ONLY` is absent from the properties while
the object still requires a dedicated allocation - which is why the layer's `adjust_req()` dedicated
branch never fires and the VUID comes from the driver's own answer about the buffer the layer created.

## Measured: parts 2 and 3, the memory, the data, every offset

AHB allocation size = the requested size, `memoryTypeBits 00000012` in every case (types 1 and 4).
Four buffers per allocation at 0, ¼, ½, ¾ (the first non-zero offset is the second buffer). `bind` lists
the offsets that were bound; `copy` is the GPU's copy read back from driver staging memory; `alias` is the
dma-buf mmapped below 4 GiB; `map` is `vkMapMemory`; `host` says whether the type has a CPU view at all
(type 1 is device-local, and the layer does not map it either).

```
                                          offsets bound (bytes)                      copy    alias   map
ext   64K t1  ded=required req=00000013  0/16384/32768/49152                        ok(0)   n/a     n/a   host=0
ext   64K t4  ded=required req=00000013  0/16384/32768/49152                        ok(0)   ok(0)   ok(0) host=1
ext    1M t1  ded=required req=00000013  0/262144/524288/786432                    ok(0)   n/a     n/a   host=0
ext    1M t4  ded=required req=00000013  0/262144/524288/786432                    ok(0)   ok(0)   ok(0) host=1
ext    4M t1  ded=required req=00000013  0/1048576/2097152/3145728                  ok(0)   n/a     n/a   host=0
ext    4M t4  ded=required req=00000013  0/1048576/2097152/3145728                  ok(0)   ok(0)   ok(0) host=1
ext   16M t1  ded=required req=00000013  0/4194304/8388608/12582912                 ok(0)   n/a     n/a   host=0
ext   16M t4  ded=required req=00000013  0/4194304/8388608/12582912                 ok(0)   ok(0)   ok(0) host=1
ext   64M t1  ded=required req=00000013  0/16777216/33554432/50331648               ok(0)   n/a     n/a   host=0
ext   64M t4  ded=required req=00000013  0/16777216/33554432/50331648               ok(0)   ok(0)   ok(0) host=1
plain 64K t1  ded=none     req=00000041  0/16384/32768/49152                        ok(0)   n/a     n/a   host=0
plain 64K t4  ded=none     req=00000041  0/16384/32768/49152                        ok(0)   ok(0)   ok(0) host=1
plain  1M t1  ded=none     req=00000041  0/262144/524288/786432                    ok(0)   n/a     n/a   host=0
plain  1M t4  ded=none     req=00000041  0/262144/524288/786432                    ok(0)   ok(0)   ok(0) host=1
plain  4M t1  ded=none     req=00000041  0/1048576/2097152/3145728                  ok(0)   n/a     n/a   host=0
plain  4M t4  ded=none     req=00000041  0/1048576/2097152/3145728                  ok(0)   ok(0)   ok(0) host=1
plain 16M t1  ded=none     req=00000041  0/4194304/8388608/12582912                 ok(0)   n/a     n/a   host=0
plain 16M t4  ded=none     req=00000041  0/4194304/8388608/12582912                 ok(0)   ok(0)   ok(0) host=1
plain 64M t1  ded=none     req=00000041  0/16777216/33554432/50331648               ok(0)   n/a     n/a   host=0
plain 64M t4  ded=none     req=00000041  0/16777216/33554432/50331648               ok(0)   ok(0)   ok(0) host=1
dedic  4M t1  ded=required req=00000013  0                                          ok(0)   n/a     n/a   host=0
dedic  4M t4  ded=required req=00000013  0                                          ok(0)   ok(0)   ok(0) host=1
```

`(0)` is the number of wrong 32-bit words over the whole buffer, both halves. `VERDICT every case
passed`. The "no type" in the plain `req=` column is the point of question 3: `00000041` does not contain
type 4, the only host-visible type the AHB can be imported into, and the driver binds it anyway.

## The change, and why it is the smallest one

Implemented in `linux/vendor-wsi/placed/qualcomm.patch`:

* `l_CreateBuffer` no longer adds `VkExternalMemoryBufferCreateInfo`. The buffer is created with exactly
  the `VkBufferCreateInfo` the application passed - so it reports no dedicated requirement at all, and
  `VUID-vkBindBufferMemory-buffer-01444` has nothing to fire on. This is also what the spec asks for:
  `VUID-VkBindBufferMemoryInfo-memory-02985` exempts a memory imported from an AHB from having to match
  the buffer's handle types, so an AHB-backed allocation does not need external buffers.
* `buffer_policy()` keeps its question - "may this buffer's memory be a blob of ours" - because that is
  the only thing the AHB property query was ever good for (the answer is `1` for every DXVK usage, and
  for a usage the driver will not put in an AHB the buffer keeps the driver's own memory). It no longer
  returns a dedicated flag, and `adjust_req()` no longer writes
  `VkMemoryDedicatedRequirements`: the buffer is not external, so there is nothing to report.
* `adjust_req(blob)` narrows a blob-backed buffer's `memoryTypeBits` to `d->blob_types` - assigning them,
  not intersecting: a plain buffer's own types (`0x41`) do not contain the blob types, and the layer is
  the one that decides where its memory comes from. Every other buffer keeps the driver's types minus the
  host/blob types, as before.
* `struct resource`'s `exportable`/`dedicated` become one `blob`; the image path loses the same dead
  chain (images were never external: `image_policy()` returns 0).

Nothing else in the layer changes: memory is still an AHB import for the types in `blob_types`, the
placed map still mmaps the dma-buf at the caller's address, and the device-local blob type is unchanged.

## Evidence that it does what it says

`placed-memory-probe` (round 106's probe: a buffer whose requirements the layer adjusts, `map_memory_placed`
enabled, Wine's placed map at a low address, GPU round trips), same driver, same session:

```
                    validation VUIDs            data / placed map
installed layer     6 x VUID-vkBindBufferMemory-buffer-01444,   every STEP PASS, alias 0x10000000,
                    no other VUID                  0 wrong bytes, 0 wrong pixels
patched layer       0 VUIDs                     every STEP PASS, alias 0x10000000, 0 wrong bytes,
                                                texture round trip 0 wrong of 262144
```

The patched layer's own diagnostic line is unchanged in the parts that matter:
`DD_PLACED device active backend=android-blob page=4096 host_bits=00000078 blob_bits=00000012
blob_types=00000012`, and the requirements it reports are `types 00000012` for the host, device and
readback buffers, bound to types 4, 1, 4 - the same three allocations the installed layer picks.

Logs on the phone: `~/cbt/r133/out/vvl-placed-before.log` (installed layer, 6 x 01444),
`~/cbt/r133/out/vvl-final.log` (patched layer, 0 VUIDs), `~/cbt/r133/out/probe.log` (the table above).

One thing the Khronos validation layer cannot do in this stack, and it shaped the method: in a process
where the *application* passes `VkImportAndroidHardwareBufferInfoANDROID`, validation jumps to address 0
(`CRASH signal 11 at (nil) (si_addr (nil))` from the probe's own handler, i.e. a call through a NULL AHB
entry point) - so the VUIDs for the layer's contract are reproduced at application level, through the
layer, not by the import probe. And with validation on, both builds fault at the first placed map, after
the three binds: the same five `STEP` lines in both logs. That is validation's own limit here, not a
difference between the builds - but it also means VUIDs beyond that point are not observable, so "0 VUIDs"
is a statement about everything up to and including the buffer binds.

## What is left

* **The memory-type rewrite is the one deviation left, and it is the layer's own choice.**
  `VUID-VkBindBufferMemoryInfo-memory-01035` wants the memory type to be one the buffer's requirements
  list. The layer lists the blob's types (`0x12`) for a buffer the driver would otherwise allow `0x41`,
  because the only way to keep the low alias is to make the allocation a blob. Measured: the driver binds
  every offset in those types at every size, and validation does not name it (it computes requirements
  through the layer). If a future validation sits below the layer, that VUID is what it would say. There
  is no third option on this driver: any memory the driver will export (AHB or `OPAQUE_FD`) is
  `DEDICATED_ONLY` for a buffer, so an application that suballocates cannot be conformant, and not
  blobing buffer memory at all means no low alias and no 32-bit Wine.
* **The name of the opt-in.** The patch's source reads `XDESK_WINE_PLACED`; the installed bundle's build
  reads `XDESX_WINE_PLACED`. A test build of this patch therefore needs `XDESK_WINE_PLACED=1` (the bundle
  needs the other). Worth one `||` in the layer, but it is a separate decision from this round's.
* **The probe's `--only export` part is a dead end, kept as the measurement that closed it**, not a test
  that is expected to pass.

## Building the layer without docker

`build.sh` runs its compile step in `gcc:15-trixie`; the same steps in the `mesa2604` Lima VM (Ubuntu
26.04 aarch64, glibc 2.43, `libvulkan-dev` 1.4.341 - the version `build.sh`'s caller pins) produce a
binary the guest loads (it needs no symbol newer than `GLIBC_2.38`; the guest has 2.41):

```sh
# in the VM, under ~/r133
mkdir -p ~/r133 && cd ~/r133
curl -fsSL --retry 3 https://raw.githubusercontent.com/wallentx/DroidDeck/416142a3ec6e29dbeb0595f2d4175a28de191470/tools/hybris/patches/0003-placed-memory-layer.patch -o upstream.patch
echo '680baf1d4088c88680b278361adc0852309b13be8898ab5cf52b1a55db4cc996  upstream.patch' | sha256sum -c -
git init -q . && git -c user.email=b@b -c user.name=b commit -q --allow-empty -m base
git apply --include='hybris/vulkan/placed/*' --include=LICENSE.placed-memory upstream.patch
git apply /path/to/linux/vendor-wsi/placed/qualcomm.patch          # the patch in this repo
cp /path/to/linux/vendor-wsi/placed/ahb.inc hybris/vulkan/placed/
gcc -std=gnu11 -O2 -fno-strict-aliasing -fPIC -fvisibility=hidden -shared \
    -I/usr/include -Ihybris/vulkan/placed hybris/vulkan/placed/placed_layer.c -ldl -lpthread \
    -o libxdesx-wine-placed.so
sed -e 's/VK_LAYER_DROIDDECK_placed_memory/VK_LAYER_XDESX_wine_placed/g' \
    -e 's/libVkLayer_DROIDDECK_placed_memory.so/libxdesx-wine-placed.so/g' \
    hybris/vulkan/placed/VkLayer_DROIDDECK_placed_memory.json > xdesx-wine-placed.json
```

`sha256 fdc2b9c6a40359c14394cb04645572b7b36f5bbf963f106beef8c8512d1109df`, built twice from the patch
file and identical both times. The copy measured above is in the guest at `~/cbt/r133/placed/` (with its
manifest and `LICENSE.placed-memory`); the installed layer under `$XDESX_GPU_DIR/placed` is untouched.

To run it, the guest needs the layer named and its own directory first:

```sh
XDESK_WINE_PLACED=1 VK_LAYER_PATH=$HOME/cbt/r133/placed \
VK_LOADER_LAYERS_ENABLE=VK_LAYER_XDESX_wine_placed ./placed-memory-probe --size 4194304
# and under validation, the two directories in the same list:
XDESK_WINE_PLACED=1 VK_LAYER_PATH=$HOME/cbt/r133/placed:$HOME/cbt/r133/vvl \
VK_LOADER_LAYERS_ENABLE=VK_LAYER_XDESX_wine_placed VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation \
VK_LAYER_SETTINGS_PATH=$HOME/cbt/r133/vvl ./placed-memory-probe --size 4194304
```

`~/cbt/r133/vvl` is round 126's unpacked validation package with a manifest that names its `.so`
absolutely, so `VK_LAYER_PATH` can carry it next to the layer under test.
