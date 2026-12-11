/*
 * gbm-export-probe: what Chromium asks of GBM, asked directly.
 *
 * Chromium allocates a GpuMemoryBuffer with gbm_bo_create() (RGBA/BGRA, RENDERING|
 * SCANOUT where a scanout is wanted, sometimes LINEAR) and then calls
 * gbm_bo_get_fd() to hand the dma-buf on ("gbm_wrapper.cc: Failed to export buffer
 * to dma_buf").  If gbm created a dumb buffer instead of a driver image, there is no
 * dma-buf at all and get_fd() fails with a stale errno.  This prints, for each
 * shape, what came back: image or dumb, and the fd.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <gbm.h>

static const char *node = "/dev/dri/renderD128";

static void describe(struct gbm_device *dev, const char *what, uint32_t format,
                     uint32_t usage, uint32_t w, uint32_t h)
{
   errno = 0;
   struct gbm_bo *bo = gbm_bo_create(dev, w, h, format, usage);
   if (!bo) {
      printf("%-28s create FAILED errno=%d (%s)\n", what, errno, strerror(errno));
      return;
   }

   int planes = gbm_bo_get_plane_count(bo);
   uint64_t mod = gbm_bo_get_modifier(bo);

   /* Chromium's ExportHandle(): plane 0's handle, then the fd. */
   union gbm_bo_handle hnd = gbm_bo_get_handle_for_plane(bo, 0);
   errno = 0;
   int fd = gbm_bo_get_fd(bo);
   int fd_errno = errno;
   char target[256] = "";
   if (fd >= 0) {
      char link[64];
      snprintf(link, sizeof link, "/proc/self/fd/%d", fd);
      ssize_t n = readlink(link, target, sizeof target - 1);
      if (n > 0) target[n] = 0;
   }

   printf("%-28s bo ok  planes=%d modifier=0x%llx stride=%u handle=%llu fd=%d errno=%d (%s) -> %s\n",
          what, planes, (unsigned long long)mod, gbm_bo_get_stride(bo),
          (unsigned long long)hnd.u64, fd, fd ? fd_errno : 0,
          fd >= 0 ? "" : strerror(fd_errno), target);

   if (fd >= 0) close(fd);
   gbm_bo_destroy(bo);
}

int main(void)
{
   int gfd = open(node, O_RDWR | O_CLOEXEC);
   if (gfd < 0) {
      printf("open %s: %s\n", node, strerror(errno));
      return 2;
   }
   struct gbm_device *dev = gbm_create_device(gfd);
   if (!dev) {
      printf("gbm_create_device: %s\n", strerror(errno));
      return 2;
   }

   printf("node=%s backend=%s\n", node, gbm_device_get_backend_name(dev));

   const uint32_t w = 2560, h = 1600;
   /* GBM_FORMAT_ARGB8888 = XRGB (depth 24), GBM_FORMAT_XRGB8888 likewise. */
   describe(dev, "XRGB RENDERING", GBM_FORMAT_XRGB8888,
            GBM_BO_USE_RENDERING, w, h);
   describe(dev, "XRGB RENDERING|SCANOUT", GBM_FORMAT_XRGB8888,
            GBM_BO_USE_RENDERING | GBM_BO_USE_SCANOUT, w, h);
   describe(dev, "XRGB RENDERING|LINEAR", GBM_FORMAT_XRGB8888,
            GBM_BO_USE_RENDERING | GBM_BO_USE_LINEAR, w, h);
   describe(dev, "ARGB RENDERING", GBM_FORMAT_ARGB8888,
            GBM_BO_USE_RENDERING, w, h);

   gbm_device_destroy(dev);
   close(gfd);
   return 0;
}
