/*
 * xdesx's libdrm.so.2: the phone's GPU is a character device, not a DRM device.
 *
 * Everything that looks for a GPU - libva, GBM, Mesa's loader, the browsers, GStreamer - asks libdrm, and libdrm
 * only accepts a node that is named renderD%d (or card%d), has a DRM subsystem in sysfs and, for its device list,
 * a PCI identity. /dev/kgsl-3d0 (and Mali's /dev/mali0) have none of that, so a device they can use does not
 * exist as far as any of them are concerned: libva cannot open a display, Chrome's VA-API discovery skips every
 * device it is not PCI, and GBM's DRM_IOCTL_GET_CAP probe answers ENOTTY.
 *
 * This DSO answers those few lookups for the KGSL node and passes every other one through, unchanged, to the
 * distribution's own libdrm which it loads underneath itself (an absolute NEEDED entry, as Chrome's private libGL
 * did). Installed in a directory that /etc/ld.so.conf.d names first, it is the libdrm.so.2 that every process gets:
 * no LD_PRELOAD, no wrapper, no environment variable, nothing per application. Removing that one ld.so.conf.d file
 * (or the package) puts the distribution's libdrm back.
 *
 * Derived from tva_drm_shim_wayland.c in n2ray/mesa-for-android-container (b67039566476), Copyright (c) 2026
 * lfdevs, MIT, which did the same from an LD_PRELOAD in Chrome only. Changed here:
 *   - it is the system's libdrm, not an interposer into one process: no ioctl() definition (Mesa, GBM, libva and
 *     the browsers all go through the drm* entry points below; nothing in this image issues a DRM ioctl raw), and
 *     a version that is not this file's business still goes to the real libdrm;
 *   - the KGSL node is added to the devices that do exist instead of replacing them, so a guest that also has a
 *     real DRM node keeps it (and a Linux PC, which has no kgsl node at all, is left alone entirely);
 *   - nothing is logged unless XDESX_DRM_SHIM_LOG is set.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>

#include <xf86drm.h>

static const char *const kgsl_path = "/dev/kgsl-3d0";
static const char *const mali_path = "/dev/mali0";

static drmVersionPtr (*real_drmGetVersion)(int);
static void (*real_drmFreeVersion)(drmVersionPtr);
static int (*real_drmGetNodeTypeFromFd)(int);
static int (*real_drmGetDevices2)(uint32_t, drmDevicePtr[], int);
static int (*real_drmGetDevice2)(int, uint32_t, drmDevicePtr *);
static void (*real_drmFreeDevice)(drmDevicePtr *);
static void (*real_drmFreeDevices)(drmDevicePtr[], int);
static int (*real_drmGetDeviceFromDevId)(dev_t, uint32_t, drmDevicePtr *);
static int (*real_drmGetNodeTypeFromDevId)(dev_t);
static int (*real_drmIoctl)(int, unsigned long, void *);
static char *(*real_drmGetDeviceNameFromFd2)(int);
static char *(*real_drmGetDeviceNameFromFd)(int);
static char *(*real_drmGetRenderDeviceNameFromFd)(int);
static char *(*real_drmGetPrimaryDeviceNameFromFd)(int);

static bool has_render_node(void);
static bool is_kgsl_device_fd(int fd);
static bool is_kgsl_fd(int fd);
static bool is_mali_fd(int fd);

static void
init_real(void)
{
#define LOAD(name) \
   do { \
      if (!real_##name) \
         real_##name = dlsym(RTLD_NEXT, #name); \
   } while (0)
   LOAD(drmGetVersion);
   LOAD(drmFreeVersion);
   LOAD(drmGetNodeTypeFromFd);
   LOAD(drmGetDevices2);
   LOAD(drmGetDevice2);
   LOAD(drmFreeDevice);
   LOAD(drmFreeDevices);
   LOAD(drmGetDeviceFromDevId);
   LOAD(drmGetNodeTypeFromDevId);
   LOAD(drmIoctl);
   LOAD(drmGetDeviceNameFromFd2);
   LOAD(drmGetDeviceNameFromFd);
   LOAD(drmGetRenderDeviceNameFromFd);
   LOAD(drmGetPrimaryDeviceNameFromFd);
#undef LOAD
}

static bool
logging(void)
{
   static int enabled = -1;

   if (enabled < 0)
      enabled = getenv("XDESX_DRM_SHIM_LOG") != NULL;
   return enabled != 0;
}

/* The node this file speaks for, or NULL for any other file descriptor - by device number, whether or not the guest
 * has a real render node: the ioctl answers below are what a container does not provide for the KGSL node either way. */
static const char *
compat_device_path_for_fd(int fd)
{
   if (is_kgsl_device_fd(fd))
      return kgsl_path;
   if (is_mali_fd(fd))
      return mali_path;
   return NULL;
}

static const char *
compat_driver_name_for_fd(int fd)
{
   return is_mali_fd(fd) ? "mali" : "kgsl";
}

/* Whether this fd is the phone's GPU node, by device number alone. */
static bool
is_kgsl_device_fd(int fd)
{
   struct stat fd_st;
   struct stat kgsl_st;

   return fstat(fd, &fd_st) == 0 && stat(kgsl_path, &kgsl_st) == 0 &&
          S_ISCHR(fd_st.st_mode) && fd_st.st_rdev == kgsl_st.st_rdev;
}

/* ...unless the guest already has the node as a real DRM render node, which is the case under a container that presents
 * one (Burrow: /dev/dri/renderD128 opening the KGSL device, with the sysfs tree libdrm asks for). Then libdrm's own
 * enumeration finds the GPU, and this file must not add a second, ID-less device beside it or answer for its fd. The
 * test is libdrm's own (xf86drm.c, drmNodeIsDRM): a render node is a character device whose /sys/dev/char/MAJ:MIN has a
 * device/drm directory. The answer cannot change while the process runs, so it is worked out once.
 *
 * What is left for this file on such a guest is the ioctl answers (VERSION, and the GET_CAP a GBM probe needs), which
 * the container does not provide: those go by device number alone, below. */
static bool
has_render_node(void)
{
   static int present = -1;
   struct stat st;
   char path[64];

   if (present >= 0)
      return present;
   present = 0;
   if (stat("/dev/dri/renderD128", &st) == 0 && S_ISCHR(st.st_mode)) {
      snprintf(path, sizeof path, "/sys/dev/char/%u:%u/device/drm", major(st.st_rdev), minor(st.st_rdev));
      present = access(path, F_OK) == 0;
   }
   if (present && logging())
      fprintf(stderr, "xdesx-drm: /dev/dri/renderD128 is the guest's render node: deferring to libdrm\n");
   return present;
}

static bool
is_kgsl_fd(int fd)
{
   return !has_render_node() && is_kgsl_device_fd(fd);
}

static bool
is_kgsl_dev(dev_t dev)
{
   struct stat st;

   return !has_render_node() && stat(kgsl_path, &st) == 0 && st.st_rdev == dev;
}

/* Mali is accepted only when an application opens /dev/mali0 itself (through --hardware-video-device-path, for
 * instance): it stays out of the device list so it cannot be chosen as the graphics render node. */
static bool
is_mali_fd(int fd)
{
   struct stat fd_st;
   struct stat mali_st;

   return fstat(fd, &fd_st) == 0 && stat(mali_path, &mali_st) == 0 &&
          S_ISCHR(fd_st.st_mode) && fd_st.st_rdev == mali_st.st_rdev;
}

static bool
is_mali_dev(dev_t dev)
{
   struct stat st;

   return stat(mali_path, &st) == 0 && st.st_rdev == dev;
}

static void
fill_fake_drm_version(struct drm_version *version, const char *name)
{
   size_t name_capacity = version->name_len;

   version->version_major = 1;
   version->version_minor = 0;
   version->version_patchlevel = 0;
   version->name_len = 4;
   version->date_len = 0;
   version->desc_len = 0;
   if (version->name && name_capacity >= 4)
      memcpy(version->name, name, 4);
}

/* GBM asks DRM_IOCTL_GET_CAP of a render node before it allocates a native buffer. KGSL is not a DRM device and
 * answers ENOTTY, but Mesa's KGSL driver is the allocation path anyway: report only what that probe needs, and
 * claim no modifier support. */
static bool
fill_fake_drm_cap(struct drm_get_cap *cap)
{
   if (!cap)
      return false;

   switch (cap->capability) {
   case DRM_CAP_TIMESTAMP_MONOTONIC:
      cap->value = 1;
      break;
   case DRM_CAP_PRIME:
      cap->value = DRM_PRIME_CAP_IMPORT | DRM_PRIME_CAP_EXPORT;
      break;
   default:
      cap->value = 0;
      break;
   }
   return true;
}

int
drmIoctl(int fd, unsigned long request, void *arg)
{
   init_real();

   const char *device_path = compat_device_path_for_fd(fd);
   if (device_path && arg && request == (unsigned long) DRM_IOCTL_VERSION) {
      fill_fake_drm_version(arg, compat_driver_name_for_fd(fd));
      if (logging())
         fprintf(stderr, "xdesx-drm: DRM_IOCTL_VERSION on %s\n", device_path);
      return 0;
   }

   if (device_path && arg && request == (unsigned long) DRM_IOCTL_GET_CAP && fill_fake_drm_cap(arg)) {
      if (logging())
         fprintf(stderr, "xdesx-drm: DRM_IOCTL_GET_CAP %llu = %llu on %s\n",
                 (unsigned long long)((struct drm_get_cap *)arg)->capability,
                 (unsigned long long)((struct drm_get_cap *)arg)->value, device_path);
      return 0;
   }

   if (real_drmIoctl)
      return real_drmIoctl(fd, request, arg);

   errno = ENOSYS;
   return -1;
}

static drmDevicePtr
make_fake_device(const char *node_path)
{
   drmDevicePtr device = calloc(1, sizeof(*device));
   if (!device)
      return NULL;

   device->nodes = calloc(DRM_NODE_MAX, sizeof(*device->nodes));
   device->businfo.pci = calloc(1, sizeof(*device->businfo.pci));
   device->deviceinfo.pci = calloc(1, sizeof(*device->deviceinfo.pci));
   if (!device->nodes || !device->businfo.pci || !device->deviceinfo.pci)
      goto fail;

   device->nodes[DRM_NODE_RENDER] = strdup(node_path);
   device->nodes[DRM_NODE_PRIMARY] = strdup(node_path);
   if (!device->nodes[DRM_NODE_RENDER] || !device->nodes[DRM_NODE_PRIMARY])
      goto fail;

   /* Chromium's VA-API discovery filters out everything that is not PCI (media/gpu/vaapi/vaapi_wrapper.cc). A
    * neutral PCI identity for the KGSL node is metadata only: it makes the node visible, it does not make it a DRM
    * device. */
   device->businfo.pci->domain = 0;
   device->businfo.pci->bus = 0;
   device->businfo.pci->dev = 0;
   device->businfo.pci->func = 0;
   device->deviceinfo.pci->vendor_id = 0;
   device->deviceinfo.pci->device_id = 0;
   device->available_nodes = (1 << DRM_NODE_RENDER) | (1 << DRM_NODE_PRIMARY);
   device->bustype = DRM_BUS_PCI;
   return device;

fail:
   free(device->deviceinfo.pci);
   free(device->businfo.pci);
   if (device->nodes) {
      free(device->nodes[DRM_NODE_RENDER]);
      free(device->nodes[DRM_NODE_PRIMARY]);
      free(device->nodes);
   }
   free(device);
   return NULL;
}

static bool
is_fake_device(drmDevicePtr device)
{
   return device && device->nodes && device->nodes[DRM_NODE_RENDER] &&
          (strcmp(device->nodes[DRM_NODE_RENDER], kgsl_path) == 0 ||
           strcmp(device->nodes[DRM_NODE_RENDER], mali_path) == 0);
}

static void
free_fake_device(drmDevicePtr device)
{
   if (!device)
      return;

   free(device->deviceinfo.pci);
   free(device->businfo.pci);
   if (device->nodes) {
      free(device->nodes[DRM_NODE_RENDER]);
      free(device->nodes[DRM_NODE_PRIMARY]);
      free(device->nodes);
   }
   free(device);
}

/* The node is there: kgsl if there is one, else mali. */
static const char *
compat_node_path(void)
{
   struct stat st;

   if (has_render_node())
      return NULL;
   if (stat(kgsl_path, &st) == 0)
      return kgsl_path;
   if (stat(mali_path, &st) == 0)
      return mali_path;
   return NULL;
}

static int
fake_device_result(drmDevicePtr *out, const char *node_path)
{
   if (!out)
      return -EINVAL;

   *out = make_fake_device(node_path);
   if (!*out)
      return -ENOMEM;

   if (logging())
      fprintf(stderr, "xdesx-drm: %s is a DRM render node\n", node_path);
   return 0;
}

int
drmGetDevices2(uint32_t flags, drmDevicePtr devices[], int max_devices)
{
   init_real();

   int count = real_drmGetDevices2 ? real_drmGetDevices2(flags, devices, max_devices) : 0;
   const char *node_path = compat_node_path();

   /* A phone has no /dev/dri at all, and libdrm answers that with an error rather than an empty list: the node this
    * file speaks for is then the one device there is. */
   if (count < 0) {
      if (!node_path)
         return count;
      count = 0;
   }

   if (!node_path)
      return count;

   /* A caller asking how many there are (devices == NULL) gets this one too. */
   if (!devices || max_devices <= 0)
      return count + 1;

   /* After the devices that really are DRM devices: a guest that has one keeps it as its first choice. */
   if (count >= max_devices || !(devices[count] = make_fake_device(node_path)))
      return count;

   if (logging())
      fprintf(stderr, "xdesx-drm: %s is a DRM render node\n", node_path);
   return count + 1;
}

int
drmGetDevices(drmDevicePtr devices[], int max_devices)
{
   return drmGetDevices2(0, devices, max_devices);
}

void
drmFreeDevices(drmDevicePtr devices[], int count)
{
   init_real();

   for (int i = 0; i < count; i++) {
      if (!devices || !devices[i])
         continue;
      if (is_fake_device(devices[i]))
         free_fake_device(devices[i]);
      else if (real_drmFreeDevice)
         real_drmFreeDevice(&devices[i]);
   }
}

void
drmFreeDevice(drmDevicePtr *device)
{
   init_real();

   if (device && is_fake_device(*device)) {
      free_fake_device(*device);
      *device = NULL;
      return;
   }

   if (real_drmFreeDevice)
      real_drmFreeDevice(device);
}

int
drmGetDeviceFromDevId(dev_t dev_id, uint32_t flags, drmDevicePtr *device)
{
   init_real();

   if (is_kgsl_dev(dev_id))
      return fake_device_result(device, kgsl_path);
   if (is_mali_dev(dev_id))
      return fake_device_result(device, mali_path);
   if (real_drmGetDeviceFromDevId)
      return real_drmGetDeviceFromDevId(dev_id, flags, device);

   errno = ENOSYS;
   return -1;
}

int
drmGetNodeTypeFromDevId(dev_t dev_id)
{
   init_real();

   if (is_kgsl_dev(dev_id) || is_mali_dev(dev_id))
      return DRM_NODE_RENDER;
   if (real_drmGetNodeTypeFromDevId)
      return real_drmGetNodeTypeFromDevId(dev_id);

   errno = ENOSYS;
   return -1;
}

int
drmGetDevice2(int fd, uint32_t flags, drmDevicePtr *device)
{
   init_real();

   if (is_kgsl_fd(fd))
      return fake_device_result(device, kgsl_path);
   if (is_mali_fd(fd))
      return fake_device_result(device, mali_path);
   if (real_drmGetDevice2)
      return real_drmGetDevice2(fd, flags, device);

   errno = ENOSYS;
   return -1;
}

int
drmGetDevice(int fd, drmDevicePtr *device)
{
   return drmGetDevice2(fd, 0, device);
}

int
drmGetNodeTypeFromFd(int fd)
{
   init_real();

   if (is_kgsl_fd(fd) || is_mali_fd(fd))
      return DRM_NODE_RENDER;
   if (real_drmGetNodeTypeFromFd)
      return real_drmGetNodeTypeFromFd(fd);

   errno = ENOSYS;
   return -1;
}

static char *
device_name(int fd)
{
   const char *path = has_render_node() ? NULL : compat_device_path_for_fd(fd);

   return path ? strdup(path) : NULL;
}

char *
drmGetDeviceNameFromFd2(int fd)
{
   init_real();

   char *name = device_name(fd);

   if (name)
      return name;
   return real_drmGetDeviceNameFromFd2 ? real_drmGetDeviceNameFromFd2(fd) : NULL;
}

char *
drmGetDeviceNameFromFd(int fd)
{
   init_real();

   char *name = device_name(fd);

   if (name)
      return name;
   return real_drmGetDeviceNameFromFd ? real_drmGetDeviceNameFromFd(fd) : NULL;
}

char *
drmGetRenderDeviceNameFromFd(int fd)
{
   init_real();

   char *name = device_name(fd);

   if (name)
      return name;
   return real_drmGetRenderDeviceNameFromFd ? real_drmGetRenderDeviceNameFromFd(fd) : NULL;
}

char *
drmGetPrimaryDeviceNameFromFd(int fd)
{
   init_real();

   char *name = device_name(fd);

   if (name)
      return name;
   return real_drmGetPrimaryDeviceNameFromFd ? real_drmGetPrimaryDeviceNameFromFd(fd) : NULL;
}

/* libva names the driver after this: "kgsl" is what finds kgsl_drv_video.so, and Mesa's loader resolves kgsl_dri.so
 * the same way. */
drmVersionPtr
drmGetVersion(int fd)
{
   init_real();

   const char *device_path = has_render_node() ? NULL : compat_device_path_for_fd(fd);
   if (!device_path)
      return real_drmGetVersion ? real_drmGetVersion(fd) : NULL;

   drmVersionPtr version = calloc(1, sizeof(*version));
   if (!version)
      return NULL;

   version->version_major = 1;
   version->name_len = 4;
   version->name = strdup(compat_driver_name_for_fd(fd));
   if (!version->name) {
      free(version);
      return NULL;
   }
   return version;
}

void
drmFreeVersion(drmVersionPtr version)
{
   init_real();

   if (!has_render_node() && version && version->name && version->name_len == 4 &&
       (memcmp(version->name, "kgsl", 4) == 0 || memcmp(version->name, "mali", 4) == 0)) {
      free(version->name);
      free(version);
      return;
   }

   if (real_drmFreeVersion)
      real_drmFreeVersion(version);
}
