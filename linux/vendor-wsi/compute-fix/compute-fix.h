/* Thin C ABI over compute-fix.cpp.  No Vulkan types, no C++ types. */
#ifndef XDESX_COMPUTE_FIX_H
#define XDESX_COMPUTE_FIX_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Repairs a compute-only SPIR-V module for the affected Adreno 830 driver.
 *
 * On success returns 1 and stores a malloc-owned copy of the transformed
 * words in *result (caller frees with free()) and its length in
 * *result_count.  Returns 0 for anything outside the targeted shape, on
 * unsupported IR, or when the transformed module does not validate for
 * Vulkan 1.3; *result is then left NULL.  Never throws across the boundary. */
int xdesx_fix_compute(const uint32_t *words, size_t count, uint32_t **result,
                      size_t *result_count);

#ifdef __cplusplus
}
#endif

#endif /* XDESX_COMPUTE_FIX_H */
