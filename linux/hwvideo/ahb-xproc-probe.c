// SPDX-License-Identifier: MIT
/*
 * ahb-xproc-probe: can an AHardwareBuffer cross from the process that made it to a process that did not?
 *
 * The question round 100 left: Firefox decodes in its RDD process (where the VA bridge allocates the frame as an
 * AHardwareBuffer) and composites in another one, and the only thing that crosses is a dma-buf fd. The vendor ICD
 * imports AHardwareBuffers and not dma-bufs, so the compositor needs an AHardwareBuffer of that fd. AHardwareBuffer
 * pointers are per process; the handle behind one is fds plus a few ints (gralloc's private_handle_t), and Android has
 * two ways to move that:
 *
 *   P1  AHardwareBuffer_sendHandleToUnixSocket / AHardwareBuffer_recvHandleFromUnixSocket (API 29): the platform's own
 *       handoff. Refuses a handle with numInts != 0, which a gralloc handle usually has - measured here, not assumed.
 *   P2  the same bytes by hand: SCM_RIGHTS for the fds, the ints as plain data, native_handle_create() in the
 *       receiver, AHardwareBuffer_createFromHandle() (API 34) to make a buffer of the handle the mapper built.
 *
 * Whichever works, it has to survive the last step: the receiver's vendor ICD imports the received buffer as a sampled
 * image (vkGetAndroidHardwareBufferPropertiesANDROID / vkCreateImage / vkAllocateMemory / vkBindImageMemory). The
 * pattern the parent wrote is read back through the child's own lock, so "the same memory" is a measured fact too.
 *
 * Build (phone, ~/cbt/inc has the four Khronos headers):
 *   gcc -O2 -Wall -Wextra -I inc -o ahb-xproc-probe ahb-xproc-probe.c -l:libvulkan.so.1
 * Run (no display needed, but the vendor runtime is):
 *   . /usr/local/bin/xdesk-gpu-env && ~/cbt/r102/ahb-xproc-probe
 * Exit status: 0 a handoff worked and the receiver imported what it got, 2 neither did, 3 no vendor ICD.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#ifdef __linux__
#include <sys/sysmacros.h>
#endif
#include <unistd.h>

#include <vulkan/vulkan.h>
#include <vulkan/vulkan_android.h> /* leaves struct AHardwareBuffer incomplete: no NDK headers needed */

typedef struct AHardwareBuffer AHardwareBuffer;

/* AHardwareBuffer_Desc; stride is in pixels. */
typedef struct
{
   uint32_t width, height, layers, format;
   uint64_t usage;
   uint32_t stride, rfu0;
   uint64_t rfu1;
} ahb_desc;
/* native_handle_t: fds first in data[], then ints. */
typedef struct
{
   int version, num_fds, num_ints;
   int data[];
} ahb_native_handle;

enum
{
   AHB_FORMAT_RGBA_8888 = 1,
   AHB_FORMAT_BGRA_8888 = 5,
   AHB_FORMAT_R8_UNORM = 0x38,
   AHB_USAGE_CPU_READ_OFTEN = 0x03,
   AHB_USAGE_CPU_WRITE_OFTEN = 0x03 << 4,
   AHB_USAGE_GPU_SAMPLED_IMAGE = 1u << 8,
   /* AHARDWAREBUFFER_CREATE_FROM_HANDLE_METHOD_* (API 34) */
   AHB_FROM_HANDLE_REGISTER = 0,
   AHB_FROM_HANDLE_CLONE = 1,
};
_Static_assert(sizeof(ahb_desc) == 40, "AHardwareBuffer_Desc is 40 bytes");

struct ahb_api
{
   int (*allocate)(const ahb_desc *, AHardwareBuffer **);
   void (*release)(AHardwareBuffer *);
   void (*describe)(const AHardwareBuffer *, ahb_desc *);
   int (*lock)(AHardwareBuffer *, uint64_t, int32_t, const void *, void **);
   int (*unlock)(AHardwareBuffer *, int32_t *);
   const ahb_native_handle *(*native_handle)(const AHardwareBuffer *);
   uint64_t (*get_id)(const AHardwareBuffer *);
   /* P1 */
   int (*send_handle)(const AHardwareBuffer *, int);
   int (*recv_handle)(int, AHardwareBuffer **);
   /* P2 */
   int (*create_from_handle)(const ahb_desc *, const ahb_native_handle *, int32_t, AHardwareBuffer **);
};
static struct ahb_api ahb;

static void say(const char *fmt, ...)
{
   va_list args;
   va_start(args, fmt);
   vprintf(fmt, args);
   va_end(args);
   putchar('\n');
   fflush(stdout);
}

static int failures;

/* ------------------------------------------------------------------------------------------------------------------
 * libnativewindow through libhybris (the same load tva_bridge makes)
 * ---------------------------------------------------------------------------------------------------------------- */

static int load_ahb_api(void)
{
   if (access("/system/lib64/libnativewindow.so", R_OK) != 0)
   {
      say("libnativewindow: /system/lib64/libnativewindow.so absent - this shell has no Android mounts");
      return 0;
   }
   void *bridge = dlopen("libhybris-common.so.1", RTLD_NOW | RTLD_LOCAL);
   if (!bridge)
   {
      say("libnativewindow: dlopen(libhybris-common.so.1): %s", dlerror());
      return 0;
   }
   void *(*open_android)(const char *, int) = (void *(*)(const char *, int))dlsym(bridge, "hybris_dlopen");
   void *(*symbol)(void *, const char *) = (void *(*)(void *, const char *))dlsym(bridge, "hybris_dlsym");
   if (!open_android || !symbol)
   {
      say("libnativewindow: libhybris-common has no hybris_dlopen/hybris_dlsym");
      return 0;
   }
   void *lib = open_android("/system/lib64/libnativewindow.so", RTLD_NOW);
   if (!lib)
   {
      say("libnativewindow: hybris_dlopen failed (XDESX_GPU_DIR=%s)", getenv("XDESX_GPU_DIR") ? getenv("XDESX_GPU_DIR") : "-");
      return 0;
   }
   ahb.allocate = (int (*)(const ahb_desc *, AHardwareBuffer **))symbol(lib, "AHardwareBuffer_allocate");
   ahb.release = (void (*)(AHardwareBuffer *))symbol(lib, "AHardwareBuffer_release");
   ahb.describe = (void (*)(const AHardwareBuffer *, ahb_desc *))symbol(lib, "AHardwareBuffer_describe");
   ahb.lock = (int (*)(AHardwareBuffer *, uint64_t, int32_t, const void *, void **))symbol(lib, "AHardwareBuffer_lock");
   ahb.unlock = (int (*)(AHardwareBuffer *, int32_t *))symbol(lib, "AHardwareBuffer_unlock");
   ahb.native_handle = (const ahb_native_handle *
                        (*)(const AHardwareBuffer *))symbol(lib, "AHardwareBuffer_getNativeHandle");
   ahb.get_id = (uint64_t(*)(const AHardwareBuffer *))symbol(lib, "AHardwareBuffer_getId");
   ahb.send_handle = (int (*)(const AHardwareBuffer *, int))symbol(lib, "AHardwareBuffer_sendHandleToUnixSocket");
   ahb.recv_handle = (int (*)(int, AHardwareBuffer **))symbol(lib, "AHardwareBuffer_recvHandleFromUnixSocket");
   ahb.create_from_handle = (int (*)(const ahb_desc *, const ahb_native_handle *, int32_t,
                                    AHardwareBuffer **))symbol(lib, "AHardwareBuffer_createFromHandle");
   say("libnativewindow: allocate=%s lock=%s nativeHandle=%s sendHandleToUnixSocket=%s recvHandleFromUnixSocket=%s "
       "createFromHandle=%s",
       ahb.allocate ? "yes" : "no", ahb.lock ? "yes" : "no", ahb.native_handle ? "yes" : "no",
       ahb.send_handle ? "yes" : "no", ahb.recv_handle ? "yes" : "no", ahb.create_from_handle ? "yes" : "no");
   return ahb.allocate && ahb.release && ahb.describe && ahb.lock && ahb.unlock && ahb.native_handle;
}

/* ------------------------------------------------------------------------------------------------------------------
 * Vulkan: the vendor ICD as the receiving process gets it
 * ---------------------------------------------------------------------------------------------------------------- */

static const char *vk_name(VkResult r)
{
   switch (r)
   {
   case VK_SUCCESS: return "VK_SUCCESS";
   case VK_ERROR_OUT_OF_HOST_MEMORY: return "VK_ERROR_OUT_OF_HOST_MEMORY";
   case VK_ERROR_OUT_OF_DEVICE_MEMORY: return "VK_ERROR_OUT_OF_DEVICE_MEMORY";
   case VK_ERROR_INITIALIZATION_FAILED: return "VK_ERROR_INITIALIZATION_FAILED";
   case VK_ERROR_EXTENSION_NOT_PRESENT: return "VK_ERROR_EXTENSION_NOT_PRESENT";
   case VK_ERROR_FEATURE_NOT_PRESENT: return "VK_ERROR_FEATURE_NOT_PRESENT";
   case VK_ERROR_INVALID_EXTERNAL_HANDLE: return "VK_ERROR_INVALID_EXTERNAL_HANDLE";
   case VK_ERROR_FORMAT_NOT_SUPPORTED: return "VK_ERROR_FORMAT_NOT_SUPPORTED";
   default: return "VkResult";
   }
}

struct gpu
{
   VkInstance instance;
   VkPhysicalDevice physical;
   VkDevice device;
   PFN_vkGetAndroidHardwareBufferPropertiesANDROID ahb_properties;
};

/* Import `buffer` into the vendor device and report what the driver made of it. Returns 1 on success. */
static int import_in_child(struct gpu *g, AHardwareBuffer *buffer, const ahb_desc *desc, const char *label)
{
   VkAndroidHardwareBufferFormatPropertiesANDROID format_props = {
      VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_FORMAT_PROPERTIES_ANDROID};
   VkAndroidHardwareBufferPropertiesANDROID props = {VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_PROPERTIES_ANDROID};
   props.pNext = &format_props;
   VkResult result = g->ahb_properties(g->device, buffer, &props);
   if (result != VK_SUCCESS)
   {
      say("  %s  vkGetAndroidHardwareBufferPropertiesANDROID -> %s", label, vk_name(result));
      return 0;
   }
   VkExternalFormatANDROID external_format = {VK_STRUCTURE_TYPE_EXTERNAL_FORMAT_ANDROID};
   external_format.externalFormat = format_props.externalFormat;
   VkExternalMemoryImageCreateInfo external = {VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO};
   external.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID;
   if (format_props.externalFormat)
      external.pNext = &external_format;

   VkImageCreateInfo image_info = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
   image_info.pNext = &external;
   image_info.imageType = VK_IMAGE_TYPE_2D;
   image_info.format = format_props.externalFormat ? VK_FORMAT_UNDEFINED : format_props.format;
   image_info.extent = (VkExtent3D){desc->width, desc->height, 1};
   image_info.mipLevels = 1;
   image_info.arrayLayers = 1;
   image_info.samples = VK_SAMPLE_COUNT_1_BIT;
   image_info.tiling = VK_IMAGE_TILING_LINEAR;
   image_info.usage = VK_IMAGE_USAGE_SAMPLED_BIT;
   image_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
   image_info.initialLayout = VK_IMAGE_LAYOUT_PREINITIALIZED;
   VkImage image = VK_NULL_HANDLE;
   result = vkCreateImage(g->device, &image_info, NULL, &image);
   if (result != VK_SUCCESS)
   {
      say("  %s  vkCreateImage(%s, %ux%u EXT) -> %s", label, format_props.externalFormat ? "external" : "format",
          image_info.extent.width, image_info.extent.height, vk_name(result));
      return 0;
   }
   VkImportAndroidHardwareBufferInfoANDROID import = {VK_STRUCTURE_TYPE_IMPORT_ANDROID_HARDWARE_BUFFER_INFO_ANDROID};
   import.buffer = buffer;
   VkMemoryDedicatedAllocateInfo dedicated = {VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
   dedicated.image = image;
   dedicated.pNext = &import;
   VkMemoryAllocateInfo allocate_info = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
   allocate_info.pNext = &dedicated;
   allocate_info.allocationSize = props.allocationSize;
   allocate_info.memoryTypeIndex = props.memoryTypeBits ? (uint32_t)__builtin_ctz(props.memoryTypeBits) : 0;
   VkDeviceMemory memory = VK_NULL_HANDLE;
   result = vkAllocateMemory(g->device, &allocate_info, NULL, &memory);
   if (result != VK_SUCCESS)
   {
      say("  %s  vkAllocateMemory(%llu bytes, type %u) -> %s", label, (unsigned long long)props.allocationSize,
          allocate_info.memoryTypeIndex, vk_name(result));
      vkDestroyImage(g->device, image, NULL);
      return 0;
   }
   result = vkBindImageMemory(g->device, image, memory, 0);
   VkSubresourceLayout layout = {0};
   VkImageSubresource subresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0};
   if (result == VK_SUCCESS)
      vkGetImageSubresourceLayout(g->device, image, &subresource, &layout);
   say("  %s  import: format=%s externalFormat=0x%llx alloc=%llu memoryType=%u pitch=%u bind=%s", label,
       format_props.externalFormat ? "UNDEFINED" : "native", (unsigned long long)format_props.externalFormat,
       (unsigned long long)props.allocationSize, allocate_info.memoryTypeIndex, (unsigned)layout.rowPitch,
       vk_name(result));
   vkFreeMemory(g->device, memory, NULL);
   vkDestroyImage(g->device, image, NULL);
   return result == VK_SUCCESS;
}

static int child_gpu(struct gpu *g)
{
   VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO};
   app.pApplicationName = "ahb-xproc-probe";
   app.apiVersion = VK_API_VERSION_1_2;
   VkInstanceCreateInfo ci = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
   ci.pApplicationInfo = &app;
   VkResult result = vkCreateInstance(&ci, NULL, &g->instance);
   if (result != VK_SUCCESS)
   {
      say("  child: vkCreateInstance -> %s (no vendor ICD in this shell)", vk_name(result));
      return 0;
   }
   uint32_t count = 0;
   vkEnumeratePhysicalDevices(g->instance, &count, NULL);
   VkPhysicalDevice *devices = calloc(count ? count : 1, sizeof(*devices));
   vkEnumeratePhysicalDevices(g->instance, &count, devices);
   g->physical = count ? devices[0] : VK_NULL_HANDLE;
   for (uint32_t i = 0; i < count; ++i)
   {
      VkPhysicalDeviceDriverProperties driver = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
      VkPhysicalDeviceProperties2 props2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
      props2.pNext = &driver;
      vkGetPhysicalDeviceProperties2(devices[i], &props2);
      say("  child: device %u: %s (driverID %u)", i, props2.properties.deviceName, driver.driverID);
      if (driver.driverID == VK_DRIVER_ID_QUALCOMM_PROPRIETARY)
         g->physical = devices[i];
   }
   free(devices);
   if (!g->physical)
      return 0;

   uint32_t families = 0;
   vkGetPhysicalDeviceQueueFamilyProperties(g->physical, &families, NULL);
   VkQueueFamilyProperties *queue_props = calloc(families ? families : 1, sizeof(*queue_props));
   vkGetPhysicalDeviceQueueFamilyProperties(g->physical, &families, queue_props);
   uint32_t family = UINT32_MAX;
   for (uint32_t i = 0; i < families; ++i)
      if (queue_props[i].queueFlags & VK_QUEUE_COMPUTE_BIT)
      {
         family = i;
         break;
      }
   free(queue_props);
   if (family == UINT32_MAX)
      return 0;
   float priority = 1.0f;
   VkDeviceQueueCreateInfo queue_info = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
   queue_info.queueFamilyIndex = family;
   queue_info.queueCount = 1;
   queue_info.pQueuePriorities = &priority;
   VkPhysicalDeviceVulkan11Features features11 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES};
   features11.samplerYcbcrConversion = VK_TRUE;
   VkDeviceCreateInfo device_info = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
   device_info.pNext = &features11;
   device_info.queueCreateInfoCount = 1;
   device_info.pQueueCreateInfos = &queue_info;
   const char *extensions[] = {VK_ANDROID_EXTERNAL_MEMORY_ANDROID_HARDWARE_BUFFER_EXTENSION_NAME};
   device_info.enabledExtensionCount = 1;
   device_info.ppEnabledExtensionNames = extensions;
   result = vkCreateDevice(g->physical, &device_info, NULL, &g->device);
   if (result != VK_SUCCESS)
   {
      say("  child: vkCreateDevice(AHB extension) -> %s", vk_name(result));
      return 0;
   }
   g->ahb_properties = (PFN_vkGetAndroidHardwareBufferPropertiesANDROID)vkGetDeviceProcAddr(
      g->device, "vkGetAndroidHardwareBufferPropertiesANDROID");
   return g->ahb_properties != NULL;
}

/* ------------------------------------------------------------------------------------------------------------------
 * The two handoffs
 * ---------------------------------------------------------------------------------------------------------------- */

/* P1: AHardwareBuffer_sendHandleToUnixSocket. Returns 1 when the child reports success. */
static int handoff_socket(AHardwareBuffer *buffer, const char *label)
{
   int fds[2];
   if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) != 0)
   {
      say("  %s  socketpair: %s", label, strerror(errno));
      return 0;
   }
   int child_end = fds[1];
   int result = ahb.send_handle(buffer, fds[0]);
   say("  %s  AHardwareBuffer_sendHandleToUnixSocket -> %d (%s)", label, result,
       result == 0 ? "sent" : result < 0 ? strerror(-result) : "non-zero");
   if (result != 0)
   {
      close(fds[0]);
      close(fds[1]);
      return 0;
   }
   pid_t pid = fork();
   if (pid == 0)
   {
      char fd[16];
      snprintf(fd, sizeof(fd), "%d", child_end);
      execl("/proc/self/exe", "ahb-xproc-probe", "--child-socket", fd, (char *)NULL);
      _exit(127);
   }
   close(fds[0]);
   close(child_end);
   int status = 0;
   waitpid(pid, &status, 0);
   return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

/* P2: fds + ints by hand, then AHardwareBuffer_createFromHandle in the receiver. */
static int handoff_raw(AHardwareBuffer *buffer, const char *label, int method)
{
   const ahb_native_handle *handle = ahb.native_handle(buffer);
   if (!handle)
      return 0;
   int fds[2];
   if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) != 0)
      return 0;
   size_t ints_bytes = (size_t)handle->num_ints * sizeof(int);
   struct msghdr msg = {0};
   struct iovec iov = {.iov_base = handle->data + handle->num_fds, .iov_len = ints_bytes};
   msg.msg_iov = &iov;
   msg.msg_iovlen = 1;
   char control[CMSG_SPACE(sizeof(int) * 8)] = {0};
   msg.msg_control = control;
   msg.msg_controllen = CMSG_SPACE(sizeof(int) * (size_t)handle->num_fds);
   struct cmsghdr *cmsg = CMSG_FIRSTHDR(&msg);
   cmsg->cmsg_level = SOL_SOCKET;
   cmsg->cmsg_type = SCM_RIGHTS;
   cmsg->cmsg_len = CMSG_LEN(sizeof(int) * (size_t)handle->num_fds);
   memcpy(CMSG_DATA(cmsg), handle->data, sizeof(int) * (size_t)handle->num_fds);
   ssize_t sent = sendmsg(fds[0], &msg, 0);
   say("  %s  sendmsg(%d fds, %d ints) -> %zd%s", label, handle->num_fds, handle->num_ints, sent,
       sent < 0 ? strerror(errno) : "");
   if (sent < 0)
   {
      close(fds[0]);
      close(fds[1]);
      return 0;
   }
   pid_t pid = fork();
   if (pid == 0)
   {
      char fd[16], mode[16], count[48];
      snprintf(fd, sizeof(fd), "%d", fds[1]);
      snprintf(mode, sizeof(mode), "%d", method);
      snprintf(count, sizeof(count), "%d,%d", handle->num_fds, handle->num_ints);
      execl("/proc/self/exe", "ahb-xproc-probe", "--child-raw", fd, mode, count, (char *)NULL);
      _exit(127);
   }
   close(fds[0]);
   close(fds[1]);
   int status = 0;
   waitpid(pid, &status, 0);
   return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

/* ------------------------------------------------------------------------------------------------------------------
 * Child roles
 * ---------------------------------------------------------------------------------------------------------------- */

/* Read back what the parent wrote, through this process's own lock: is the memory the same? */
static int child_pattern_ok(AHardwareBuffer *buffer, const ahb_desc *desc)
{
   void *locked = NULL;
   if (ahb.lock(buffer, AHB_USAGE_CPU_READ_OFTEN, -1, NULL, &locked) != 0 || !locked)
   {
      say("  child: AHardwareBuffer_lock -> failed");
      return 0;
   }
   const uint8_t *base = locked;
   size_t row = (size_t)desc->stride * (desc->format == AHB_FORMAT_R8_UNORM ? 1 : 4);
   uint32_t x = desc->width / 2, y = desc->height / 2;
   const uint8_t *p = base + (size_t)y * row + (size_t)x * (desc->format == AHB_FORMAT_R8_UNORM ? 1 : 4);
   int ok;
   if (desc->format == AHB_FORMAT_R8_UNORM)
      ok = *p == (uint8_t)((x * 7 + y * 13) & 0xff);
   else
      ok = p[0] == (uint8_t)(x & 0xff) && p[1] == (uint8_t)(y & 0xff) && p[2] == 0xAB;
   say("  child: lock read at %u,%u: %02x %02x %02x -> %s the parent's pattern", x, y, p[0], p[1], p[2],
       ok ? "MATCHES" : "differs from");
   ahb.unlock(buffer, NULL);
   return ok;
}

static int child_finish(AHardwareBuffer *buffer, const char *label)
{
   ahb_desc desc;
   ahb.describe(buffer, &desc);
   const ahb_native_handle *handle = ahb.native_handle(buffer);
   say("  child: describe %ux%u format=0x%x stride=%u; native numFds=%d numInts=%d", desc.width, desc.height,
       desc.format, desc.stride, handle ? handle->num_fds : -1, handle ? handle->num_ints : -1);
   int same_memory = child_pattern_ok(buffer, &desc);
   struct gpu g;
   memset(&g, 0, sizeof(g));
   int imported = 0;
   if (child_gpu(&g))
      imported = import_in_child(&g, buffer, &desc, label);
   else
      say("  child: no vendor device");
   if (g.device)
      vkDestroyDevice(g.device, NULL);
   if (g.instance)
      vkDestroyInstance(g.instance, NULL);
   ahb.release(buffer);
   return same_memory && imported;
}

static int run_child_socket(int fd)
{
   AHardwareBuffer *buffer = NULL;
   int result = ahb.recv_handle(fd, &buffer);
   say("  child: AHardwareBuffer_recvHandleFromUnixSocket -> %d (%s)", result,
       result == 0 ? "received" : result < 0 ? strerror(-result) : "non-zero");
   if (result != 0 || !buffer)
      return 1;
   return child_finish(buffer, "recv") ? 0 : 1;
}

static int run_child_raw(int fd, int method, int num_fds, int num_ints)
{
   size_t ints_bytes = (size_t)num_ints * sizeof(int);
   char *ints = ints_bytes ? calloc(1, ints_bytes) : NULL;
   struct msghdr msg = {0};
   struct iovec iov = {.iov_base = ints, .iov_len = ints_bytes};
   msg.msg_iov = &iov;
   msg.msg_iovlen = 1;
   char control[CMSG_SPACE(sizeof(int) * 8)] = {0};
   msg.msg_control = control;
   msg.msg_controllen = CMSG_SPACE(sizeof(int) * (size_t)num_fds);
   ssize_t got = recvmsg(fd, &msg, 0);
   if (got < 0 && ints_bytes)
   {
      say("  child: recvmsg: %s", strerror(errno));
      return 1;
   }
   int fds[8];
   int fd_count = 0;
   for (struct cmsghdr *cmsg = CMSG_FIRSTHDR(&msg); cmsg; cmsg = CMSG_NXTHDR(&msg, cmsg))
      if (cmsg->cmsg_level == SOL_SOCKET && cmsg->cmsg_type == SCM_RIGHTS)
      {
         fd_count = (int)((cmsg->cmsg_len - CMSG_LEN(0)) / sizeof(int));
         memcpy(fds, CMSG_DATA(cmsg), sizeof(int) * (size_t)fd_count);
      }
   say("  child: recvmsg -> %zd bytes of ints, %d fds", got, fd_count);
   if (!fd_count)
      return 1;

   static int data[3 + 8 + 64];
   ahb_native_handle *handle = (ahb_native_handle *)data;
   handle->version = 12; /* sizeof(native_handle_t) */
   handle->num_fds = fd_count;
   handle->num_ints = num_ints;
   memcpy(handle->data, fds, sizeof(int) * (size_t)fd_count);
   memcpy(handle->data + fd_count, ints, ints_bytes);

   ahb_desc desc;
   memset(&desc, 0, sizeof(desc));
   /* The receiver does not know the geometry from a handle alone; the registry that keys the lookup knows it, so here
    * it is taken from the sender (argv) - see the protocol note in the report. */
   desc.width = (uint32_t)atoi(getenv("PROBE_W") ? getenv("PROBE_W") : "0");
   desc.height = (uint32_t)atoi(getenv("PROBE_H") ? getenv("PROBE_H") : "0");
   desc.layers = 1;
   desc.format = (uint32_t)atoi(getenv("PROBE_FORMAT") ? getenv("PROBE_FORMAT") : "0");
   desc.usage = AHB_USAGE_CPU_READ_OFTEN | AHB_USAGE_CPU_WRITE_OFTEN | AHB_USAGE_GPU_SAMPLED_IMAGE;
   AHardwareBuffer *buffer = NULL;
   int result = ahb.create_from_handle(&desc, handle, method, &buffer);
   say("  child: AHardwareBuffer_createFromHandle(method %d) -> %d (%s)", method, result,
       result == 0 ? "ok" : result < 0 ? strerror(-result) : "non-zero");
   if (result != 0 || !buffer)
      return 1;
   return child_finish(buffer, "fromHandle") ? 0 : 1;
}

/* ------------------------------------------------------------------------------------------------------------------
 * Parent
 * ---------------------------------------------------------------------------------------------------------------- */

static void fill_pattern(AHardwareBuffer *buffer, const ahb_desc *desc)
{
   void *locked = NULL;
   if (ahb.lock(buffer, AHB_USAGE_CPU_WRITE_OFTEN, -1, NULL, &locked) != 0 || !locked)
      return;
   uint8_t *base = locked;
   int r8 = desc->format == AHB_FORMAT_R8_UNORM;
   size_t row = (size_t)desc->stride * (r8 ? 1 : 4);
   for (uint32_t y = 0; y < desc->height; ++y)
      for (uint32_t x = 0; x < desc->width; ++x)
      {
         uint8_t *p = base + (size_t)y * row + (size_t)x * (r8 ? 1 : 4);
         if (r8)
            *p = (uint8_t)((x * 7 + y * 13) & 0xff);
         else
         {
            p[0] = (uint8_t)(x & 0xff);
            p[1] = (uint8_t)(y & 0xff);
            p[2] = 0xAB;
            p[3] = 0xff;
         }
      }
   ahb.unlock(buffer, NULL);
}

static void one_buffer(uint32_t hal_format, const char *name, uint32_t width, uint32_t height)
{
   say("\n[%s] AHardwareBuffer %ux%u format=0x%x", name, width, height, hal_format);
   ahb_desc desc;
   memset(&desc, 0, sizeof(desc));
   desc.width = width;
   desc.height = height;
   desc.layers = 1;
   desc.format = hal_format;
   desc.usage = AHB_USAGE_CPU_READ_OFTEN | AHB_USAGE_CPU_WRITE_OFTEN | AHB_USAGE_GPU_SAMPLED_IMAGE;
   AHardwareBuffer *buffer = NULL;
   int allocated = ahb.allocate(&desc, &buffer);
   if (allocated != 0 || !buffer)
   {
      say("  allocate -> %d: gralloc refuses this format/usage", allocated);
      ++failures;
      return;
   }
   ahb.describe(buffer, &desc);
   const ahb_native_handle *handle = ahb.native_handle(buffer);
   struct stat st;
   int have_stat = handle && handle->num_fds > 0 && fstat(handle->data[0], &st) == 0;
   say("  allocate: %ux%u stride=%u px; native numFds=%d numInts=%d; fd[0] dev=%u:%u ino=%llu size=%lld",
       desc.width, desc.height, desc.stride, handle ? handle->num_fds : -1, handle ? handle->num_ints : -1,
       have_stat ? (unsigned)major(st.st_dev) : 0, have_stat ? (unsigned)minor(st.st_dev) : 0,
       have_stat ? (unsigned long long)st.st_ino : 0, have_stat ? (long long)st.st_size : 0);
   fill_pattern(buffer, &desc);

   char w[16], h[16], f[16];
   snprintf(w, sizeof(w), "%u", desc.width);
   snprintf(h, sizeof(h), "%u", desc.height);
   snprintf(f, sizeof(f), "%u", desc.format);
   setenv("PROBE_W", w, 1);
   setenv("PROBE_H", h, 1);
   setenv("PROBE_FORMAT", f, 1);

   int p1 = 0, p2 = 0;
   if (ahb.send_handle && ahb.recv_handle)
      p1 = handoff_socket(buffer, name);
   else
      say("  %s  P1 not available: no sendHandleToUnixSocket/recvHandleFromUnixSocket", name);
   if (ahb.create_from_handle)
   {
      p2 = handoff_raw(buffer, name, AHB_FROM_HANDLE_CLONE);
      if (!p2)
         p2 = handoff_raw(buffer, name, AHB_FROM_HANDLE_REGISTER);
   }
   else
      say("  %s  P2 not available: no AHardwareBuffer_createFromHandle", name);
   say("  %s  result: socket-%s fromHandle-%s", name, p1 ? "PASS" : "FAIL", p2 ? "PASS" : "FAIL");
   if (!p1 && !p2)
      ++failures;
   ahb.release(buffer);
}

int main(int argc, char **argv)
{
   if (argc >= 3 && !strcmp(argv[1], "--child-socket"))
   {
      setvbuf(stdout, NULL, _IONBF, 0);
      if (!load_ahb_api())
         return 1;
      return run_child_socket(atoi(argv[2]));
   }
   if (argc >= 5 && !strcmp(argv[1], "--child-raw"))
   {
      setvbuf(stdout, NULL, _IONBF, 0);
      if (!load_ahb_api())
         return 1;
      int num_fds = 0, num_ints = 0;
      sscanf(argv[4], "%d,%d", &num_fds, &num_ints);
      return run_child_raw(atoi(argv[2]), atoi(argv[3]), num_fds, num_ints);
   }

   say("ahb-xproc-probe - an AHardwareBuffer in a process that did not allocate it (no display needed)");
   say("environment : XDESX_GPU_DIR=%s VK_DRIVER_FILES=%s", getenv("XDESX_GPU_DIR") ? getenv("XDESX_GPU_DIR") : "-",
       getenv("VK_DRIVER_FILES") ? getenv("VK_DRIVER_FILES") : "-");
   if (!load_ahb_api())
   {
      say("verdict     : no libnativewindow - nothing to measure here");
      return 3;
   }
   one_buffer(AHB_FORMAT_BGRA_8888, "P-rgb", 322, 181);
   one_buffer(AHB_FORMAT_R8_UNORM, "P-y", 1280, 720);
   say("\nverdict     : %s", failures ? "at least one buffer did not cross and import" : "every buffer crossed and imported");
   return failures ? 2 : 0;
}
