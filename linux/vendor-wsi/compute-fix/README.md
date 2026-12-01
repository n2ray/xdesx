# compute-fix — SPIR-V compute-module repair for the affected Adreno 830 driver

Standalone library with a thin C ABI. It rewrites a captured compute-only module
so the affected Qualcomm driver can compile it. It does not touch Vulkan, the
device, or anything outside the word array it is handed.

Nothing here selects the device or decides which modules go through the fix —
that gate lives with the driver selection code and is pinned to the affected
Adreno 830 driver build.

```c
int xdesx_fix_compute(const uint32_t *words, size_t count,
                      uint32_t **result, size_t *result_count);
```

* returns `1` — `*result` is a `malloc`-owned copy of the transformed words
  (release with `free`), `*result_count` its length in words;
* returns `0` — nothing is emitted, `*result` stays `NULL`. Covers input outside
  the targeted shape, unsupported IR, and any transformed module that does not
  validate for Vulkan 1.3.

No exception escapes the boundary, no global state is used, and the only
exported symbol is `xdesx_fix_compute`.

## What it does

1. **Input gate.** Magic/instruction-stream sanity, word-count and id-bound
   limits, exactly one `GLCompute` entry point, `Shader`-capability module,
   capability allow-list (kernel, addressing, variable-pointer, ray-tracing,
   mesh and cooperative-matrix modules are refused), at least 4096 words, 4
   functions, 4 calls, one function with several returns and at least one
   function-local aggregate. Decoration groups and forward pointers are refused
   outright — they cannot be edited safely at the word level.
2. **Layout normalization.** Naga decorates types that only ever reach a
   `Function`-storage variable with `ArrayStride`/`Offset`/`MatrixStride`, which
   Vulkan rejects (VUID-StandaloneSpirv-None-10684). Those decorations are
   removed **only** where the type is unreachable from any variable outside the
   `Function` storage class. The reachable set is computed by walking the type
   graph from every variable, so uniform/storage buffers, push constants,
   workgroup and private memory, and IO all count as externally laid out.
   If a decorated type is used by **both** sides, the offsets are externally
   significant and the module is declined instead of being rewritten.
3. **Passes.** `--eliminate-dead-branches`, `--merge-return`,
   `--inline-entry-points-exhaustive`, then `--eliminate-dead-functions` so the
   result really has no call graph left (inlining alone leaves the dead callees
   in the module).
4. **Normalize again.** `merge-return` materialises aggregate locals for
   multiple-return functions and inlining moves variables across function
   boundaries, so the storage-class picture changes. In the captured modules
   this uncovers another 29 illegal decorations; they are removed the same way.
5. **Validate** for Vulkan 1.3 and re-check the shape (single compute entry
   point, same capability set). Anything unexpected ends in a `0`.

## Build

```sh
cmake -S . -B out -DCMAKE_BUILD_TYPE=Release
cmake --build out            # -> out/libxdesx-compute-fix.so
```

Links `libSPIRV-Tools-opt` and `libSPIRV-Tools`. Add
`-DSPIRV_TOOLS_STATIC=ON` (needs `libSPIRV-Tools*.a`, e.g. Debian's
`libspirv-tools-static`) to keep a `libSPIRV-Tools.so` dependency out of the
guest runtime.

Set `XDESX_COMPUTE_FIX_DEBUG=1` to get the gate and validator decisions on
stderr.

## Verified against the captured modules

With SPIRV-Tools 1.4.363.0 (`spirv-val`/`spirv-opt` on `/opt/homebrew`):

| input | result |
|---|---|
| `/tmp/xd25qa/shaders/spv/7a151ef474cc9da0.spv` (1.6, 68847 words, 156 functions, 498 calls, 69 multi-return) | 281415 words, `spirv-val --target-env vulkan1.3` clean, 1 function, 0 calls |
| `/tmp/xd25qa/shaders/spv/1fd5c3306ab50198.spv` (same shape) | 302658 words, vulkan1.3 clean, 1 function, 0 calls |
| `/tmp/xd26/native/valid.spv` (already valid) | 281415 words, vulkan1.3 clean |

External layout is byte-identical before and after on all three: 17 external
variables, 25 externally reachable decorated types, 71 layout decorations, no
offset, stride or descriptor changed. Descriptor bindings, `LocalSize`,
capabilities and memory model also compare equal.

Declined, as intended: unrelated small modules (`4add0449…`, `2edaf0ce…`,
`863c3fb7…`), truncated/garbage/modified-magic input, a probe module where a
strided array type is shared between a uniform buffer and a local variable, and
re-running the fix on already-transformed output. 1250 mutation-fuzz iterations
under ASan/UBSan report nothing.
