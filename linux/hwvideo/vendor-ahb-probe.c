// SPDX-License-Identifier: MIT
/*
 * vendor-ahb-probe: one run on the Qualcomm vendor Vulkan driver answers the two questions round 18 left open
 * (scratchpad/vendor-ahb-design.md, sections 3 and 7, step 0).
 *
 *   A  can the vendor ICD import a LINEAR, CPU-written AHardwareBuffer as a sampled image, sample it and read
 *      back the pixels we wrote? BGRA8 and RGBA8 through libnativewindow over hybris (the allocation the bridge
 *      would make), and NV12 (G8_B8R8_2PLANE_420) when the driver offers an external format for it.
 *   B  the fallback: a linear, host-visible Vulkan image exported as OPAQUE_FD, written from the CPU, imported
 *      again as an image (same device, then a second device, the way zink's memobj path does it) and sampled.
 *
 * Every case prints its Vulkan result codes and PASS/FAIL/SKIP; the last block is the verdict the implementation
 * reads. Exit status: 0 every executed case passed, 2 a case failed, 3 the vendor driver was not the one loaded.
 *
 * Build, on the phone in ~/cbt:
 *   gcc -O2 -Wall -Wextra -I inc -o ahb-probe vendor-ahb-probe.c -l:libvulkan.so.1
 * inc/vulkan/ holds the four Khronos headers (Apache-2.0) the file includes; libvulkan-dev would install the same
 * under /usr/include, so this build needs no package.
 *
 * Run, in the desktop terminal of the vendor session (it has /system, /vendor and the bundle's environment):
 *   . /usr/local/bin/xdesx-gpu-env && ~/cbt/ahb-probe
 * The probe needs no X display and creates no swapchain: it samples an image into a storage buffer.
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
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/types.h>
#ifdef __linux__
#include <sys/sysmacros.h>
#endif
#include <unistd.h>

#include <vulkan/vulkan.h>
#include <vulkan/vulkan_android.h> /* leaves struct AHardwareBuffer incomplete: no NDK headers needed */

#include "vendor-ahb-probe-spirv.h"

/* ------------------------------------------------------------------------------------------------------------------
 * AHardwareBuffer through libnativewindow over hybris (the allocation path xdesx-ahb.inc uses for the swapchain)
 * ---------------------------------------------------------------------------------------------------------------- */

typedef struct AHardwareBuffer AHardwareBuffer;
typedef struct
{
   int32_t left, top, right, bottom;
} ahb_rect;
/* AHardwareBuffer_Desc; stride is in pixels. */
typedef struct
{
   uint32_t width, height, layers, format;
   uint64_t usage;
   uint32_t stride, rfu0;
   uint64_t rfu1;
} ahb_desc;
typedef struct
{
   void *data;
   uint32_t pixel_stride;
   uint32_t row_stride;
} ahb_plane;
/* AHardwareBuffer_Planes (android/hardware_buffer.h, API 26): the plane count, then four plane descriptors.  Both
 * mistakes this probe made on its first run are here: the count is the first member and is not optional (without it
 * every field is read eight bytes early and plane[0].data is a pointer assembled from the count and padding), and the
 * two strides are *pixelStride* then *rowStride* - the opposite of the order a name like "stride" invites.  Read the
 * other way round, a 320-wide Y plane reports row stride 1 and pixel stride 320, and filling it writes past the
 * mapping (zc20/ahb.txt: "planes 0: stride=394723328 pixelStride=113", exit=139). */
typedef struct
{
   uint32_t plane_count;
   ahb_plane plane[4];
} ahb_planes;
/* The ABI above, checked at compile time rather than at the first write: a uint32 count, four bytes of padding to the
 * pointer's alignment, and four 16-byte {void*, uint32, uint32} descriptors = 72 bytes on LP64.  android's struct is
 * the same shape; the crash this probe began with was that assertion missing. */
_Static_assert(sizeof(ahb_plane) == 16, "AHardwareBuffer_Plane is a pointer and two uint32");
_Static_assert(sizeof(ahb_planes) == 72, "AHardwareBuffer_Planes is a count and four plane descriptors");
_Static_assert(sizeof(ahb_desc) == 40, "AHardwareBuffer_Desc is 40 bytes");
/* native_handle_t: fds first in data[], then ints. */
typedef struct
{
   int version, num_fds, num_ints;
   int data[];
} ahb_native_handle;

/* android/hardware_buffer.h, stable since API 26.  R8_UNORM (0x38) is what a Y plane would be; there is no
 * AHARDWAREBUFFER_FORMAT_R8G8_UNORM in that header (the two-channel entries are R16_UINT 0x39 and R16G16_UINT 0x3a,
 * i.e. 16 bits per channel), so a GR88 plane can only be an AHB through a format the platform's gralloc still knows
 * under another name - Qualcomm's HAL_PIXEL_FORMAT_RG_88, 0x10e in its own headers, which its display code maps to
 * ADRENO_PIXELFORMAT_R8G8_UNORM.  Both are tried below rather than assumed. */
enum
{
   AHB_FORMAT_RGBA_8888 = 1,
   AHB_FORMAT_BGRA_8888 = 5,
   AHB_FORMAT_YCBCR_420_888 = 0x23,
   AHB_FORMAT_R8_UNORM = 0x38,
   AHB_FORMAT_R16_UINT = 0x39,
   AHB_FORMAT_R16G16_UINT = 0x3a,
   AHB_FORMAT_RG_88_VENDOR = 0x10e, /* Qualcomm HAL_PIXEL_FORMAT_RG_88, not in the public AHB enum */
   AHB_USAGE_CPU_READ_OFTEN = 0x03,
   AHB_USAGE_CPU_WRITE_OFTEN = 0x03 << 4,
   AHB_USAGE_GPU_SAMPLED_IMAGE = 1u << 8,
   AHB_USAGE_GPU_FRAMEBUFFER = 1u << 9,
};

struct ahb_api
{
   int (*allocate)(const ahb_desc *, AHardwareBuffer **);
   void (*release)(AHardwareBuffer *);
   void (*describe)(const AHardwareBuffer *, ahb_desc *);
   int (*lock)(AHardwareBuffer *, uint64_t, int32_t, const ahb_rect *, void **);
   int (*unlock)(AHardwareBuffer *, int32_t *);
   int (*lock_planes)(AHardwareBuffer *, uint64_t, int32_t, const ahb_rect *, ahb_planes *);
   const ahb_native_handle *(*native_handle)(const AHardwareBuffer *);
   uint64_t (*get_id)(const AHardwareBuffer *);
};

static struct ahb_api ahb;
static char ahb_status[256] = "not loaded";

static void say(const char *fmt, ...);

static int load_ahb_api(void)
{
   /* libhybris' own constructor calls exit() when it finds neither a linker nor the Android tree, so the
    * preconditions are checked here and the step is printed: a silent death then has a name. */
   if (access("/system/lib64/libnativewindow.so", R_OK) != 0)
   {
      snprintf(ahb_status, sizeof(ahb_status),
               "/system/lib64/libnativewindow.so is absent: this shell has no Android mounts");
      return 0;
   }
   say("hybris      : dlopen(libhybris-common.so.1) and libnativewindow.so ...");
   void *bridge = dlopen("libhybris-common.so.1", RTLD_NOW | RTLD_LOCAL);
   if (!bridge)
   {
      snprintf(ahb_status, sizeof(ahb_status), "dlopen(libhybris-common.so.1): %s", dlerror());
      return 0;
   }
   void *(*open_android)(const char *, int) = (void *(*)(const char *, int))dlsym(bridge, "hybris_dlopen");
   void *(*symbol)(void *, const char *) = (void *(*)(void *, const char *))dlsym(bridge, "hybris_dlsym");
   if (!open_android || !symbol)
   {
      snprintf(ahb_status, sizeof(ahb_status), "libhybris-common has no hybris_dlopen/hybris_dlsym");
      return 0;
   }
   void *lib = open_android("/system/lib64/libnativewindow.so", RTLD_NOW);
   if (!lib)
   {
      snprintf(ahb_status, sizeof(ahb_status),
               "hybris_dlopen(/system/lib64/libnativewindow.so) failed (XDESX_GPU_DIR=%s ANDROID_ROOT=%s)",
               getenv("XDESX_GPU_DIR") ? getenv("XDESX_GPU_DIR") : "-",
               getenv("ANDROID_ROOT") ? getenv("ANDROID_ROOT") : "-");
      return 0;
   }
   ahb.allocate = (int (*)(const ahb_desc *, AHardwareBuffer **))symbol(lib, "AHardwareBuffer_allocate");
   ahb.release = (void (*)(AHardwareBuffer *))symbol(lib, "AHardwareBuffer_release");
   ahb.describe = (void (*)(const AHardwareBuffer *, ahb_desc *))symbol(lib, "AHardwareBuffer_describe");
   ahb.lock = (int (*)(AHardwareBuffer *, uint64_t, int32_t, const ahb_rect *, void **))symbol(lib, "AHardwareBuffer_lock");
   ahb.unlock = (int (*)(AHardwareBuffer *, int32_t *))symbol(lib, "AHardwareBuffer_unlock");
   ahb.lock_planes =
      (int (*)(AHardwareBuffer *, uint64_t, int32_t, const ahb_rect *, ahb_planes *))symbol(lib, "AHardwareBuffer_lockPlanes");
   ahb.native_handle =
      (const ahb_native_handle *(*)(const AHardwareBuffer *))symbol(lib, "AHardwareBuffer_getNativeHandle");
   ahb.get_id = (uint64_t(*)(const AHardwareBuffer *))symbol(lib, "AHardwareBuffer_getId");
   if (!ahb.allocate || !ahb.release || !ahb.describe || !ahb.lock || !ahb.unlock || !ahb.native_handle)
   {
      snprintf(ahb_status, sizeof(ahb_status), "libnativewindow lacks AHardwareBuffer_allocate/describe/lock");
      return 0;
   }
   snprintf(ahb_status, sizeof(ahb_status), "ok (lockPlanes=%s getId=%s)", ahb.lock_planes ? "yes" : "no",
            ahb.get_id ? "yes" : "no");
   return 1;
}

/* ------------------------------------------------------------------------------------------------------------------
 * Reporting
 * ---------------------------------------------------------------------------------------------------------------- */

static int failures;
/* Did sampling an ordinary linear image (the control in case B) work? -1 unknown, 0 no, 1 yes. */
static int control_ok = -1;

static const char *vk_name(VkResult result)
{
   switch (result)
   {
   case VK_SUCCESS: return "VK_SUCCESS";
   case VK_NOT_READY: return "VK_NOT_READY";
   case VK_TIMEOUT: return "VK_TIMEOUT";
   case VK_INCOMPLETE: return "VK_INCOMPLETE";
   case VK_ERROR_OUT_OF_HOST_MEMORY: return "VK_ERROR_OUT_OF_HOST_MEMORY";
   case VK_ERROR_OUT_OF_DEVICE_MEMORY: return "VK_ERROR_OUT_OF_DEVICE_MEMORY";
   case VK_ERROR_INITIALIZATION_FAILED: return "VK_ERROR_INITIALIZATION_FAILED";
   case VK_ERROR_DEVICE_LOST: return "VK_ERROR_DEVICE_LOST";
   case VK_ERROR_MEMORY_MAP_FAILED: return "VK_ERROR_MEMORY_MAP_FAILED";
   case VK_ERROR_LAYER_NOT_PRESENT: return "VK_ERROR_LAYER_NOT_PRESENT";
   case VK_ERROR_EXTENSION_NOT_PRESENT: return "VK_ERROR_EXTENSION_NOT_PRESENT";
   case VK_ERROR_FEATURE_NOT_PRESENT: return "VK_ERROR_FEATURE_NOT_PRESENT";
   case VK_ERROR_INCOMPATIBLE_DRIVER: return "VK_ERROR_INCOMPATIBLE_DRIVER";
   case VK_ERROR_TOO_MANY_OBJECTS: return "VK_ERROR_TOO_MANY_OBJECTS";
   case VK_ERROR_FORMAT_NOT_SUPPORTED: return "VK_ERROR_FORMAT_NOT_SUPPORTED";
   case VK_ERROR_FRAGMENTED_POOL: return "VK_ERROR_FRAGMENTED_POOL";
   case VK_ERROR_INVALID_EXTERNAL_HANDLE: return "VK_ERROR_INVALID_EXTERNAL_HANDLE";
   case VK_ERROR_UNKNOWN: return "VK_ERROR_UNKNOWN";
   default: return "VkResult";
   }
}

static const char *format_name(VkFormat format)
{
   switch (format)
   {
   case VK_FORMAT_UNDEFINED: return "UNDEFINED";
   case VK_FORMAT_R8G8B8A8_UNORM: return "R8G8B8A8_UNORM";
   case VK_FORMAT_B8G8R8A8_UNORM: return "B8G8R8A8_UNORM";
   case VK_FORMAT_A8B8G8R8_UNORM_PACK32: return "A8B8G8R8_UNORM_PACK32";
   case VK_FORMAT_R8_UNORM: return "R8_UNORM";
   case VK_FORMAT_R8G8_UNORM: return "R8G8_UNORM";
   case VK_FORMAT_R8_UINT: return "R8_UINT";
   case VK_FORMAT_R16_UINT: return "R16_UINT";
   case VK_FORMAT_R16G16_UINT: return "R16G16_UINT";
   case VK_FORMAT_G8_B8R8_2PLANE_420_UNORM: return "G8_B8R8_2PLANE_420_UNORM";
   default: return "other";
   }
}

static const char *tiling_name(VkImageTiling tiling)
{
   return tiling == VK_IMAGE_TILING_LINEAR ? "LINEAR" : "OPTIMAL";
}

static void say(const char *fmt, ...)
{
   va_list args;
   va_start(args, fmt);
   vprintf(fmt, args);
   va_end(args);
   putchar('\n');
   fflush(stdout);
}

struct verdict
{
   const char *name;
   const char *state; /* PASS / FAIL / SKIP */
   char detail[200];
};

static struct verdict verdicts[16];
static int verdict_count;

static void record(const char *name, const char *state, const char *fmt, ...)
{
   if (verdict_count >= (int)(sizeof(verdicts) / sizeof(verdicts[0])))
      return;
   struct verdict *v = &verdicts[verdict_count++];
   v->name = name;
   v->state = state;
   va_list args;
   va_start(args, fmt);
   vsnprintf(v->detail, sizeof(v->detail), fmt, args);
   va_end(args);
   if (!strcmp(state, "FAIL"))
      ++failures;
   say("  %-4s %s", state, v->detail);
}

static const struct verdict *find_verdict(const char *name)
{
   for (int i = 0; i < verdict_count; ++i)
      if (!strcmp(verdicts[i].name, name))
         return &verdicts[i];
   return NULL;
}

/* ------------------------------------------------------------------------------------------------------------------
 * Vulkan plumbing
 * ---------------------------------------------------------------------------------------------------------------- */

struct gpu
{
   VkInstance instance;
   VkPhysicalDevice physical;
   VkPhysicalDeviceProperties props;
   VkPhysicalDeviceDriverProperties driver;
   VkPhysicalDeviceVulkan11Features features11;
   VkDevice device;
   uint32_t family;
   VkQueue queue;
   VkCommandPool pool;
   PFN_vkGetAndroidHardwareBufferPropertiesANDROID ahb_properties;
   PFN_vkGetMemoryFdKHR get_fd;
};

static int find_memory_type(const struct gpu *g, uint32_t bits, VkMemoryPropertyFlags want, VkMemoryPropertyFlags avoid)
{
   VkPhysicalDeviceMemoryProperties memory;
   vkGetPhysicalDeviceMemoryProperties(g->physical, &memory);
   for (uint32_t i = 0; i < memory.memoryTypeCount; ++i)
      if ((bits & (1u << i)) && (memory.memoryTypes[i].propertyFlags & want) == want &&
          !(memory.memoryTypes[i].propertyFlags & avoid))
         return (int)i;
   return -1;
}

static VkResult make_device(struct gpu *g, VkDevice *device, uint32_t *family, VkQueue *queue, VkCommandPool *pool,
                            PFN_vkGetAndroidHardwareBufferPropertiesANDROID *ahb_properties, PFN_vkGetMemoryFdKHR *get_fd,
                            const char **stage, int *has_ahb_out)
{
   uint32_t count = 0;
   VkResult result = vkEnumerateDeviceExtensionProperties(g->physical, NULL, &count, NULL);
   if (result != VK_SUCCESS && result != VK_INCOMPLETE)
      return result;
   VkExtensionProperties *available = calloc(count ? count : 1, sizeof(*available));
   if (count)
   {
      result = vkEnumerateDeviceExtensionProperties(g->physical, NULL, &count, available);
      if (result != VK_SUCCESS && result != VK_INCOMPLETE)
      {
         free(available);
         return result;
      }
   }
   int has_ahb = 0, has_fd = 0;
   for (uint32_t i = 0; i < count; ++i)
   {
      if (!strcmp(available[i].extensionName, VK_ANDROID_EXTERNAL_MEMORY_ANDROID_HARDWARE_BUFFER_EXTENSION_NAME))
         has_ahb = 1;
      if (!strcmp(available[i].extensionName, VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME))
         has_fd = 1;
   }
   free(available);
   const char *wanted[2];
   uint32_t wanted_count = 0;
   if (has_ahb)
      wanted[wanted_count++] = VK_ANDROID_EXTERNAL_MEMORY_ANDROID_HARDWARE_BUFFER_EXTENSION_NAME;
   if (has_fd)
      wanted[wanted_count++] = VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME;
   *has_ahb_out = has_ahb;

   g->features11.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES;
   g->features11.pNext = NULL;
   VkPhysicalDeviceFeatures2 query = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
   query.pNext = &g->features11;
   vkGetPhysicalDeviceFeatures2(g->physical, &query);
   /* Everything the device offers (this is a probe); samplerYcbcrConversion is required for NV12. */
   VkPhysicalDeviceVulkan11Features enable11 = g->features11;
   VkPhysicalDeviceFeatures2 enable = query;
   enable.pNext = &enable11;

   uint32_t families = 0;
   vkGetPhysicalDeviceQueueFamilyProperties(g->physical, &families, NULL);
   VkQueueFamilyProperties *properties = calloc(families ? families : 1, sizeof(*properties));
   vkGetPhysicalDeviceQueueFamilyProperties(g->physical, &families, properties);
   uint32_t chosen = UINT32_MAX;
   for (uint32_t i = 0; i < families; ++i)
      if (properties[i].queueFlags & VK_QUEUE_COMPUTE_BIT)
      {
         chosen = i;
         break;
      }
   free(properties);
   if (chosen == UINT32_MAX)
      return VK_ERROR_FEATURE_NOT_PRESENT;

   float priority = 1.0f;
   VkDeviceQueueCreateInfo queue_info = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
   queue_info.queueFamilyIndex = chosen;
   queue_info.queueCount = 1;
   queue_info.pQueuePriorities = &priority;

   VkDeviceCreateInfo ci = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
   ci.pNext = &enable;
   ci.queueCreateInfoCount = 1;
   ci.pQueueCreateInfos = &queue_info;
   ci.enabledExtensionCount = wanted_count;
   ci.ppEnabledExtensionNames = wanted;
   *stage = "vkCreateDevice";
   result = vkCreateDevice(g->physical, &ci, NULL, device);
   if (result != VK_SUCCESS)
      return result;
   *family = chosen;
   vkGetDeviceQueue(*device, chosen, 0, queue);
   VkCommandPoolCreateInfo pool_info = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
   pool_info.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
   pool_info.queueFamilyIndex = chosen;
   *stage = "vkCreateCommandPool";
   result = vkCreateCommandPool(*device, &pool_info, NULL, pool);
   if (result != VK_SUCCESS)
      return result;
   *ahb_properties =
      (PFN_vkGetAndroidHardwareBufferPropertiesANDROID)vkGetDeviceProcAddr(*device, "vkGetAndroidHardwareBufferPropertiesANDROID");
   *get_fd = (PFN_vkGetMemoryFdKHR)vkGetDeviceProcAddr(*device, "vkGetMemoryFdKHR");
   return VK_SUCCESS;
}

/* Sample `image` 1:1 into `result_pixels` (width * height * 4 floats). Layout stays GENERAL everywhere: the
 * memory was written by someone else and a transition must not be allowed to throw it away. */
static VkResult sample_image(struct gpu *g, VkDevice device, VkCommandPool pool, VkQueue queue, VkImage image,
                             VkFormat view_format, VkSamplerYcbcrConversion conversion, uint32_t width, uint32_t height,
                             float *result_pixels, const char **stage)
{
   VkResult result;
   VkImageView view = VK_NULL_HANDLE;
   VkSampler sampler = VK_NULL_HANDLE;
   VkDescriptorSetLayout layout = VK_NULL_HANDLE;
   VkPipelineLayout pipeline_layout = VK_NULL_HANDLE;
   VkShaderModule module = VK_NULL_HANDLE;
   VkPipeline pipeline = VK_NULL_HANDLE;
   VkBuffer buffer = VK_NULL_HANDLE;
   VkDeviceMemory memory = VK_NULL_HANDLE;
   VkDescriptorPool descriptor_pool = VK_NULL_HANDLE;
   VkFence fence = VK_NULL_HANDLE;
   void *mapped = NULL;

   VkSamplerYcbcrConversionInfo view_conversion = {VK_STRUCTURE_TYPE_SAMPLER_YCBCR_CONVERSION_INFO};
   view_conversion.conversion = conversion;
   VkImageViewCreateInfo view_info = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
   view_info.pNext = conversion ? &view_conversion : NULL;
   view_info.image = image;
   view_info.viewType = VK_IMAGE_VIEW_TYPE_2D;
   view_info.format = view_format;
   view_info.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
   view_info.subresourceRange.levelCount = 1;
   view_info.subresourceRange.layerCount = 1;
   *stage = "vkCreateImageView";
   if ((result = vkCreateImageView(device, &view_info, NULL, &view)) != VK_SUCCESS)
      return result;

   VkSamplerYcbcrConversionInfo sampler_conversion = {VK_STRUCTURE_TYPE_SAMPLER_YCBCR_CONVERSION_INFO};
   sampler_conversion.conversion = conversion;
   VkSamplerCreateInfo sampler_info = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
   sampler_info.pNext = conversion ? &sampler_conversion : NULL;
   sampler_info.magFilter = VK_FILTER_NEAREST;
   sampler_info.minFilter = VK_FILTER_NEAREST;
   sampler_info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
   sampler_info.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
   sampler_info.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
   sampler_info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
   sampler_info.maxLod = 0.0f;
   *stage = "vkCreateSampler";
   if ((result = vkCreateSampler(device, &sampler_info, NULL, &sampler)) != VK_SUCCESS)
      return result;

   VkDescriptorSetLayoutBinding bindings[2];
   memset(bindings, 0, sizeof(bindings));
   bindings[0].binding = 0;
   bindings[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
   bindings[0].descriptorCount = 1;
   bindings[0].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
   /* A Y'CBCR conversion is fixed at pipeline creation time: the spec says so for a sampler carrying
    * VkSamplerYcbcrConversionInfo, and the only way to fix it is an immutable sampler here.  With a mutable binding the
    * driver may sample the plane data as it is, which is what the first correct run over SSH looked like: the texel
    * came back (V, Y, U) - the three plane bytes in order - instead of a converted colour. */
   if (conversion)
      bindings[0].pImmutableSamplers = &sampler;
   bindings[1].binding = 1;
   bindings[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
   bindings[1].descriptorCount = 1;
   bindings[1].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
   VkDescriptorSetLayoutCreateInfo layout_info = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
   layout_info.bindingCount = 2;
   layout_info.pBindings = bindings;
   *stage = "vkCreateDescriptorSetLayout";
   if ((result = vkCreateDescriptorSetLayout(device, &layout_info, NULL, &layout)) != VK_SUCCESS)
      return result;

   VkPushConstantRange push = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 2 * sizeof(uint32_t)};
   VkPipelineLayoutCreateInfo pipeline_layout_info = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
   pipeline_layout_info.setLayoutCount = 1;
   pipeline_layout_info.pSetLayouts = &layout;
   pipeline_layout_info.pushConstantRangeCount = 1;
   pipeline_layout_info.pPushConstantRanges = &push;
   *stage = "vkCreatePipelineLayout";
   if ((result = vkCreatePipelineLayout(device, &pipeline_layout_info, NULL, &pipeline_layout)) != VK_SUCCESS)
      return result;

   VkShaderModuleCreateInfo module_info = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
   module_info.codeSize = sizeof(ahb_probe_shader);
   module_info.pCode = ahb_probe_shader;
   *stage = "vkCreateShaderModule";
   if ((result = vkCreateShaderModule(device, &module_info, NULL, &module)) != VK_SUCCESS)
      return result;

   VkComputePipelineCreateInfo pipeline_info = {VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
   pipeline_info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
   pipeline_info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
   pipeline_info.stage.module = module;
   pipeline_info.stage.pName = "main";
   pipeline_info.layout = pipeline_layout;
   *stage = "vkCreateComputePipelines";
   if ((result = vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &pipeline_info, NULL, &pipeline)) != VK_SUCCESS)
      return result;

   VkDeviceSize buffer_size = (VkDeviceSize)width * height * 4 * sizeof(float);
   VkBufferCreateInfo buffer_info = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
   buffer_info.size = buffer_size;
   buffer_info.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
   *stage = "vkCreateBuffer";
   if ((result = vkCreateBuffer(device, &buffer_info, NULL, &buffer)) != VK_SUCCESS)
      return result;
   VkMemoryRequirements requirements;
   vkGetBufferMemoryRequirements(device, buffer, &requirements);
   int type = find_memory_type(g, requirements.memoryTypeBits,
                               VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, 0);
   if (type < 0)
   {
      *stage = "no host-visible coherent memory type for the result buffer";
      return VK_ERROR_FEATURE_NOT_PRESENT;
   }
   VkMemoryAllocateInfo allocate_info = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
   allocate_info.allocationSize = requirements.size;
   allocate_info.memoryTypeIndex = (uint32_t)type;
   *stage = "vkAllocateMemory(result)";
   if ((result = vkAllocateMemory(device, &allocate_info, NULL, &memory)) != VK_SUCCESS)
      return result;
   *stage = "vkBindBufferMemory";
   if ((result = vkBindBufferMemory(device, buffer, memory, 0)) != VK_SUCCESS)
      return result;
   *stage = "vkMapMemory(result)";
   if ((result = vkMapMemory(device, memory, 0, VK_WHOLE_SIZE, 0, &mapped)) != VK_SUCCESS)
      return result;

   VkDescriptorPoolSize sizes[2] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1},
                                    {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1}};
   VkDescriptorPoolCreateInfo pool_info = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
   pool_info.maxSets = 1;
   pool_info.poolSizeCount = 2;
   pool_info.pPoolSizes = sizes;
   *stage = "vkCreateDescriptorPool";
   if ((result = vkCreateDescriptorPool(device, &pool_info, NULL, &descriptor_pool)) != VK_SUCCESS)
      return result;
   VkDescriptorSetAllocateInfo set_info = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
   set_info.descriptorPool = descriptor_pool;
   set_info.descriptorSetCount = 1;
   set_info.pSetLayouts = &layout;
   VkDescriptorSet set = VK_NULL_HANDLE;
   *stage = "vkAllocateDescriptorSets";
   if ((result = vkAllocateDescriptorSets(device, &set_info, &set)) != VK_SUCCESS)
      return result;
   VkDescriptorImageInfo image_info = {conversion ? VK_NULL_HANDLE : sampler, view, VK_IMAGE_LAYOUT_GENERAL};
   VkDescriptorBufferInfo descriptor_buffer = {buffer, 0, VK_WHOLE_SIZE};
   VkWriteDescriptorSet writes[2];
   memset(writes, 0, sizeof(writes));
   writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
   writes[0].dstSet = set;
   writes[0].dstBinding = 0;
   writes[0].descriptorCount = 1;
   writes[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
   writes[0].pImageInfo = &image_info;
   writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
   writes[1].dstSet = set;
   writes[1].dstBinding = 1;
   writes[1].descriptorCount = 1;
   writes[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
   writes[1].pBufferInfo = &descriptor_buffer;
   vkUpdateDescriptorSets(device, 2, writes, 0, NULL);

   VkCommandBufferAllocateInfo command_info = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
   command_info.commandPool = pool;
   command_info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
   command_info.commandBufferCount = 1;
   VkCommandBuffer command = VK_NULL_HANDLE;
   *stage = "vkAllocateCommandBuffers";
   if ((result = vkAllocateCommandBuffers(device, &command_info, &command)) != VK_SUCCESS)
      return result;
   VkCommandBufferBeginInfo begin_info = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
   begin_info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
   *stage = "vkBeginCommandBuffer";
   if ((result = vkBeginCommandBuffer(command, &begin_info)) != VK_SUCCESS)
      return result;
   VkImageMemoryBarrier barrier = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
   barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
   barrier.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
   barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
   barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
   barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
   barrier.image = image;
   barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
   barrier.subresourceRange.levelCount = 1;
   barrier.subresourceRange.layerCount = 1;
   vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, NULL, 0,
                        NULL, 1, &barrier);
   vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
   vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_layout, 0, 1, &set, 0, NULL);
   uint32_t push_values[2] = {width, height};
   vkCmdPushConstants(command, pipeline_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push_values), push_values);
   vkCmdDispatch(command, (width + 7) / 8, (height + 7) / 8, 1);
   VkMemoryBarrier host_barrier = {VK_STRUCTURE_TYPE_MEMORY_BARRIER};
   host_barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
   host_barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
   vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host_barrier,
                        0, NULL, 0, NULL);
   *stage = "vkEndCommandBuffer";
   if ((result = vkEndCommandBuffer(command)) != VK_SUCCESS)
      return result;
   VkFenceCreateInfo fence_info = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
   *stage = "vkCreateFence";
   if ((result = vkCreateFence(device, &fence_info, NULL, &fence)) != VK_SUCCESS)
      return result;
   VkSubmitInfo submit = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
   submit.commandBufferCount = 1;
   submit.pCommandBuffers = &command;
   *stage = "vkQueueSubmit";
   if ((result = vkQueueSubmit(queue, 1, &submit, fence)) != VK_SUCCESS)
      return result;
   *stage = "vkWaitForFences";
   result = vkWaitForFences(device, 1, &fence, VK_TRUE, 5000000000ull);
   if (result == VK_SUCCESS)
   {
      *stage = "vkInvalidateMappedMemoryRanges";
      VkMappedMemoryRange range = {VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE, NULL, memory, 0, VK_WHOLE_SIZE};
      result = vkInvalidateMappedMemoryRanges(device, 1, &range);
   }
   if (result == VK_SUCCESS)
      memcpy(result_pixels, mapped, (size_t)buffer_size);

   vkDestroyFence(device, fence, NULL);
   vkDestroyBuffer(device, buffer, NULL);
   vkFreeMemory(device, memory, NULL);
   vkDestroyDescriptorPool(device, descriptor_pool, NULL);
   vkDestroyPipeline(device, pipeline, NULL);
   vkDestroyPipelineLayout(device, pipeline_layout, NULL);
   vkDestroyShaderModule(device, module, NULL);
   vkDestroyDescriptorSetLayout(device, layout, NULL);
   vkDestroySampler(device, sampler, NULL);
   vkDestroyImageView(device, view, NULL);
   if (command)
      vkFreeCommandBuffers(device, pool, 1, &command);
   return result;
}

/* ------------------------------------------------------------------------------------------------------------------
 * Pixel patterns and comparison
 * ---------------------------------------------------------------------------------------------------------------- */

static uint8_t pat_r(uint32_t x, uint32_t y) { return (uint8_t)(0x11 + ((x * 7 + y * 13) % 0xC0)); }
static uint8_t pat_g(uint32_t x, uint32_t y) { return (uint8_t)(0x22 + ((x * 5 + y * 3) % 0xB0)); }
static uint8_t pat_b(uint32_t x, uint32_t y) { return (uint8_t)(0x33 + ((x * 11 + y * 17) % 0xA0)); }

/* Write the RGBA pattern into a CPU mapping. `bgra` swaps R and B in memory (HAL_PIXEL_FORMAT_BGRA_8888). */
static void fill_rgba8(uint8_t *base, size_t row_bytes, uint32_t width, uint32_t height, int bgra)
{
   for (uint32_t y = 0; y < height; ++y)
   {
      uint8_t *row = base + y * row_bytes;
      for (uint32_t x = 0; x < width; ++x)
      {
         uint8_t *p = row + (size_t)x * 4;
         uint8_t r = pat_r(x, y), g = pat_g(x, y), b = pat_b(x, y);
         p[0] = bgra ? b : r;
         p[1] = g;
         p[2] = bgra ? r : b;
         p[3] = 0xff;
      }
   }
}

/* Compare sampled pixels with the pattern, channel by channel, with a tolerance for the unorm round trip. */
static int compare_rgba(const float *got, uint32_t width, uint32_t height, int tolerance, int report_first)
{
   int matched = 0, reported = 0;
   for (uint32_t y = 0; y < height; ++y)
      for (uint32_t x = 0; x < width; ++x)
      {
         const float *p = got + ((size_t)y * width + x) * 4;
         int value[4] = {(int)(p[0] * 255.0f + 0.5f), (int)(p[1] * 255.0f + 0.5f), (int)(p[2] * 255.0f + 0.5f),
                         (int)(p[3] * 255.0f + 0.5f)};
         int expect[4] = {pat_r(x, y), pat_g(x, y), pat_b(x, y), 255};
         int ok = 1;
         for (int channel = 0; channel < 4; ++channel)
            if (abs(value[channel] - expect[channel]) > tolerance)
               ok = 0;
         if (ok)
            ++matched;
         else if (reported < report_first)
         {
            say("       tear at (%u,%u): sampled r=%d g=%d b=%d a=%d, written r=%d g=%d b=%d a=%d", x, y, value[0],
                value[1], value[2], value[3], expect[0], expect[1], expect[2], expect[3]);
            ++reported;
         }
      }
   return matched;
}

/* ------------------------------------------------------------------------------------------------------------------
 * AHB case
 * ---------------------------------------------------------------------------------------------------------------- */

struct ahb_buffer
{
   AHardwareBuffer *handle;
   ahb_desc desc;
   int fd;
   void *mapping;
   size_t mapping_size;
};

static int describe_and_map(struct ahb_buffer *b)
{
   ahb.describe(b->handle, &b->desc);
   size_t row_bytes = (size_t)b->desc.stride * 4;
   say("     describe  : w=%u h=%u layers=%u format=0x%x usage=0x%llx stride=%u px (%zu bytes/row) id=%llu", b->desc.width,
       b->desc.height, b->desc.layers, b->desc.format, (unsigned long long)b->desc.usage, b->desc.stride, row_bytes,
       (unsigned long long)(ahb.get_id ? ahb.get_id(b->handle) : 0));
   const ahb_native_handle *handle = ahb.native_handle(b->handle);
   if (!handle)
   {
      say("     native    : AHardwareBuffer_getNativeHandle returned NULL");
      return 0;
   }
   say("     native    : version=%d numFds=%d numInts=%d", handle->version, handle->num_fds, handle->num_ints);
   for (int i = 0; i < handle->num_fds; ++i)
   {
      struct stat st;
      if (fstat(handle->data[i], &st))
      {
         say("     fd[%d]     : fstat failed: %s", i, strerror(errno));
         continue;
      }
      say("     fd[%d]     : %d dev=%u:%u ino=%llu size=%lld", i, handle->data[i], (unsigned)major(st.st_dev),
          (unsigned)minor(st.st_dev), (unsigned long long)st.st_ino, (long long)st.st_size);
      if (i == 0)
      {
         b->fd = handle->data[i];
         b->mapping_size = st.st_size > 0 ? (size_t)st.st_size : 0;
      }
   }
   if (b->fd < 0)
      return 0;
   if (!b->mapping_size)
      b->mapping_size = (size_t)b->desc.stride * 4 * b->desc.height;
   b->mapping = mmap(NULL, b->mapping_size, PROT_READ | PROT_WRITE, MAP_SHARED, b->fd, 0);
   if (b->mapping == MAP_FAILED)
   {
      b->mapping = NULL;
      say("     mmap      : FAILED (%s) - the X server's todGlamorPixmapFromFds would refuse this fd", strerror(errno));
      return 1;
   }
   say("     mmap      : ok, %zu bytes at %p (this is the mapping the X server makes)", b->mapping_size, b->mapping);
   return 1;
}

/* Try to create+bind the imported image with one tiling; returns the VkResult of the first failing call. */
static VkResult import_ahb(struct gpu *g, AHardwareBuffer *handle, VkFormat format, uint64_t external_format,
                           uint32_t width, uint32_t height, VkImageTiling tiling, VkImageUsageFlags usage,
                           VkDeviceMemory *memory, VkImage *image, VkAndroidHardwareBufferPropertiesANDROID *props,
                           VkAndroidHardwareBufferFormatPropertiesANDROID *format_props, const char **stage,
                           VkResult *props_result)
{
   *image = VK_NULL_HANDLE;
   *memory = VK_NULL_HANDLE;
   memset(props, 0, sizeof(*props));
   memset(format_props, 0, sizeof(*format_props));
   format_props->sType = VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_FORMAT_PROPERTIES_ANDROID;
   props->sType = VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_PROPERTIES_ANDROID;
   props->pNext = format_props;
   *stage = "vkGetAndroidHardwareBufferPropertiesANDROID";
   *props_result = g->ahb_properties ? g->ahb_properties(g->device, handle, props) : VK_ERROR_EXTENSION_NOT_PRESENT;
   if (*props_result != VK_SUCCESS)
      return *props_result;

   VkExternalMemoryImageCreateInfo external = {VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO};
   external.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID;
   VkExternalFormatANDROID external_format_info = {VK_STRUCTURE_TYPE_EXTERNAL_FORMAT_ANDROID};
   external_format_info.externalFormat = external_format;
   if (external_format)
   {
      external.pNext = &external_format_info;
      format = VK_FORMAT_UNDEFINED;
   }
   VkImageCreateInfo image_info = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
   image_info.pNext = &external;
   image_info.imageType = VK_IMAGE_TYPE_2D;
   image_info.format = format;
   image_info.extent.width = width;
   image_info.extent.height = height;
   image_info.extent.depth = 1;
   image_info.mipLevels = 1;
   image_info.arrayLayers = 1;
   image_info.samples = VK_SAMPLE_COUNT_1_BIT;
   image_info.tiling = tiling;
   image_info.usage = usage;
   image_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
   image_info.initialLayout = VK_IMAGE_LAYOUT_GENERAL;
   *stage = "vkCreateImage(AHB)";
   VkResult result = vkCreateImage(g->device, &image_info, NULL, image);
   if (result != VK_SUCCESS)
      return result;

   VkImportAndroidHardwareBufferInfoANDROID import = {VK_STRUCTURE_TYPE_IMPORT_ANDROID_HARDWARE_BUFFER_INFO_ANDROID};
   import.buffer = handle;
   VkMemoryDedicatedAllocateInfo dedicated = {VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
   dedicated.image = *image;
   dedicated.pNext = &import;
   VkMemoryAllocateInfo allocate_info = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
   allocate_info.pNext = &dedicated;
   allocate_info.allocationSize = props->allocationSize;
   allocate_info.memoryTypeIndex = props->memoryTypeBits ? (uint32_t)__builtin_ctz(props->memoryTypeBits) : 0;
   *stage = "vkAllocateMemory(AHB import)";
   result = vkAllocateMemory(g->device, &allocate_info, NULL, memory);
   if (result != VK_SUCCESS)
      return result;
   *stage = "vkBindImageMemory(AHB)";
   result = vkBindImageMemory(g->device, *image, *memory, 0);
   return result;
}

static void case_ahb(struct gpu *g, const char *name, uint32_t hal_format, const char *hal_name, VkFormat wanted_format,
                     uint32_t width, uint32_t height)
{
   say("\n[%s] AHB %s %ux%u, usage CPU_R|CPU_W|GPU_SAMPLED, written on the CPU", name, hal_name, width, height);
   if (!ahb.allocate)
   {
      record(name, "FAIL", "%s does not load (%s)", name, ahb_status);
      return;
   }
   struct ahb_buffer b;
   memset(&b, 0, sizeof(b));
   b.fd = -1;
   ahb_desc desc;
   memset(&desc, 0, sizeof(desc));
   desc.width = width;
   desc.height = height;
   desc.layers = 1;
   desc.format = hal_format;
   desc.usage = AHB_USAGE_CPU_READ_OFTEN | AHB_USAGE_CPU_WRITE_OFTEN | AHB_USAGE_GPU_SAMPLED_IMAGE;
   int allocated = ahb.allocate(&desc, &b.handle);
   if (allocated != 0 || !b.handle)
   {
      record(name, "FAIL", "AHardwareBuffer_allocate returned %d - gralloc refuses this format/usage", allocated);
      return;
   }
   if (!describe_and_map(&b))
   {
      record(name, "FAIL", "the allocation has no usable mapping");
      ahb.release(b.handle);
      return;
   }

   /* Write the pattern the way the bridge would: through AHardwareBuffer_lock (gralloc does the cache work). */
   void *locked = NULL;
   int lock_result = ahb.lock(b.handle, AHB_USAGE_CPU_WRITE_OFTEN, -1, NULL, &locked);
   if (lock_result != 0 || !locked)
   {
      record(name, "FAIL", "AHardwareBuffer_lock returned %d", lock_result);
      ahb.release(b.handle);
      return;
   }
   fill_rgba8(locked, (size_t)b.desc.stride * 4, width, height, hal_format == AHB_FORMAT_BGRA_8888);
   ahb.unlock(b.handle, NULL);
   say("     lock      : ok, stride %u px via lock (write done through it)", b.desc.stride);
   if (b.mapping)
   {
      size_t row_bytes = (size_t)b.desc.stride * 4;
      int bgra = hal_format == AHB_FORMAT_BGRA_8888;
      uint32_t cx = width / 2, cy = height / 2;
      const uint8_t *centre = (const uint8_t *)b.mapping + (size_t)cy * row_bytes + (size_t)cx * 4;
      int match = centre[0] == (bgra ? pat_b(cx, cy) : pat_r(cx, cy)) && centre[1] == pat_g(cx, cy) &&
                  centre[2] == (bgra ? pat_r(cx, cy) : pat_b(cx, cy));
      say("     mmap      : centre texel through the fd is %02x %02x %02x, which %s the lock write", centre[0],
          centre[1], centre[2], match ? "matches" : "DIFFERS FROM");
   }

   /* Import. The driver names the VkFormat it wants for this AHB; report both. */
   const char *stage = "?";
   VkAndroidHardwareBufferPropertiesANDROID props;
   VkAndroidHardwareBufferFormatPropertiesANDROID format_props;
   VkImageTiling order[2] = {VK_IMAGE_TILING_LINEAR, VK_IMAGE_TILING_OPTIMAL};
   VkImage image = VK_NULL_HANDLE;
   VkDeviceMemory memory = VK_NULL_HANDLE;
   VkResult result = VK_ERROR_UNKNOWN;
   VkResult props_result = VK_ERROR_UNKNOWN;
   VkImageTiling used_tiling = VK_IMAGE_TILING_LINEAR;
   VkFormat view_format = wanted_format;
   for (int attempt = 0; attempt < 2; ++attempt)
   {
      used_tiling = order[attempt];
      result = import_ahb(g, b.handle, wanted_format, 0, width, height, used_tiling, VK_IMAGE_USAGE_SAMPLED_BIT, &memory,
                          &image, &props, &format_props, &stage, &props_result);
      if (props_result == VK_SUCCESS)
      {
         /* Print the driver's view once, whatever the tiling does. */
         say("     vulkan    : allocationSize=%llu memoryTypeBits=0x%x format=%s externalFormat=0x%llx features=0x%x",
             (unsigned long long)props.allocationSize, props.memoryTypeBits, format_name(format_props.format),
             (unsigned long long)format_props.externalFormat, format_props.formatFeatures);
         if (format_props.format != VK_FORMAT_UNDEFINED)
            view_format = format_props.format;
      }
      if (result == VK_SUCCESS)
         break;
      say("     import    : %s -> %s at %s", tiling_name(used_tiling), vk_name(result), stage);
      if (result == VK_ERROR_FORMAT_NOT_SUPPORTED && used_tiling == VK_IMAGE_TILING_LINEAR)
      {
         VkFormatProperties fp;
         vkGetPhysicalDeviceFormatProperties(g->physical, wanted_format, &fp);
         say("     formats   : %s linearFeatures=0x%x optimalFeatures=0x%x", format_name(wanted_format),
             fp.linearTilingFeatures, fp.optimalTilingFeatures);
      }
      image = VK_NULL_HANDLE;
      memory = VK_NULL_HANDLE;
   }
   if (result != VK_SUCCESS)
   {
      record(name, "FAIL", "AHB will not import as a %s image (%s at %s)", tiling_name(used_tiling), vk_name(result),
             stage);
      if (b.mapping)
         munmap(b.mapping, b.mapping_size);
      ahb.release(b.handle);
      return;
   }
   say("     import    : ok as %s format=%s tiling=%s", format_name(view_format), format_name(format_props.format),
       tiling_name(used_tiling));

   float *pixels = calloc((size_t)width * height * 4, sizeof(float));
   result = sample_image(g, g->device, g->pool, g->queue, image, view_format, VK_NULL_HANDLE, width, height, pixels,
                         &stage);
   if (result != VK_SUCCESS)
   {
      record(name, "FAIL", "import ok, but sampling the AHB image failed: %s at %s", vk_name(result), stage);
      free(pixels);
      vkDestroyImage(g->device, image, NULL);
      vkFreeMemory(g->device, memory, NULL);
      if (b.mapping)
         munmap(b.mapping, b.mapping_size);
      ahb.release(b.handle);
      return;
   }
   int matched = compare_rgba(pixels, width, height, 1, 4);
   int complete = matched == (int)(width * height) && b.mapping;
   record(name, complete ? "PASS" : "FAIL", "%s AHB sampled back: %d/%u texels match%s%s", hal_name, matched,
          width * height, matched == (int)(width * height) ? "" : " (stride or channel order wrong above)",
          b.mapping ? "" : ", but its fd is not mmap-able, so the X server cannot take it from a client");

   free(pixels);
   vkDestroyImage(g->device, image, NULL);
   vkFreeMemory(g->device, memory, NULL);
   if (b.mapping)
      munmap(b.mapping, b.mapping_size);
   ahb.release(b.handle);
}

/* ------------------------------------------------------------------------------------------------------------------
 * Per-plane AHBs: the Y plane as R8 and the interleaved chroma as a two-channel 8-bit buffer
 *
 * round 23's question.  mpv exports a VA surface as DRM_PRIME_2 with SEPARATE_LAYERS and imports *each plane* as its
 * own EGLImage - NV12's planes relabelled DRM_FORMAT_R8 and DRM_FORMAT_GR88 (video/out/hwdec/dmabuf_interop_gl.c,
 * vaapi_gl_map).  On the vendor ICD a plane can only be imported if it is an AHardwareBuffer, so the design is one AHB
 * per plane.  Three things have to be true, and the probe decides the first two:
 *
 *  1. gralloc allocates an R8 AHB and a two-channel 8-bit one with CPU_WRITE|CPU_READ|GPU_SAMPLED in a layout the CPU
 *     can write (not UBWC), with a real stride, and its fd is mappable;
 *  2. vkGetAndroidHardwareBufferPropertiesANDROID names a VkFormat for each (R8_UNORM and R8G8_UNORM), the image
 *     imports LINEAR and sampling gives back the bytes that were written - in channel order, because the VA export
 *     declares GR88 and nothing in the import swizzles;
 *  3. (implementation) the bridge's decode copy is already per plane and the VA export already reports one object per
 *     distinct dma-buf, so no new copy and no export change is needed.
 *
 * The two-channel case is the one that may not exist: the public AHardwareBuffer enum has no R8G8_UNORM, so A5 tries
 * Qualcomm's own HAL_PIXEL_FORMAT_RG_88 (0x10e) and A5b the public 0x3a (R16G16_UINT - a different buffer, expected
 * to refuse R8G8_UNORM).  A6 then runs the real shape: two buffers, one surface, each plane sampled at its own size.
 * ---------------------------------------------------------------------------------------------------------------- */

/* One plane of a frame, allocated and written the way the bridge would. */
struct plane_buffer
{
   AHardwareBuffer *handle;
   ahb_desc desc;
   ahb_planes planes;
   int fd;
   int locked;
   void *mapping;
   size_t mapping_size;
   uint32_t width, height;
   unsigned channels; /* bytes per texel: 1 for R8, 2 for GR88 */
};

/* Set once a two-channel AHB format has been proven, so A6 pairs the Y plane with the one that worked. */
static uint32_t chroma_format_ok;

static uint8_t pat_plane(uint32_t x, uint32_t y) { return (uint8_t)(0x11 + ((x * 7 + y * 13) % 0xC0)); }

static void plane_release(struct plane_buffer *b)
{
   if (b->locked && b->handle)
      ahb.unlock(b->handle, NULL);
   b->locked = 0;
   if (b->mapping)
      munmap(b->mapping, b->mapping_size);
   b->mapping = NULL;
   if (b->handle)
      ahb.release(b->handle);
   b->handle = NULL;
}

/* Allocate, describe, lock, write the pattern through the lock and map the fd.  0 on success; on failure *why names
 * the step that refused. */
static int plane_prepare(struct plane_buffer *b, uint32_t hal_format, const char *hal_name, uint32_t width,
                         uint32_t height, unsigned channels, const char **why)
{
   *why = "";
   memset(b, 0, sizeof(*b));
   b->fd = -1;
   b->width = width;
   b->height = height;
   b->channels = channels;

   memset(&b->desc, 0, sizeof(b->desc));
   b->desc.width = width;
   b->desc.height = height;
   b->desc.layers = 1;
   b->desc.format = hal_format;
   b->desc.usage = AHB_USAGE_CPU_READ_OFTEN | AHB_USAGE_CPU_WRITE_OFTEN | AHB_USAGE_GPU_SAMPLED_IMAGE;
   int allocated = ahb.allocate(&b->desc, &b->handle);
   if (allocated != 0 || !b->handle)
   {
      say("     allocate  : %s format=%#x usage=%#llx -> %d - gralloc does not offer it", hal_name, hal_format,
          (unsigned long long)b->desc.usage, allocated);
      *why = "gralloc refuses this format with these usage flags";
      b->handle = NULL;
      return -1;
   }

   ahb.describe(b->handle, &b->desc);
   const ahb_native_handle *native = ahb.native_handle(b->handle);
   if (native && native->num_fds > 0)
      b->fd = native->data[0];
   say("     describe  : w=%u h=%u format=%#x stride=%u px numFds=%d", b->desc.width, b->desc.height, b->desc.format,
       b->desc.stride, native ? native->num_fds : -1);

   memset(&b->planes, 0, sizeof(b->planes));
   int locked = ahb.lock_planes ? ahb.lock_planes(b->handle, AHB_USAGE_CPU_WRITE_OFTEN, -1, NULL, &b->planes) : -1;
   if (locked != 0 || !b->planes.plane_count || !b->planes.plane[0].data)
   {
      say("     lockPlanes: -> %d, %u plane(s)", locked, b->planes.plane_count);
      *why = "lockPlanes refused the buffer";
      return -1;
   }
   b->locked = 1;
   say("     planes    : %u", b->planes.plane_count);
   for (uint32_t p = 0; p < b->planes.plane_count && p < 4; ++p)
      say("                 %u: rowStride=%u pixelStride=%u", p, b->planes.plane[p].row_stride,
          b->planes.plane[p].pixel_stride);

   const ahb_plane *plane = &b->planes.plane[0];
   if (plane->pixel_stride != channels || plane->row_stride < (uint64_t)width * channels)
   {
      say("     layout    : pixelStride %u (wanted %u), rowStride %u for %u texels - not the packed %s layout", plane->pixel_stride,
          channels, plane->row_stride, width, hal_name);
      *why = "the locked layout is not the packed layout the import assumes (tiled allocation?)";
      return -1;
   }
   for (uint32_t y = 0; y < height; ++y)
   {
      uint8_t *row = (uint8_t *)plane->data + (size_t)y * plane->row_stride;
      for (uint32_t x = 0; x < width; ++x)
      {
         uint8_t *texel = row + (size_t)x * plane->pixel_stride;
         texel[0] = pat_plane(x, y);
         if (channels > 1)
            texel[1] = pat_g(x, y);
      }
   }
   ahb.unlock(b->handle, NULL);
   b->locked = 0;
   say("     lock      : ok, %u x %u texels written through lockPlanes (%u byte(s) each)", width, height, channels);

   if (b->fd < 0)
   {
      *why = "the buffer has no fd";
      return -1;
   }
   b->mapping_size = (size_t)plane->row_stride * height;
   b->mapping = mmap(NULL, b->mapping_size, PROT_READ | PROT_WRITE, MAP_SHARED, b->fd, 0);
   if (b->mapping == MAP_FAILED)
   {
      b->mapping = NULL;
      say("     mmap      : FAILED (%s) - the decode copy and the X server both need this mapping", strerror(errno));
      *why = "the fd is not mmap-able";
      return -1;
   }
   uint32_t cx = width / 2, cy = height / 2;
   const uint8_t *centre = (const uint8_t *)b->mapping + (size_t)cy * plane->row_stride + (size_t)cx * channels;
   int match = centre[0] == pat_plane(cx, cy) && (channels == 1 || centre[1] == pat_g(cx, cy));
   say("     mmap      : ok, centre texel %02x%s, which %s the lock write", centre[0], channels > 1 ? "+1" : "",
       match ? "matches" : "DIFFERS FROM");
   return match ? 0 : -1;
}

/* Import one plane, sample it and compare the bytes.  Writes a one-line result into detail. */
static int plane_import_and_sample(struct gpu *g, struct plane_buffer *b, VkFormat wanted_format, char *detail,
                                   size_t detail_size)
{
   const char *stage = "?";
   VkAndroidHardwareBufferPropertiesANDROID props;
   VkAndroidHardwareBufferFormatPropertiesANDROID format_props;
   VkImageTiling order[2] = {VK_IMAGE_TILING_LINEAR, VK_IMAGE_TILING_OPTIMAL};
   VkImage image = VK_NULL_HANDLE;
   VkDeviceMemory memory = VK_NULL_HANDLE;
   VkResult result = VK_ERROR_UNKNOWN, props_result = VK_ERROR_UNKNOWN;
   VkImageTiling used_tiling = VK_IMAGE_TILING_LINEAR;

   for (int attempt = 0; attempt < 2; ++attempt)
   {
      used_tiling = order[attempt];
      result = import_ahb(g, b->handle, wanted_format, 0, b->width, b->height, used_tiling, VK_IMAGE_USAGE_SAMPLED_BIT,
                          &memory, &image, &props, &format_props, &stage, &props_result);
      if (props_result == VK_SUCCESS)
         say("     vulkan    : allocationSize=%llu memoryTypeBits=%#x format=%s externalFormat=%#llx features=%#x",
             (unsigned long long)props.allocationSize, props.memoryTypeBits, format_name(format_props.format),
             (unsigned long long)format_props.externalFormat, format_props.formatFeatures);
      if (result == VK_SUCCESS)
         break;
      say("     import    : %s -> %s at %s", tiling_name(used_tiling), vk_name(result), stage);
      if (result == VK_ERROR_FORMAT_NOT_SUPPORTED)
      {
         VkFormatProperties fp;
         vkGetPhysicalDeviceFormatProperties(g->physical, wanted_format, &fp);
         say("     formats   : %s linearFeatures=%#x optimalFeatures=%#x", format_name(wanted_format),
             fp.linearTilingFeatures, fp.optimalTilingFeatures);
      }
      image = VK_NULL_HANDLE;
      memory = VK_NULL_HANDLE;
   }
   if (result != VK_SUCCESS)
   {
      snprintf(detail, detail_size, "AHB format %#x will not import as %s (%s at %s)", b->desc.format,
               format_name(wanted_format), vk_name(result), stage);
      return -1;
   }
   VkFormat view_format = format_props.format != VK_FORMAT_UNDEFINED ? format_props.format : wanted_format;
   int format_matches = props_result != VK_SUCCESS || format_props.format == wanted_format;
   say("     import    : ok as %s tiling=%s%s", format_name(view_format), tiling_name(used_tiling),
       format_matches ? "" : " - BUT the driver names a different format for this buffer");

   float *pixels = calloc((size_t)b->width * b->height * 4, sizeof(float));
   int matched = 0, swapped = 0, reported = 0;
   result = sample_image(g, g->device, g->pool, g->queue, image, view_format, VK_NULL_HANDLE, b->width, b->height,
                         pixels, &stage);
   if (result == VK_SUCCESS)
   {
      for (uint32_t y = 0; y < b->height; ++y)
         for (uint32_t x = 0; x < b->width; ++x)
         {
            const float *p = pixels + ((size_t)y * b->width + x) * 4;
            int c0 = (int)(p[0] * 255.0f + 0.5f), c1 = (int)(p[1] * 255.0f + 0.5f);
            int c2 = (int)(p[2] * 255.0f + 0.5f), a = (int)(p[3] * 255.0f + 0.5f);
            int expect0 = pat_plane(x, y), expect1 = b->channels > 1 ? pat_g(x, y) : 0;
            if (abs(c0 - expect0) <= 1 && abs(c1 - expect1) <= 1 && c2 == 0 && a == 255)
               ++matched;
            else if (b->channels > 1 && abs(c0 - pat_g(x, y)) <= 1 && abs(c1 - pat_plane(x, y)) <= 1)
               ++swapped;
            else if (reported++ < 4)
               say("       tear at (%u,%u): sampled %d,%d (third %d, alpha %d), written %d,%d", x, y, c0, c1, c2, a,
                   expect0, expect1);
         }
   }
   int texels = (int)(b->width * b->height);
   if (result != VK_SUCCESS)
      snprintf(detail, detail_size, "import ok, sampling failed: %s at %s", vk_name(result), stage);
   else if (matched == texels)
      snprintf(detail, detail_size, "%s %ux%u stride=%u: %d/%d texels match, in channel order",
               format_name(wanted_format), b->width, b->height, b->planes.plane[0].row_stride, matched, texels);
   else if (swapped)
      snprintf(detail, detail_size,
               "%s %ux%u stride=%u: %d/%d texels match only with the two channels swapped - the export declares "
               "GR88, so that would change the colour", format_name(wanted_format), b->width, b->height,
               b->planes.plane[0].row_stride, swapped, texels);
   else
      snprintf(detail, detail_size, "%s %ux%u stride=%u: only %d/%d texels match", format_name(wanted_format),
               b->width, b->height, b->planes.plane[0].row_stride, matched, texels);

   free(pixels);
   vkDestroyImage(g->device, image, NULL);
   vkFreeMemory(g->device, memory, NULL);
   return (result == VK_SUCCESS && matched == texels) ? 0 : -1;
}

static void case_ahb_plane(struct gpu *g, const char *name, uint32_t hal_format, const char *hal_name,
                           VkFormat wanted_format, unsigned channels, uint32_t width, uint32_t height)
{
   say("\n[%s] AHB %s %ux%u (%u byte(s) per texel), usage CPU_R|CPU_W|GPU_SAMPLED, written on the CPU", name, hal_name,
       width, height, channels);
   if (!ahb.allocate || !ahb.lock_planes)
   {
      record(name, "FAIL", "libnativewindow has no AHardwareBuffer_allocate/lockPlanes (%s)", ahb_status);
      return;
   }
   struct plane_buffer b;
   const char *why = "";
   if (plane_prepare(&b, hal_format, hal_name, width, height, channels, &why) != 0)
   {
      record(name, "FAIL", "%s %ux%u: %s", hal_name, width, height, *why ? why : "the buffer is not usable");
      plane_release(&b);
      return;
   }
   char detail[320];
   int ok = plane_import_and_sample(g, &b, wanted_format, detail, sizeof(detail));
   record(name, ok == 0 ? "PASS" : "FAIL", "%s", detail);
   if (ok == 0 && channels == 2 && !chroma_format_ok)
      chroma_format_ok = hal_format;
   plane_release(&b);
}

/* The design's real shape: one surface, two buffers - Y in an R8 AHB, the interleaved chroma in a two-channel one -
 * allocated, written and sampled the way the bridge and mpv would.  Each plane is checked at its own size, which is
 * also the stride test: a wrong chroma stride or a half-size mistake moves whole rows. */
static void case_nv12_planes(struct gpu *g, uint32_t width, uint32_t height)
{
   const char *name = "A6";
   uint32_t chroma_width = (width + 1) / 2, chroma_height = (height + 1) / 2;
   say("\n[%s] one NV12 surface as two AHBs: Y %ux%u R8 + UV %ux%u two-channel, written on the CPU", name, width, height,
       chroma_width, chroma_height);
   if (!chroma_format_ok)
   {
      record(name, "SKIP", "no two-channel AHB format was proven above (A5/A5b) - nothing to pair the Y plane with");
      return;
   }
   struct plane_buffer y, uv;
   const char *why = "";
   if (plane_prepare(&y, AHB_FORMAT_R8_UNORM, "R8_UNORM", width, height, 1, &why) != 0)
   {
      record(name, "FAIL", "Y plane: %s", *why ? why : "not usable");
      plane_release(&y);
      return;
   }
   if (plane_prepare(&uv, chroma_format_ok, "UV", chroma_width, chroma_height, 2, &why) != 0)
   {
      record(name, "FAIL", "UV plane: %s", *why ? why : "not usable");
      plane_release(&y);
      plane_release(&uv);
      return;
   }
   char y_detail[320], uv_detail[320];
   int y_ok = plane_import_and_sample(g, &y, VK_FORMAT_R8_UNORM, y_detail, sizeof(y_detail));
   int uv_ok = plane_import_and_sample(g, &uv, VK_FORMAT_R8G8_UNORM, uv_detail, sizeof(uv_detail));
   record(name, (y_ok == 0 && uv_ok == 0) ? "PASS" : "FAIL", "Y %s. UV %s", y_detail, uv_detail);
   plane_release(&y);
   plane_release(&uv);
}

/* ------------------------------------------------------------------------------------------------------------------
 * AHB NV12 case (external format + sampler YCbCr conversion)
 * ---------------------------------------------------------------------------------------------------------------- */

static void ycbcr_to_rgb(int y, int u, int v, int full_range, int bt709, float rgb[3])
{
   /* Not clamped to [0, 1]: what the driver hands a compute shader that reads the image is its raw conversion, and
    * Adreno's runs past the ends for strong chroma (a texel of Y=10 U=90 V=200 comes back with g = -50).  Clamping
    * here would blame the driver for arithmetic it did right; the shader and the texture path clamp, this does not. */
   double luma = full_range ? y / 255.0 : (y - 16) / 219.0;
   double cb = full_range ? (u - 128) / 255.0 : (u - 128) / 224.0;
   double cr = full_range ? (v - 128) / 255.0 : (v - 128) / 224.0;
   double r, g, b;
   if (bt709)
   {
      r = luma + 1.5748 * cr;
      g = luma - 0.1873 * cb - 0.4681 * cr;
      b = luma + 1.8556 * cb;
   }
   else
   {
      r = luma + 1.402 * cr;
      g = luma - 0.344136 * cb - 0.714136 * cr;
      b = luma + 1.772 * cb;
   }
   rgb[0] = (float)r;
   rgb[1] = (float)g;
   rgb[2] = (float)b;
   rgb[3] = 1.0f;
}

static uint8_t pat_y(uint32_t x, uint32_t y) { return (uint8_t)(10 + ((x * 5 + y * 3) % 200)); }
enum
{
   NV12_U = 90,
   NV12_V = 200,
};

static void case_nv12(struct gpu *g, uint32_t width, uint32_t height)
{
   const char *name = "A3";
   say("\n[%s] AHB NV12 (HAL_PIXEL_FORMAT_YCbCr_420_888) %ux%u, written on the CPU", name, width, height);
   if (!ahb.allocate || !ahb.lock_planes)
   {
      record(name, "SKIP", "libnativewindow has no lockPlanes (%s)", ahb_status);
      return;
   }
   if (!(g->features11.samplerYcbcrConversion))
   {
      record(name, "SKIP", "device does not report samplerYcbcrConversion");
      return;
   }
   ahb_desc desc;
   memset(&desc, 0, sizeof(desc));
   desc.width = width;
   desc.height = height;
   desc.layers = 1;
   desc.format = AHB_FORMAT_YCBCR_420_888;
   desc.usage = AHB_USAGE_CPU_READ_OFTEN | AHB_USAGE_CPU_WRITE_OFTEN | AHB_USAGE_GPU_SAMPLED_IMAGE;
   AHardwareBuffer *handle = NULL;
   int allocated = ahb.allocate(&desc, &handle);
   if (allocated != 0 || !handle)
   {
      record(name, "SKIP", "AHardwareBuffer_allocate(NV12) returned %d - gralloc does not offer it here", allocated);
      return;
   }
   ahb.describe(handle, &desc);
   const ahb_native_handle *native = ahb.native_handle(handle);
   say("     describe  : w=%u h=%u format=0x%x usage=0x%llx stride=%u px numFds=%d", desc.width, desc.height, desc.format,
       (unsigned long long)desc.usage, desc.stride, native ? native->num_fds : -1);
   ahb_planes planes;
   memset(&planes, 0, sizeof(planes));
   int locked = ahb.lock_planes(handle, AHB_USAGE_CPU_WRITE_OFTEN, -1, NULL, &planes);
   if (locked != 0)
   {
      record(name, "FAIL", "AHardwareBuffer_lockPlanes returned %d", locked);
      ahb.release(handle);
      return;
   }
   say("     planes    : %u", planes.plane_count);
   for (uint32_t p = 0; p < planes.plane_count && p < 4; ++p)
      say("                 %u: data=%p (+%ld) rowStride=%u pixelStride=%u", p, planes.plane[p].data,
          planes.plane[p].data && planes.plane[0].data
             ? (long)((uint8_t *)planes.plane[p].data - (uint8_t *)planes.plane[0].data)
             : 0L,
          planes.plane[p].row_stride, planes.plane[p].pixel_stride);
   /* 2 planes: Y, then interleaved UV (U at +0, V at +1).  3 planes: Y, U, V, the last two a byte apart in one
    * buffer - this platform reports U first (plane 1 at +1, plane 2 at +0).  Anything else is not a 4:2:0 layout this
    * probe knows how to fill, and guessing at it would be the same mistake the plane count and the stride order were.
    * plane[].data already points at the plane's first byte (it is adjusted for the crop rectangle), so only the two
    * strides are applied here. */
   if (planes.plane_count < 2 || planes.plane_count > 3 || !planes.plane[0].data || !planes.plane[1].data ||
       (planes.plane_count == 3 && !planes.plane[2].data))
   {
      record(name, "FAIL", "AHardwareBuffer_lockPlanes gave %u plane(s), 2 or 3 expected", planes.plane_count);
      ahb.unlock(handle, NULL);
      ahb.release(handle);
      return;
   }
   if (planes.plane_count == 2 && planes.plane[1].pixel_stride != 2)
   {
      record(name, "FAIL", "two planes and a chroma pixel stride of %u: not an interleaved NV12 UV plane",
             planes.plane[1].pixel_stride);
      ahb.unlock(handle, NULL);
      ahb.release(handle);
      return;
   }
   for (uint32_t y = 0; y < height; ++y)
   {
      uint8_t *row = (uint8_t *)planes.plane[0].data + (size_t)y * planes.plane[0].row_stride;
      for (uint32_t x = 0; x < width; ++x)
         row[(size_t)x * planes.plane[0].pixel_stride] = pat_y(x, y);
   }
   for (uint32_t y = 0; y < height / 2; ++y)
   {
      const ahb_plane *u = &planes.plane[1];
      uint8_t *urow = (uint8_t *)u->data + (size_t)y * u->row_stride;
      if (planes.plane_count == 3)
      {
         const ahb_plane *v = &planes.plane[2];
         uint8_t *vrow = (uint8_t *)v->data + (size_t)y * v->row_stride;
         for (uint32_t x = 0; x < width / 2; ++x)
         {
            urow[(size_t)x * u->pixel_stride] = NV12_U;
            vrow[(size_t)x * v->pixel_stride] = NV12_V;
         }
      }
      else
      {
         for (uint32_t x = 0; x < width / 2; ++x)
         {
            urow[(size_t)x * u->pixel_stride] = NV12_U;
            urow[(size_t)x * u->pixel_stride + 1] = NV12_V;
         }
      }
   }
   ahb.unlock(handle, NULL);

   const char *stage = "?";
   VkAndroidHardwareBufferPropertiesANDROID props;
   VkAndroidHardwareBufferFormatPropertiesANDROID format_props;
   memset(&props, 0, sizeof(props));
   memset(&format_props, 0, sizeof(format_props));
   props.sType = VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_PROPERTIES_ANDROID;
   props.pNext = &format_props;
   format_props.sType = VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_FORMAT_PROPERTIES_ANDROID;
   stage = "vkGetAndroidHardwareBufferPropertiesANDROID(NV12)";
   VkResult result = g->ahb_properties(g->device, handle, &props);
   if (result != VK_SUCCESS)
   {
      record(name, "FAIL", "%s -> %s", stage, vk_name(result));
      ahb.release(handle);
      return;
   }
   say("     vulkan    : format=%s externalFormat=0x%llx features=0x%x model=%d range=%d xOffset=%d yOffset=%d",
       format_name(format_props.format), (unsigned long long)format_props.externalFormat, format_props.formatFeatures,
       format_props.suggestedYcbcrModel, format_props.suggestedYcbcrRange, format_props.suggestedXChromaOffset,
       format_props.suggestedYChromaOffset);
   if (!format_props.externalFormat)
   {
      record(name, "SKIP", "the ICD reports no external format for NV12 (externalFormat=0)");
      ahb.release(handle);
      return;
   }

   VkExternalFormatANDROID external_format = {VK_STRUCTURE_TYPE_EXTERNAL_FORMAT_ANDROID};
   external_format.externalFormat = format_props.externalFormat;
   VkExternalMemoryImageCreateInfo external = {VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO};
   external.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID;
   external.pNext = &external_format;
   VkImageCreateInfo image_info = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
   image_info.pNext = &external;
   image_info.imageType = VK_IMAGE_TYPE_2D;
   image_info.format = VK_FORMAT_UNDEFINED; /* external format images take no VkFormat */
   image_info.extent.width = width;
   image_info.extent.height = height;
   image_info.extent.depth = 1;
   image_info.mipLevels = 1;
   image_info.arrayLayers = 1;
   image_info.samples = VK_SAMPLE_COUNT_1_BIT;
   image_info.tiling = VK_IMAGE_TILING_OPTIMAL; /* required for a non-zero externalFormat */
   image_info.usage = VK_IMAGE_USAGE_SAMPLED_BIT;
   image_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
   image_info.initialLayout = VK_IMAGE_LAYOUT_GENERAL;
   stage = "vkCreateImage(NV12 external format)";
   VkImage image = VK_NULL_HANDLE;
   result = vkCreateImage(g->device, &image_info, NULL, &image);
   if (result != VK_SUCCESS)
   {
      record(name, "FAIL", "%s -> %s", stage, vk_name(result));
      ahb.release(handle);
      return;
   }
   VkImportAndroidHardwareBufferInfoANDROID import = {VK_STRUCTURE_TYPE_IMPORT_ANDROID_HARDWARE_BUFFER_INFO_ANDROID};
   import.buffer = handle;
   VkMemoryDedicatedAllocateInfo dedicated = {VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
   dedicated.image = image;
   dedicated.pNext = &import;
   VkMemoryAllocateInfo allocate_info = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
   allocate_info.pNext = &dedicated;
   allocate_info.allocationSize = props.allocationSize;
   allocate_info.memoryTypeIndex = props.memoryTypeBits ? (uint32_t)__builtin_ctz(props.memoryTypeBits) : 0;
   stage = "vkAllocateMemory(NV12 import)";
   VkDeviceMemory memory = VK_NULL_HANDLE;
   result = vkAllocateMemory(g->device, &allocate_info, NULL, &memory);
   if (result == VK_SUCCESS)
   {
      stage = "vkBindImageMemory(NV12)";
      result = vkBindImageMemory(g->device, image, memory, 0);
   }
   VkSamplerYcbcrConversion conversion = VK_NULL_HANDLE;
   if (result == VK_SUCCESS)
   {
      VkSamplerYcbcrConversionCreateInfo conversion_info = {VK_STRUCTURE_TYPE_SAMPLER_YCBCR_CONVERSION_CREATE_INFO};
      conversion_info.format = VK_FORMAT_UNDEFINED;
      conversion_info.ycbcrModel = format_props.suggestedYcbcrModel;
      conversion_info.ycbcrRange = format_props.suggestedYcbcrRange;
      conversion_info.components = format_props.samplerYcbcrConversionComponents;
      conversion_info.xChromaOffset = format_props.suggestedXChromaOffset;
      conversion_info.yChromaOffset = format_props.suggestedYChromaOffset;
      conversion_info.chromaFilter = VK_FILTER_NEAREST;
      stage = "vkCreateSamplerYcbcrConversion";
      result = vkCreateSamplerYcbcrConversion(g->device, &conversion_info, NULL, &conversion);
   }
   if (result != VK_SUCCESS)
   {
      record(name, "FAIL", "%s -> %s", stage, vk_name(result));
      if (memory)
         vkFreeMemory(g->device, memory, NULL);
      vkDestroyImage(g->device, image, NULL);
      ahb.release(handle);
      return;
   }

   float *pixels = calloc((size_t)width * height * 4, sizeof(float));
   result = sample_image(g, g->device, g->pool, g->queue, image, VK_FORMAT_UNDEFINED, conversion, width, height,
                         pixels, &stage);
   if (result != VK_SUCCESS)
   {
      record(name, "FAIL", "import ok, but sampling the NV12 AHB failed: %s at %s", vk_name(result), stage);
   }
   else
   {
      /* Which BT.601/709 and limited/full combination does the driver's conversion implement? Pick the closest
       * and require it to be close: the chroma planes are constant, so only luma varies and any plane mix-up or
       * channel swap moves a whole channel. */
      static const char *models[4] = {"BT.601 limited", "BT.601 full", "BT.709 limited", "BT.709 full"};
      int best = -1, best_error = 1 << 30;
      for (int model = 0; model < 4; ++model)
      {
         int error = 0;
         for (uint32_t y = 0; y < height && error <= best_error; ++y)
            for (uint32_t x = 0; x < width; ++x)
            {
               float expect[4];
               ycbcr_to_rgb(pat_y(x, y), NV12_U, NV12_V, model & 1, model >> 1, expect);
               const float *got = pixels + ((size_t)y * width + x) * 4;
               for (int channel = 0; channel < 3; ++channel)
               {
                  int delta = (int)(got[channel] * 255.0f + 0.5f) - (int)(expect[channel] * 255.0f + 0.5f);
                  error += delta < 0 ? -delta : delta;
               }
            }
         if (error < best_error)
         {
            best_error = error;
            best = model;
         }
      }
      int texels = (int)(width * height);
      int average = best >= 0 ? best_error / (texels * 3) : 255;
      say("     sampled   : first texel r=%d g=%d b=%d, best model %s, mean error %d/255", (int)(pixels[0] * 255 + .5f),
          (int)(pixels[1] * 255 + .5f), (int)(pixels[2] * 255 + .5f), best >= 0 ? models[best] : "none", average);
      record(name, average <= 3 ? "PASS" : "FAIL", "NV12 AHB sampled as %s, mean channel error %d/255",
             best >= 0 ? models[best] : "none", average);
   }
   free(pixels);
   vkDestroySamplerYcbcrConversion(g->device, conversion, NULL);
   vkDestroyImage(g->device, image, NULL);
   vkFreeMemory(g->device, memory, NULL);
   ahb.release(handle);
}

/* ------------------------------------------------------------------------------------------------------------------
 * B: OPAQUE_FD, exported and imported again
 * ---------------------------------------------------------------------------------------------------------------- */

struct exported
{
   VkImage image;
   VkDeviceMemory memory;
   int fd;
   uint8_t *mapping;
   size_t mapping_size;
   VkDeviceSize row_pitch;
   uint32_t width, height;
};

static VkResult create_importable(struct gpu *g, VkFormat format, uint32_t width, uint32_t height,
                                  VkExternalMemoryHandleTypeFlagBits handle_type, struct exported *out,
                                  const char **stage)
{
   VkExternalMemoryImageCreateInfo external = {VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO};
   external.handleTypes = handle_type;
   VkImageCreateInfo image_info = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
   image_info.pNext = &external;
   image_info.imageType = VK_IMAGE_TYPE_2D;
   image_info.format = format;
   image_info.extent.width = width;
   image_info.extent.height = height;
   image_info.extent.depth = 1;
   image_info.mipLevels = 1;
   image_info.arrayLayers = 1;
   image_info.samples = VK_SAMPLE_COUNT_1_BIT;
   image_info.tiling = VK_IMAGE_TILING_LINEAR;
   image_info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
   image_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
   image_info.initialLayout = VK_IMAGE_LAYOUT_GENERAL;
   *stage = "vkCreateImage(linear)";
   VkResult result = vkCreateImage(g->device, &image_info, NULL, &out->image);
   if (result != VK_SUCCESS)
      return result;
   VkMemoryRequirements requirements;
   vkGetImageMemoryRequirements(g->device, out->image, &requirements);
   int type = find_memory_type(g, requirements.memoryTypeBits,
                               VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, 0);
   if (type < 0)
   {
      *stage = "no host-visible coherent memory type for a linear sampled image";
      return VK_ERROR_FEATURE_NOT_PRESENT;
   }
   VkMemoryDedicatedAllocateInfo dedicated = {VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
   dedicated.image = out->image;
   VkExportMemoryAllocateInfo export = {VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO};
   export.pNext = &dedicated;
   export.handleTypes = handle_type;
   VkMemoryAllocateInfo allocate_info = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
   allocate_info.pNext = &export;
   allocate_info.allocationSize = requirements.size;
   allocate_info.memoryTypeIndex = (uint32_t)type;
   *stage = "vkAllocateMemory(export)";
   if ((result = vkAllocateMemory(g->device, &allocate_info, NULL, &out->memory)) != VK_SUCCESS)
      return result;
   *stage = "vkBindImageMemory(export)";
   return vkBindImageMemory(g->device, out->image, out->memory, 0);
}

static VkResult import_fd(struct gpu *g, VkFormat format, uint32_t width, uint32_t height,
                          VkExternalMemoryHandleTypeFlagBits handle_type, int fd, VkDeviceMemory *memory, VkImage *image,
                          const char **stage)
{
   VkExternalMemoryImageCreateInfo external = {VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO};
   external.handleTypes = handle_type;
   VkImageCreateInfo image_info = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
   image_info.pNext = &external;
   image_info.imageType = VK_IMAGE_TYPE_2D;
   image_info.format = format;
   image_info.extent.width = width;
   image_info.extent.height = height;
   image_info.extent.depth = 1;
   image_info.mipLevels = 1;
   image_info.arrayLayers = 1;
   image_info.samples = VK_SAMPLE_COUNT_1_BIT;
   image_info.tiling = VK_IMAGE_TILING_LINEAR; /* must match the exporter */
   image_info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
   image_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
   image_info.initialLayout = VK_IMAGE_LAYOUT_GENERAL;
   *stage = "vkCreateImage(import)";
   VkResult result = vkCreateImage(g->device, &image_info, NULL, image);
   if (result != VK_SUCCESS)
      return result;
   VkImportMemoryFdInfoKHR import = {VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR};
   import.handleType = handle_type;
   import.fd = fd;
   VkMemoryDedicatedAllocateInfo dedicated = {VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
   dedicated.image = *image;
   dedicated.pNext = &import;
   VkMemoryRequirements requirements;
   vkGetImageMemoryRequirements(g->device, *image, &requirements);
   int type = find_memory_type(g, requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0);
   if (type < 0)
      type = find_memory_type(g, requirements.memoryTypeBits, 0, 0);
   VkMemoryAllocateInfo allocate_info = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
   allocate_info.pNext = &dedicated;
   allocate_info.allocationSize = requirements.size;
   allocate_info.memoryTypeIndex = (uint32_t)(type < 0 ? 0 : type);
   *stage = "vkAllocateMemory(import)";
   if ((result = vkAllocateMemory(g->device, &allocate_info, NULL, memory)) != VK_SUCCESS)
      return result;
   *stage = "vkBindImageMemory(import)";
   return vkBindImageMemory(g->device, *image, *memory, 0);
}

static void case_fd(struct gpu *g, uint32_t width, uint32_t height)
{
   const VkFormat format = VK_FORMAT_R8G8B8A8_UNORM;
   const VkExternalMemoryHandleTypeFlagBits handle_type = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT;
   say("\n[B] Vulkan memory exported as OPAQUE_FD, written on the CPU, imported again as an image");
   VkFormatProperties format_properties;
   vkGetPhysicalDeviceFormatProperties(g->physical, format, &format_properties);
   say("     formats   : %s linearFeatures=0x%x sampled=%s", format_name(format),
       format_properties.linearTilingFeatures,
       (format_properties.linearTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT) ? "yes" : "no");

   VkPhysicalDeviceExternalImageFormatInfo external_info = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO};
   external_info.handleType = handle_type;
   VkPhysicalDeviceImageFormatInfo2 format_query = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2};
   format_query.pNext = &external_info;
   format_query.format = format;
   format_query.type = VK_IMAGE_TYPE_2D;
   format_query.tiling = VK_IMAGE_TILING_LINEAR;
   format_query.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
   VkExternalImageFormatProperties external_properties = {VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES};
   VkImageFormatProperties2 image_properties = {VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2};
   image_properties.pNext = &external_properties;
   VkResult result = vkGetPhysicalDeviceImageFormatProperties2(g->physical, &format_query, &image_properties);
   if (result != VK_SUCCESS)
   {
      record("B", "SKIP", "vkGetPhysicalDeviceImageFormatProperties2(OPAQUE_FD, LINEAR, SAMPLED) -> %s",
             vk_name(result));
      return;
   }
   VkExternalMemoryFeatureFlags features = external_properties.externalMemoryProperties.externalMemoryFeatures;
   say("     external  : features=0x%x (exportable=%s importable=%s dedicated-only=%s) compatible=0x%x", features,
       (features & VK_EXTERNAL_MEMORY_FEATURE_EXPORTABLE_BIT) ? "yes" : "no",
       (features & VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT) ? "yes" : "no",
       (features & VK_EXTERNAL_MEMORY_FEATURE_DEDICATED_ONLY_BIT) ? "yes" : "no",
       external_properties.externalMemoryProperties.compatibleHandleTypes);
   if (!(features & VK_EXTERNAL_MEMORY_FEATURE_EXPORTABLE_BIT))
   {
      record("B", "SKIP", "the driver does not export a linear %s image as OPAQUE_FD", format_name(format));
      return;
   }

   const char *stage = "?";
   struct exported e;
   memset(&e, 0, sizeof(e));
   e.fd = -1;
   e.width = width;
   e.height = height;
   result = create_importable(g, format, width, height, handle_type, &e, &stage);
   if (result != VK_SUCCESS)
   {
      record("B", "FAIL", "export side: %s -> %s", stage, vk_name(result));
      return;
   }
   VkImageSubresource layout_image = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0};
   VkSubresourceLayout layout;
   memset(&layout, 0, sizeof(layout));
   vkGetImageSubresourceLayout(g->device, e.image, &layout_image, &layout);
   e.row_pitch = layout.rowPitch;
   e.mapping_size = (size_t)layout.size;
   result = vkMapMemory(g->device, e.memory, 0, VK_WHOLE_SIZE, 0, (void **)&e.mapping);
   if (result != VK_SUCCESS)
   {
      record("B", "FAIL", "vkMapMemory(export) -> %s", vk_name(result));
      vkDestroyImage(g->device, e.image, NULL);
      vkFreeMemory(g->device, e.memory, NULL);
      return;
   }
   fill_rgba8(e.mapping + layout.offset, (size_t)e.row_pitch, width, height, 0);
   vkUnmapMemory(g->device, e.memory);
   say("     export    : image %ux%u LINEAR rowPitch=%llu size=%llu, pattern written on the CPU", width, height,
       (unsigned long long)e.row_pitch, (unsigned long long)e.mapping_size);

   VkMemoryGetFdInfoKHR get_info = {VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR};
   get_info.memory = e.memory;
   get_info.handleType = handle_type;
   stage = "vkGetMemoryFdKHR";
   if (!g->get_fd)
   {
      record("B", "FAIL", "vkGetMemoryFdKHR is not available");
      return;
   }
   result = g->get_fd(g->device, &get_info, &e.fd);
   if (result != VK_SUCCESS)
   {
      record("B", "FAIL", "%s -> %s", stage, vk_name(result));
      vkDestroyImage(g->device, e.image, NULL);
      vkFreeMemory(g->device, e.memory, NULL);
      return;
   }
   struct stat st;
   if (!fstat(e.fd, &st))
      say("     fd        : %d dev=%u:%u ino=%llu size=%lld", e.fd, (unsigned)major(st.st_dev), (unsigned)minor(st.st_dev),
          (unsigned long long)st.st_ino, (long long)st.st_size);
   {
      void *map = mmap(NULL, e.mapping_size, PROT_READ, MAP_SHARED, e.fd, 0);
      if (map == MAP_FAILED)
         say("     fd mmap   : FAILED (%s) - the X server could not map this buffer", strerror(errno));
      else
      {
         size_t row_bytes = (size_t)e.row_pitch;
         const uint8_t *centre = (const uint8_t *)map + (size_t)(height / 2) * row_bytes + (size_t)(width / 2) * 4;
         int match = centre[0] == pat_r(width / 2, height / 2) && centre[1] == pat_g(width / 2, height / 2) &&
                     centre[2] == pat_b(width / 2, height / 2);
         say("     fd mmap   : ok, centre texel %02x %02x %02x, which %s the pattern", centre[0], centre[1], centre[2],
             match ? "matches" : "DIFFERS FROM");
         munmap(map, e.mapping_size);
      }
   }

   /* Control: the exporting image itself, sampled through the same harness. */
   float *pixels = calloc((size_t)width * height * 4, sizeof(float));
   result = sample_image(g, g->device, g->pool, g->queue, e.image, format, VK_NULL_HANDLE, width, height, pixels, &stage);
   if (result == VK_SUCCESS)
   {
      int matched = compare_rgba(pixels, width, height, 1, 2);
      control_ok = matched == (int)(width * height);
      say("     control   : the exporting image samples %d/%u texels correctly%s", matched, width * height,
          control_ok ? "" : " - the probe's own pipeline is suspect, not the buffer");
   }
   else
   {
      control_ok = 0;
      say("     control   : sampling the exporting image failed: %s at %s - the probe's own pipeline is suspect, "
          "not the buffer", vk_name(result), stage);
   }

   /* Import on the same device. */
   VkDeviceMemory memory = VK_NULL_HANDLE;
   VkImage image = VK_NULL_HANDLE;
   int dup_fd = dup(e.fd);
   result = import_fd(g, format, width, height, handle_type, dup_fd, &memory, &image, &stage);
   if (result != VK_SUCCESS)
   {
      record("B1", "FAIL", "same device: %s -> %s", stage, vk_name(result));
      if (dup_fd >= 0)
         close(dup_fd);
   }
   else
   {
      result = sample_image(g, g->device, g->pool, g->queue, image, format, VK_NULL_HANDLE, width, height, pixels, &stage);
      if (result != VK_SUCCESS)
         record("B1", "FAIL", "same device: import ok, sampling failed: %s at %s", vk_name(result), stage);
      else
      {
         int matched = compare_rgba(pixels, width, height, 1, 4);
         record("B1", matched == (int)(width * height) ? "PASS" : "FAIL",
                "same device: %d/%u texels match after re-importing the OPAQUE_FD", matched, width * height);
      }
      vkDestroyImage(g->device, image, NULL);
      vkFreeMemory(g->device, memory, NULL);
   }

   /* Import on a second device: this is what zink does when the producer and the consumer are different
    * VkDevices of the same ICD (the bridge and every GL client). */
   struct gpu other;
   memset(&other, 0, sizeof(other));
   other.instance = g->instance;
   other.physical = g->physical;
   other.props = g->props;
   uint32_t other_family = 0;
   VkQueue other_queue = VK_NULL_HANDLE;
   VkCommandPool other_pool = VK_NULL_HANDLE;
   PFN_vkGetAndroidHardwareBufferPropertiesANDROID other_ahb = NULL;
   PFN_vkGetMemoryFdKHR other_get_fd = NULL;
   int other_has_ahb = 0;
   result = make_device(&other, &other.device, &other_family, &other_queue, &other_pool, &other_ahb, &other_get_fd,
                        &stage, &other_has_ahb);
   other.family = other_family;
   other.queue = other_queue;
   other.pool = other_pool;
   if (result != VK_SUCCESS)
   {
      record("B2", "FAIL", "second device: %s -> %s", stage, vk_name(result));
   }
   else
   {
      VkDeviceMemory other_memory = VK_NULL_HANDLE;
      VkImage other_image = VK_NULL_HANDLE;
      int other_dup = dup(e.fd);
      result = import_fd(&other, format, width, height, handle_type, other_dup, &other_memory, &other_image, &stage);
      if (result != VK_SUCCESS)
      {
         record("B2", "FAIL", "second device: %s -> %s", stage, vk_name(result));
         if (other_dup >= 0)
            close(other_dup);
      }
      else
      {
         result = sample_image(&other, other.device, other.pool, other.queue, other_image, format, VK_NULL_HANDLE, width,
                               height, pixels, &stage);
         if (result != VK_SUCCESS)
            record("B2", "FAIL", "second device: import ok, sampling failed: %s at %s", vk_name(result), stage);
         else
         {
            int matched = compare_rgba(pixels, width, height, 1, 4);
            record("B2", matched == (int)(width * height) ? "PASS" : "FAIL",
                   "second device: %d/%u texels match across VkDevices", matched, width * height);
         }
         vkDestroyImage(other.device, other_image, NULL);
         vkFreeMemory(other.device, other_memory, NULL);
      }
      vkDestroyCommandPool(other.device, other.pool, NULL);
      vkDestroyDevice(other.device, NULL);
   }

   free(pixels);
   if (e.fd >= 0)
      close(e.fd);
   vkDestroyImage(g->device, e.image, NULL);
   vkFreeMemory(g->device, e.memory, NULL);
}

/* ------------------------------------------------------------------------------------------------------------------
 * main
 * ---------------------------------------------------------------------------------------------------------------- */

static void query_properties(VkPhysicalDevice physical, VkPhysicalDeviceProperties *properties,
                            VkPhysicalDeviceDriverProperties *driver)
{
   memset(driver, 0, sizeof(*driver));
   driver->sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES;
   VkPhysicalDeviceProperties2 chain = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
   chain.pNext = driver;
   vkGetPhysicalDeviceProperties2(physical, &chain);
   *properties = chain.properties;
}

/* Turnip reports Qualcomm's PCI vendor ID too, so the vendor path is the driver ID, not the vendor ID. */
static int is_vendor_driver(const VkPhysicalDeviceProperties *properties,
                            const VkPhysicalDeviceDriverProperties *driver)
{
   if (driver->driverID == VK_DRIVER_ID_QUALCOMM_PROPRIETARY)
      return 1;
   return driver->driverID == 0 && properties->vendorID == 0x5143 && !strstr(driver->driverName, "turnip");
}

static const char *driver_label(const VkPhysicalDeviceProperties *properties,
                                const VkPhysicalDeviceDriverProperties *driver)
{
   static char label[640];
   const char *vendor = "unknown";
   switch (properties->vendorID)
   {
   case 0x5143: vendor = "Qualcomm"; break;
   case 0x10005: vendor = "Mesa"; break;
   case 0x10de: vendor = "NVIDIA"; break;
   default: break;
   }
   snprintf(label, sizeof(label), "%s \"%s\" driverID=%u deviceID=0x%x api=%u.%u.%u driver=\"%s\"",
            vendor, properties->deviceName, driver->driverID, properties->deviceID,
            VK_API_VERSION_MAJOR(properties->apiVersion), VK_API_VERSION_MINOR(properties->apiVersion),
            VK_API_VERSION_PATCH(properties->apiVersion), driver->driverName);
   return label;
}

int main(void)
{
   say("vendor-ahb-probe - Qualcomm Vulkan <-> AHardwareBuffer, one run (no display, no swapchain)");
   say("environment : XDESX_GPU_DIR=%s", getenv("XDESX_GPU_DIR") ? getenv("XDESX_GPU_DIR") : "-");
   say("              VK_DRIVER_FILES=%s", getenv("VK_DRIVER_FILES") ? getenv("VK_DRIVER_FILES") : "-");
   say("              VK_LOADER_LAYERS_ENABLE=%s", getenv("VK_LOADER_LAYERS_ENABLE") ? getenv("VK_LOADER_LAYERS_ENABLE") : "-");
   say("              VK_LOADER_LAYERS_DISABLE=%s",
       getenv("VK_LOADER_LAYERS_DISABLE") ? getenv("VK_LOADER_LAYERS_DISABLE") : "-");
   say("              HYBRIS_ANDROID_SDK_VERSION=%s",
       getenv("HYBRIS_ANDROID_SDK_VERSION") ? getenv("HYBRIS_ANDROID_SDK_VERSION") : "-");
   say("mounts      : /system/lib64/libnativewindow.so=%s /vendor/lib64/hw/vulkan.adreno.so=%s",
       access("/system/lib64/libnativewindow.so", R_OK) == 0 ? "present" : "absent",
       access("/vendor/lib64/hw/vulkan.adreno.so", R_OK) == 0 ? "present" : "absent");
   int have_ahb_api = load_ahb_api();
   say("libnativewindow: %s", ahb_status);

   uint32_t loader_version = VK_API_VERSION_1_0;
   vkEnumerateInstanceVersion(&loader_version);
   VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO};
   app.pApplicationName = "vendor-ahb-probe";
   app.apiVersion = VK_API_VERSION_1_2; /* driver properties live in 1.2 */
   VkInstanceCreateInfo instance_info = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
   instance_info.pApplicationInfo = &app;
   VkInstance instance = VK_NULL_HANDLE;
   VkResult result = vkCreateInstance(&instance_info, NULL, &instance);
   if (result != VK_SUCCESS)
   {
      say("vkCreateInstance -> %s", vk_name(result));
      say(
         "No Vulkan instance: this process cannot reach the ICD. Run it from the desktop terminal of a vendor "
         "session (. /usr/local/bin/xdesx-gpu-env), which mounts /system and /vendor.");
      return 3;
   }
   say("loader      : %u.%u.%u", VK_API_VERSION_MAJOR(loader_version), VK_API_VERSION_MINOR(loader_version),
       VK_API_VERSION_PATCH(loader_version));
   uint32_t layer_count = 0;
   vkEnumerateInstanceLayerProperties(&layer_count, NULL);
   VkLayerProperties *layers = calloc(layer_count ? layer_count : 1, sizeof(*layers));
   if (layer_count)
      vkEnumerateInstanceLayerProperties(&layer_count, layers);
   say("layers      : %u available%s", layer_count, layer_count ? "" : "");
   for (uint32_t i = 0; i < layer_count; ++i)
      say("              %s", layers[i].layerName);
   free(layers);

   uint32_t device_count = 0;
   result = vkEnumeratePhysicalDevices(instance, &device_count, NULL);
   if (result != VK_SUCCESS || !device_count)
   {
      say("vkEnumeratePhysicalDevices -> %s, %u devices", vk_name(result), device_count);
      return 3;
   }
   VkPhysicalDevice *devices = calloc(device_count, sizeof(*devices));
   vkEnumeratePhysicalDevices(instance, &device_count, devices);
   struct gpu g;
   memset(&g, 0, sizeof(g));
   g.instance = instance;
   g.physical = devices[0];
   for (uint32_t i = 0; i < device_count; ++i)
   {
      VkPhysicalDeviceProperties properties;
      VkPhysicalDeviceDriverProperties driver;
      query_properties(devices[i], &properties, &driver);
      say("device %u    : %s", i, driver_label(&properties, &driver));
      /* Prefer the Android (Qualcomm) ICD over a Turnip that may also be installed. */
      if (is_vendor_driver(&properties, &driver))
         g.physical = devices[i];
   }
   free(devices);
   query_properties(g.physical, &g.props, &g.driver);
   say("using       : %s", driver_label(&g.props, &g.driver));
   say("driverInfo  : %.200s", g.driver.driverInfo);

   const char *stage = "?";
   int has_ahb_extension = 0;
   result = make_device(&g, &g.device, &g.family, &g.queue, &g.pool, &g.ahb_properties, &g.get_fd, &stage, &has_ahb_extension);
   if (result != VK_SUCCESS)
   {
      say("make_device: %s -> %s", stage, vk_name(result));
      return 3;
   }
   say("extensions  : VK_ANDROID_external_memory_android_hardware_buffer=%s VK_KHR_external_memory_fd=%s "
       "samplerYcbcrConversion=%s",
       has_ahb_extension ? "yes" : "no", g.get_fd ? "yes" : "no",
       g.features11.samplerYcbcrConversion ? "yes" : "no");

   static const VkFormat formats[] = {VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_R8G8B8A8_UNORM,
                                      VK_FORMAT_R8_UNORM, VK_FORMAT_R8G8_UNORM,
                                      VK_FORMAT_G8_B8R8_2PLANE_420_UNORM};
   for (unsigned i = 0; i < sizeof(formats) / sizeof(formats[0]); ++i)
   {
      VkFormatProperties properties;
      vkGetPhysicalDeviceFormatProperties(g.physical, formats[i], &properties);
      say("format      : %-24s linear=0x%08x optimal=0x%08x  (sampled %s/%s, transfer-dst %s/%s)", format_name(formats[i]),
          properties.linearTilingFeatures, properties.optimalTilingFeatures,
          (properties.linearTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT) ? "y" : "n",
          (properties.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT) ? "y" : "n",
          (properties.linearTilingFeatures & VK_FORMAT_FEATURE_TRANSFER_DST_BIT) ? "y" : "n",
          (properties.optimalTilingFeatures & VK_FORMAT_FEATURE_TRANSFER_DST_BIT) ? "y" : "n");
   }

   if (!g.ahb_properties)
      record("A", "SKIP",
             "the ICD has no vkGetAndroidHardwareBufferPropertiesANDROID (extension listed: %s) - no AHB import here",
             has_ahb_extension ? "yes" : "no");
   else if (!have_ahb_api)
      record("A", "FAIL", "%s", ahb_status);
   else
   {
      case_ahb(&g, "A1", AHB_FORMAT_BGRA_8888, "BGRA_8888", VK_FORMAT_B8G8R8A8_UNORM, 322, 181);
      case_ahb(&g, "A2", AHB_FORMAT_RGBA_8888, "RGBA_8888", VK_FORMAT_R8G8B8A8_UNORM, 320, 180);
      case_nv12(&g, 320, 180);
      /* Per-plane AHBs (round 23): the Y plane as R8, then every two-channel candidate the platform might still
       * know, then the pair that is an NV12 surface. */
      case_ahb_plane(&g, "A4", AHB_FORMAT_R8_UNORM, "R8_UNORM (0x38)", VK_FORMAT_R8_UNORM, 1, 322, 181);
      case_ahb_plane(&g, "A5", AHB_FORMAT_RG_88_VENDOR, "HAL RG_88 (0x10e)", VK_FORMAT_R8G8_UNORM, 2, 161, 91);
      case_ahb_plane(&g, "A5b", AHB_FORMAT_R16G16_UINT, "R16G16_UINT (0x3a)", VK_FORMAT_R8G8_UNORM, 2, 160, 90);
      case_nv12_planes(&g, 320, 180);
   }
   case_fd(&g, 320, 180);

   say("\nsummary");
   for (int i = 0; i < verdict_count; ++i)
      say("  %-4s %-4s %s", verdicts[i].name, verdicts[i].state, verdicts[i].detail);

   const struct verdict *a1 = find_verdict("A1"), *a2 = find_verdict("A2"), *a3 = find_verdict("A3");
   const struct verdict *a4 = find_verdict("A4"), *a5 = find_verdict("A5"), *a5b = find_verdict("A5b"),
                         *a6 = find_verdict("A6");
   const struct verdict *whole_a = find_verdict("A");
   const struct verdict *b1 = find_verdict("B1"), *b2 = find_verdict("B2");
   int a_ok = (a1 && !strcmp(a1->state, "PASS")) || (a2 && !strcmp(a2->state, "PASS"));
   int a_no = (a1 && !strcmp(a1->state, "FAIL")) || (a2 && !strcmp(a2->state, "FAIL"));
   int b_ok = b1 && !strcmp(b1->state, "PASS");
   int b_cross = b2 && !strcmp(b2->state, "PASS");
   const char *b_half = b_ok ? (b_cross ? "B imports and samples on the same device and on a second one"
                                        : "B imports and samples on the exporting device only")
                             : "B does not import and sample";
   say("");
   if (!is_vendor_driver(&g.props, &g.driver))
      say("verdict     : NOT the Qualcomm driver (%s). Nothing here describes the vendor path.",
          driver_label(&g.props, &g.driver));
   else if (a_ok)
   {
      say("verdict     : A PASS - the vendor ICD imports a linear, CPU-written AHB, samples it and hands back the "
          "pixels that were written. Design A is implementable as the note describes it: the bridge allocates its "
          "frame as an AHardwareBuffer and zink imports it through VK_ANDROID_external_memory_android_hardware_buffer.");
      say("              NV12 was %s - %s", a3 ? a3->state : "not run",
          (a3 && !strcmp(a3->state, "PASS")) ? "the external-format path is open for mpv's phase 2."
                                             : "phase 2 stays optional; the BGRA path is the one Chrome needs.");
      /* The round-23 question: one NV12 surface as two AHBs, which is what mpv's per-plane EGL import needs. */
      int y_ok = a4 && !strcmp(a4->state, "PASS");
      const struct verdict *uv = (a5 && !strcmp(a5->state, "PASS")) ? a5
                                : (a5b && !strcmp(a5b->state, "PASS")) ? a5b : NULL;
      int pair_ok = a6 && !strcmp(a6->state, "PASS");
      if (y_ok && uv && pair_ok)
         say("              Per-plane AHBs: YES - Y imports as R8 and the chroma plane imports as R8G8_UNORM (%s), so "
             "one NV12 surface can be two buffers and mpv's per-plane import has an AHardwareBuffer for each.",
             uv->name);
      else if (y_ok && !uv)
         say("              Per-plane AHBs: NO - the Y plane imports as R8, but no two-channel 8-bit AHardwareBuffer "
             "this platform allocates imports as R8G8_UNORM (A5, A5b), so the chroma plane has nowhere to live. "
             "NV12 cannot be split into AHBs; the generic answer is the RGB32/VPP path that already exists.");
      else
         say("              Per-plane AHBs: NO - not even the R8 Y plane is an importable AHardwareBuffer here (%s).",
             a4 ? a4->detail : "A4 did not run");
   }
   else if (a_no)
   {
      say("verdict     : A FAIL - the vendor ICD refuses (or garbles) a linear, CPU-written AHB as a sampled image. "
          "%s.", b_half);
      if (b_ok && b_cross)
         say("              Next: design B (Vulkan-allocated linear buffer, exported OPAQUE_FD, imported by zink) "
             "instead of design A, and keep C (copy import) for fds the table does not know.");
      else if (b_ok)
         say("              B only works within one VkDevice, which zink is not: design C (mmap, copy into a normal "
             "image) is the only vendor-path answer.");
      else
         say("              Neither A nor B: only design C (copy import in zink) can work on the vendor path.");
      if (control_ok == 0)
         say("              Caveat: the control (sampling an ordinary linear image) failed too, so the probe's own "
             "compute dispatch is a suspect - rerun with AHB_PROBE_NO_LAYER=1 before concluding anything about the AHB.");
   }
   else
   {
      say("verdict     : A was not exercised in this session (%s), so only B answers it: %s. Rerun from the desktop "
          "terminal of the vendor session for the AHB half.", whole_a ? whole_a->detail : "no AHB case", b_half);
      say("              Measured here: %s", driver_label(&g.props, &g.driver));
   }

   vkDestroyCommandPool(g.device, g.pool, NULL);
   vkDestroyDevice(g.device, NULL);
   vkDestroyInstance(instance, NULL);
   if (!is_vendor_driver(&g.props, &g.driver))
      return 3; /* nothing above describes the vendor path */
   return failures ? 2 : 0;
}
