// SPDX-License-Identifier: MIT
// Diagnostic preload for one Chrome process tree. No exports or fd duplication.
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <gbm.h>
#include <inttypes.h>
#include <stdio.h>
#include <unistd.h>

struct gbm_bo *gbm_bo_import(struct gbm_device *dev, uint32_t type, void *data, uint32_t usage) {
    typedef struct gbm_bo *(*import_fn)(struct gbm_device *, uint32_t, void *, uint32_t);
    int previous = errno;
    import_fn real_import = (import_fn)dlsym(RTLD_NEXT, "gbm_bo_import");
    if (!real_import) {
        errno = ENOSYS;
        return NULL;
    }
    errno = previous;
    struct gbm_bo *bo = real_import(dev, type, data, usage);
    int saved = errno;
    if (!bo && data && type == GBM_BO_IMPORT_FD_MODIFIER) {
        const struct gbm_import_fd_modifier_data *d = data;
        fprintf(stderr, "gbm import failed pid=%ld fourcc=%08x size=%ux%u modifier=%016" PRIx64
                " fds=%u usage=%08x errno=%d\n", (long)getpid(), d->format, d->width,
                d->height, d->modifier, d->num_fds, usage, saved);
        for (unsigned i = 0; i < d->num_fds && i < GBM_MAX_PLANES; i++)
            fprintf(stderr, "gbm import plane %u stride=%d offset=%d\n", i,d->strides[i],d->offsets[i]);
    } else if (!bo && data && type == GBM_BO_IMPORT_FD) {
        const struct gbm_import_fd_data *d = data;
        fprintf(stderr, "gbm import failed pid=%ld fourcc=%08x size=%ux%u stride=%u usage=%08x errno=%d\n",
                (long)getpid(), d->format, d->width, d->height, d->stride, usage, saved);
    }
    errno = saved;
    return bo;
}
