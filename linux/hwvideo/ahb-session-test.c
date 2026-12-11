// SPDX-License-Identifier: MIT
/*
 * ahb-session-test: the session's fd -> AHardwareBuffer registry, one process apart, as the compositor will meet it.
 *
 * One process allocates a frame's planes as AHardwareBuffers the way the VA bridge does, registers them
 * (xdesk_ahb_register), and hands a child nothing but the dma-buf fds - which is all Firefox passes between its RDD
 * process and the process that samples the frame.  The child, whose table has never seen those fds, asks the session
 * for the buffers (xdesk_ahb_import), reads the producer's pattern back through the buffer it received, imports it into
 * the vendor Vulkan driver, and gives the reference back (xdesk_ahb_release).
 *
 * This compiles util/xdesk_ahb.c from the Mesa tree, so it tests the code and not a copy of its idea:
 *
 *   gcc -O2 -Wall -Wextra -Wno-missing-field-initializers -I VULKAN_INC \
 *       -I MESA_SRC -I MESA_BUILD/src -o ahb-session-test ahb-session-test.c MESA_SRC/util/xdesk_ahb.c \
 *       -l:libvulkan.so.1 -lpthread
 *
 * Run it where the vendor runtime is (the desktop terminal of a vendor session, or an SSH session that has /system and
 * xdesx-gpu-env's environment; it needs no display):
 *
 *   . /usr/local/bin/xdesk-gpu-env && ~/cbt/r102/ahb-session-test
 *
 * Exit 0 when every plane crossed and imported, 2 when one did not, 3 without the vendor ICD or libnativewindow.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#ifdef __linux__
#include <sys/sysmacros.h>
#include <ucontext.h>
#endif
#include <unistd.h>

#include <vulkan/vulkan.h>
#include <vulkan/vulkan_android.h> /* leaves struct AHardwareBuffer incomplete: no NDK headers needed */

#include "util/xdesk_ahb.h"

typedef struct AHardwareBuffer AHardwareBuffer;

/* AHardwareBuffer_Desc and native_handle_t, as libnativewindow lays them out (the same declarations tva_bridge.c
 * uses: neither header is on a build host). */
typedef struct
{
   uint32_t width, height, layers, format;
   uint64_t usage;
   uint32_t stride, rfu0;
   uint64_t rfu1;
} ahb_desc_api;
typedef struct
{
   int version, num_fds, num_ints;
   int data[];
} ahb_native_handle;

enum
{
   AHB_FORMAT_BGRA_8888 = 5,
   AHB_FORMAT_R8_UNORM = 0x38,
   AHB_USAGE_CPU_READ_OFTEN = 0x03,
   AHB_USAGE_CPU_WRITE_OFTEN = 0x03 << 4,
   AHB_USAGE_GPU_SAMPLED_IMAGE = 1u << 8,
};
_Static_assert(sizeof(ahb_desc_api) == 40, "AHardwareBuffer_Desc is 40 bytes");

static struct
{
   int (*allocate)(const ahb_desc_api *, AHardwareBuffer **);
   void (*release)(AHardwareBuffer *);
   void (*describe)(const AHardwareBuffer *, ahb_desc_api *);
   int (*lock)(AHardwareBuffer *, uint64_t, int32_t, const void *, void **);
   int (*unlock)(AHardwareBuffer *, int32_t *);
   const ahb_native_handle *(*native_handle)(const AHardwareBuffer *);
} ahb;

static int failures;

/* The guest has no ptrace and no gdb, so a crash here would be a bare "Segmentation fault" and a lost run: this says
 * where it was (the faulting address and the module the instruction is in) before the process goes. */
static void
crash_handler(int sig, siginfo_t *info, void *context)
{
#ifdef __linux__
   void *pc = (void *)((ucontext_t *)context)->uc_mcontext.pc;
   Dl_info where = {0};
   dladdr(pc, &where);
   fprintf(stderr, "CRASH signal %d at address %p, instruction in %s + %#lx\n", sig, info->si_addr,
           where.dli_fname ? where.dli_fname : "?", (unsigned long)((char *)pc - (char *)where.dli_fbase));
#endif
   _exit(139);
}

static void
say(const char *fmt, ...)
{
   va_list args;
   va_start(args, fmt);
   vprintf(fmt, args);
   va_end(args);
   putchar('\n');
   fflush(stdout);
}

static int
load_ahb_api(void)
{
   if (access("/system/lib64/libnativewindow.so", R_OK) != 0)
   {
      say("libnativewindow: /system/lib64/libnativewindow.so absent - this shell has no Android mounts");
      return 0;
   }
   void *bridge = dlopen("libhybris-common.so.1", RTLD_NOW | RTLD_LOCAL);
   void *(*open_android)(const char *, int) = bridge ? (void *(*)(const char *, int))dlsym(bridge, "hybris_dlopen") : NULL;
   void *(*symbol)(void *, const char *) = bridge ? (void *(*)(void *, const char *))dlsym(bridge, "hybris_dlsym") : NULL;
   if (!open_android || !symbol)
   {
      say("libnativewindow: libhybris-common missing or without hybris_dlopen");
      return 0;
   }
   void *lib = open_android("/system/lib64/libnativewindow.so", RTLD_NOW);
   if (!lib)
   {
      say("libnativewindow: hybris_dlopen failed");
      return 0;
   }
   ahb.allocate = (int (*)(const ahb_desc_api *, AHardwareBuffer **))symbol(lib, "AHardwareBuffer_allocate");
   ahb.release = (void (*)(AHardwareBuffer *))symbol(lib, "AHardwareBuffer_release");
   ahb.describe = (void (*)(const AHardwareBuffer *, ahb_desc_api *))symbol(lib, "AHardwareBuffer_describe");
   ahb.lock = (int (*)(AHardwareBuffer *, uint64_t, int32_t, const void *, void **))symbol(lib, "AHardwareBuffer_lock");
   ahb.unlock = (int (*)(AHardwareBuffer *, int32_t *))symbol(lib, "AHardwareBuffer_unlock");
   ahb.native_handle = (const ahb_native_handle *(*)(const AHardwareBuffer *))symbol(lib, "AHardwareBuffer_getNativeHandle");
   if (!ahb.allocate || !ahb.release || !ahb.describe || !ahb.lock || !ahb.unlock || !ahb.native_handle)
   {
      say("libnativewindow: no AHardwareBuffer_allocate/lock/getNativeHandle");
      return 0;
   }
   return 1;
}

/* ------------------------------------------------------------------------------------------------------------------
 * The vendor ICD, in the process that received the buffer
 * ---------------------------------------------------------------------------------------------------------------- */

static const char *vk_name(VkResult r)
{
   switch (r)
   {
   case VK_SUCCESS: return "VK_SUCCESS";
   case VK_ERROR_OUT_OF_HOST_MEMORY: return "VK_ERROR_OUT_OF_HOST_MEMORY";
   case VK_ERROR_OUT_OF_DEVICE_MEMORY: return "VK_ERROR_OUT_OF_DEVICE_MEMORY";
   case VK_ERROR_INITIALIZATION_FAILED: return "VK_ERROR_INITIALIZATION_FAILED";
   case VK_ERROR_INVALID_EXTERNAL_HANDLE: return "VK_ERROR_INVALID_EXTERNAL_HANDLE";
   default: return "VkResult";
   }
}

static int
import_into_vendor(AHardwareBuffer *buffer, uint32_t width, uint32_t height, const char *label)
{
   VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO};
   app.pApplicationName = "ahb-session-test";
   app.apiVersion = VK_API_VERSION_1_2;
   VkInstanceCreateInfo instance_info = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
   instance_info.pApplicationInfo = &app;
   VkInstance instance = VK_NULL_HANDLE;
   if (vkCreateInstance(&instance_info, NULL, &instance) != VK_SUCCESS)
   {
      say("  %s  no Vulkan instance in this shell: the import cannot be measured here", label);
      return 0;
   }
   uint32_t count = 0;
   vkEnumeratePhysicalDevices(instance, &count, NULL);
   VkPhysicalDevice *devices = calloc(count ? count : 1, sizeof(*devices));
   vkEnumeratePhysicalDevices(instance, &count, devices);
   VkPhysicalDevice physical = count ? devices[0] : VK_NULL_HANDLE;
   for (uint32_t i = 0; i < count; ++i)
   {
      VkPhysicalDeviceDriverProperties driver = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
      VkPhysicalDeviceProperties2 props2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
      props2.pNext = &driver;
      vkGetPhysicalDeviceProperties2(devices[i], &props2);
      if (driver.driverID == VK_DRIVER_ID_QUALCOMM_PROPRIETARY)
         physical = devices[i];
   }
   free(devices);
   if (!physical)
   {
      vkDestroyInstance(instance, NULL);
      return 0;
   }

   float priority = 1.0f;
   VkDeviceQueueCreateInfo queue_info = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
   queue_info.queueFamilyIndex = 0;
   queue_info.queueCount = 1;
   queue_info.pQueuePriorities = &priority;
   VkPhysicalDeviceVulkan11Features features11 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES};
   features11.samplerYcbcrConversion = VK_TRUE;
   const char *extensions[] = {VK_ANDROID_EXTERNAL_MEMORY_ANDROID_HARDWARE_BUFFER_EXTENSION_NAME};
   VkDeviceCreateInfo device_info = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
   device_info.pNext = &features11;
   device_info.queueCreateInfoCount = 1;
   device_info.pQueueCreateInfos = &queue_info;
   device_info.enabledExtensionCount = 1;
   device_info.ppEnabledExtensionNames = extensions;
   VkDevice device = VK_NULL_HANDLE;
   if (vkCreateDevice(physical, &device_info, NULL, &device) != VK_SUCCESS)
   {
      say("  %s  vkCreateDevice(Android AHB extension) failed", label);
      vkDestroyInstance(instance, NULL);
      return 0;
   }
   PFN_vkGetAndroidHardwareBufferPropertiesANDROID ahb_properties =
      (PFN_vkGetAndroidHardwareBufferPropertiesANDROID)vkGetDeviceProcAddr(device, "vkGetAndroidHardwareBufferPropertiesANDROID");

   VkAndroidHardwareBufferFormatPropertiesANDROID format_props = {
      VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_FORMAT_PROPERTIES_ANDROID};
   VkAndroidHardwareBufferPropertiesANDROID props = {VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_PROPERTIES_ANDROID};
   props.pNext = &format_props;
   VkResult result = ahb_properties ? ahb_properties(device, buffer, &props) : VK_ERROR_EXTENSION_NOT_PRESENT;
   if (result != VK_SUCCESS)
   {
      say("  %s  vkGetAndroidHardwareBufferPropertiesANDROID -> %s", label, vk_name(result));
      vkDestroyDevice(device, NULL);
      vkDestroyInstance(instance, NULL);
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
   image_info.extent = (VkExtent3D){width, height, 1};
   image_info.mipLevels = 1;
   image_info.arrayLayers = 1;
   image_info.samples = VK_SAMPLE_COUNT_1_BIT;
   image_info.tiling = VK_IMAGE_TILING_LINEAR;
   image_info.usage = VK_IMAGE_USAGE_SAMPLED_BIT;
   image_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
   image_info.initialLayout = VK_IMAGE_LAYOUT_PREINITIALIZED;
   VkImage image = VK_NULL_HANDLE;
   result = vkCreateImage(device, &image_info, NULL, &image);
   if (result != VK_SUCCESS)
   {
      say("  %s  vkCreateImage -> %s", label, vk_name(result));
      vkDestroyDevice(device, NULL);
      vkDestroyInstance(instance, NULL);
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
   result = vkAllocateMemory(device, &allocate_info, NULL, &memory);
   if (result != VK_SUCCESS)
   {
      say("  %s  vkAllocateMemory(%llu bytes) -> %s", label, (unsigned long long)props.allocationSize, vk_name(result));
      vkDestroyImage(device, image, NULL);
      vkDestroyDevice(device, NULL);
      vkDestroyInstance(instance, NULL);
      return 0;
   }
   result = vkBindImageMemory(device, image, memory, 0);
   VkSubresourceLayout layout = {0};
   VkImageSubresource subresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0};
   if (result == VK_SUCCESS)
      vkGetImageSubresourceLayout(device, image, &subresource, &layout);
   say("  %s  AHB import: alloc=%llu memoryType=%u pitch=%u bind=%s externalFormat=0x%llx", label,
       (unsigned long long)props.allocationSize, allocate_info.memoryTypeIndex, (unsigned)layout.rowPitch, vk_name(result),
       (unsigned long long)format_props.externalFormat);
   vkFreeMemory(device, memory, NULL);
   vkDestroyImage(device, image, NULL);
   vkDestroyDevice(device, NULL);
   vkDestroyInstance(instance, NULL);
   return result == VK_SUCCESS;
}

/* ------------------------------------------------------------------------------------------------------------------
 * Child: the process that did not allocate the frame
 * ---------------------------------------------------------------------------------------------------------------- */

/* The pattern this probe writes, per texel of `bytes` bytes: 1 (Y plane), 2 (chroma plane, RG_88) or 4 (BGRA).  A
 * buffer written at the wrong texel size is a write off the end of the mapping, so the size is a parameter, not an
 * assumption. */
static void
write_texel(uint8_t *p, unsigned bytes, uint32_t x, uint32_t y)
{
   switch (bytes)
   {
   case 1: p[0] = (uint8_t)((x * 7 + y * 13) & 0xff); break;
   case 2:
      p[0] = (uint8_t)(x & 0xff);
      p[1] = (uint8_t)(y & 0xff);
      break;
   default:
      p[0] = (uint8_t)(x & 0xff);
      p[1] = (uint8_t)(y & 0xff);
      p[2] = 0xab;
      p[3] = 0xff;
      break;
   }
}

static int
run_child(int fd, uint32_t width, uint32_t height, uint32_t format, unsigned bytes)
{
   struct xdesk_ahb_desc desc;
   bool owned = false;
   memset(&desc, 0xaa, sizeof(desc));
   void *buffer = xdesk_ahb_import(fd, &desc, &owned);
   if (!buffer)
   {
      say("  child: xdesk_ahb_import(fd %d) -> nothing: the session did not serve it", fd);
      return 1;
   }
   say("  child: xdesk_ahb_import(fd %d) -> %p, owned=%s", fd, buffer, owned ? "yes (a reference this process took)" : "no");

   ahb_desc_api api_desc;
   ahb.describe((AHardwareBuffer *)buffer, &api_desc);
   say("  child: describe %ux%u format=0x%x stride=%u", api_desc.width, api_desc.height, api_desc.format, api_desc.stride);

   /* The pattern the producer wrote, read through this process's own lock: the same memory, or not. */
   void *locked = NULL;
   int ok = 0;
   if (ahb.lock((AHardwareBuffer *)buffer, AHB_USAGE_CPU_READ_OFTEN, -1, NULL, &locked) != 0 || !locked)
      say("  child: AHardwareBuffer_lock failed");
   else
   {
      const uint8_t *base = locked;
      size_t row = (size_t)api_desc.stride * bytes;
      uint32_t x = api_desc.width / 2, y = api_desc.height / 2;
      uint8_t expected[4], got[4] = {0};
      const uint8_t *p = base + (size_t)y * row + (size_t)x * bytes;
      memcpy(got, p, bytes);
      write_texel(expected, bytes, x, y);
      ok = memcmp(got, expected, bytes) == 0;
      say("  child: lock read at %u,%u: %02x %02x (expected %02x %02x) -> %s the producer's pattern", x, y, got[0], got[1],
          expected[0], expected[1], ok ? "MATCHES" : "DIFFERS FROM");
      ahb.unlock((AHardwareBuffer *)buffer, NULL);
   }
   if (api_desc.width != width || api_desc.height != height || api_desc.format != format)
   {
      say("  child: the buffer is not the one that was asked for (%ux%u format 0x%x)", width, height, format);
      ok = 0;
   }

   int imported = import_into_vendor((AHardwareBuffer *)buffer, width, height, "child");
   xdesk_ahb_release(buffer);
   return ok && imported ? 0 : 1;
}

/* ------------------------------------------------------------------------------------------------------------------
 * Parent: the process that decoded the frame
 * ---------------------------------------------------------------------------------------------------------------- */

static void
fill_pattern(AHardwareBuffer *buffer, const ahb_desc_api *desc, unsigned bytes)
{
   void *locked = NULL;
   if (ahb.lock(buffer, AHB_USAGE_CPU_WRITE_OFTEN, -1, NULL, &locked) != 0 || !locked)
      return;
   uint8_t *base = locked;
   size_t row = (size_t)desc->stride * bytes;
   for (uint32_t y = 0; y < desc->height; ++y)
      for (uint32_t x = 0; x < desc->width; ++x)
         write_texel(base + (size_t)y * row + (size_t)x * bytes, bytes, x, y);
   ahb.unlock(buffer, NULL);
}

static void
one_plane(uint32_t hal_format, const char *name, uint32_t width, uint32_t height, unsigned bytes)
{
   say("\n[%s] AHardwareBuffer %ux%u format=0x%x, registered in this process, sampled in a child", name, width, height,
       hal_format);
   ahb_desc_api api_desc;
   memset(&api_desc, 0, sizeof(api_desc));
   api_desc.width = width;
   api_desc.height = height;
   api_desc.layers = 1;
   api_desc.format = hal_format;
   api_desc.usage = AHB_USAGE_CPU_READ_OFTEN | AHB_USAGE_CPU_WRITE_OFTEN | AHB_USAGE_GPU_SAMPLED_IMAGE;
   AHardwareBuffer *buffer = NULL;
   int allocated = ahb.allocate(&api_desc, &buffer);
   if (allocated != 0 || !buffer)
   {
      say("  allocate -> %d: gralloc refuses this format/usage", allocated);
      ++failures;
      return;
   }
   ahb.describe(buffer, &api_desc);
   fill_pattern(buffer, &api_desc, bytes);

   const ahb_native_handle *handle = ahb.native_handle(buffer);
   if (!handle || handle->num_fds < 1)
   {
      say("  the allocation has no native handle");
      ++failures;
      ahb.release(buffer);
      return;
   }
   int fd = dup(handle->data[0]);
   struct stat st;
   fstat(fd, &st);
   say("  allocate: %ux%u stride=%u px, fd %d (dev=%u:%u ino=%llu)", api_desc.width, api_desc.height, api_desc.stride, fd,
       (unsigned)major(st.st_dev), (unsigned)minor(st.st_dev), (unsigned long long)st.st_ino);

   /* What tva_bridge does with every surface it allocates: the fd a client will receive is the table's key. */
   struct xdesk_ahb_desc desc;
   memset(&desc, 0, sizeof(desc));
   desc.width = api_desc.width;
   desc.height = api_desc.height;
   desc.format = api_desc.format;
   desc.usage = api_desc.usage;
   desc.planes = 1;
   desc.stride[0] = api_desc.stride * bytes;
   desc.pixel_stride[0] = bytes;
   if (xdesk_ahb_register(handle->data[0], &desc, buffer) != 0)
   {
      say("  xdesk_ahb_register failed");
      ++failures;
      close(fd);
      ahb.release(buffer);
      return;
   }

   /* The child gets the fd and nothing else - no table, no pointer, no share of this process's memory. */
   pid_t pid = fork();
   if (pid == 0)
   {
      char fd_arg[16], w_arg[16], h_arg[16], f_arg[16], b_arg[16];
      snprintf(fd_arg, sizeof(fd_arg), "%d", fd);
      snprintf(w_arg, sizeof(w_arg), "%u", api_desc.width);
      snprintf(h_arg, sizeof(h_arg), "%u", api_desc.height);
      snprintf(f_arg, sizeof(f_arg), "%u", api_desc.format);
      snprintf(b_arg, sizeof(b_arg), "%u", bytes);
      execl("/proc/self/exe", "ahb-session-test", "--child", fd_arg, w_arg, h_arg, f_arg, b_arg, (char *)NULL);
      _exit(127);
   }
   close(fd);
   int status = 0;
   waitpid(pid, &status, 0);
   int passed = WIFEXITED(status) && WEXITSTATUS(status) == 0;
   say("  %s  %s", name, passed ? "PASS - crossed, matched and imported" : "FAIL");
   if (!passed)
      ++failures;
   /* The producer's own contract (util/xdesk_ahb.h): the entry goes before the buffer it points at. */
   xdesk_ahb_forget(buffer);
   ahb.release(buffer);
}

int
main(int argc, char **argv)
{
   /* Unbuffered on both sides: a probe that dies before its verdict has to have said how far it got. */
   setvbuf(stdout, NULL, _IONBF, 0);
   struct sigaction crash = {.sa_sigaction = crash_handler, .sa_flags = SA_SIGINFO};
   sigaction(SIGSEGV, &crash, NULL);
   sigaction(SIGBUS, &crash, NULL);
   if (argc == 7 && !strcmp(argv[1], "--child"))
   {
      if (!load_ahb_api())
         return 3;
      return run_child(atoi(argv[2]), (uint32_t)atoi(argv[3]), (uint32_t)atoi(argv[4]), (uint32_t)strtoul(argv[5], NULL, 10),
                       (unsigned)atoi(argv[6]));
   }

   say("ahb-session-test - the session's AHardwareBuffer registry, producer and consumer one process apart");
   say("environment : DISPLAY=%s XDESX_GPU_DIR=%s", getenv("DISPLAY") ? getenv("DISPLAY") : "-",
       getenv("XDESX_GPU_DIR") ? getenv("XDESX_GPU_DIR") : "-");
   if (!load_ahb_api())
   {
      say("verdict     : no libnativewindow - nothing to measure here");
      return 3;
   }
   /* An NV12 surface as the bridge makes it on this driver: the Y plane as R8, the chroma plane as RG_88. */
   one_plane(0x10e, "UV", 640, 360, 2);
   one_plane(AHB_FORMAT_R8_UNORM, "Y", 1280, 720, 1);
   say("\nverdict     : %s", failures ? "a plane did not cross and import" : "every plane crossed and imported");
   return failures ? 2 : 0;
}
