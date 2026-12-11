/* The dedicated-allocation contract an AHardwareBuffer buffer carries, and what the driver does when a
 * client does not honour it (round 133).
 *
 * The placed layer (linux/vendor-wsi/placed/) gives DXVK's buffers an AHardwareBuffer: l_CreateBuffer adds
 * a VkExternalMemoryBufferCreateInfo with the AHB handle type, so the driver reports the buffer as an
 * external-memory buffer, and adjust_req() narrows its memory types to the ones the AHB reports. The
 * memory the app then allocates is an import of an AHB with no VkMemoryDedicatedAllocateInfo - DXVK
 * suballocates, so one allocation holds many buffers at different offsets. Khronos validation says that
 * is VUID-vkBindBufferMemory-buffer-01444: the buffer reports requiresDedicatedAllocation=VK_TRUE and the
 * memory was not allocated dedicated to it.
 *
 * Three questions, asked of the vendor driver with no Wine and no game:
 *
 *   1. properties  For the usages DXVK uses, what does vkGetPhysicalDeviceExternalBufferProperties say
 *                  about an AHB external buffer (exportable? importable? dedicated-only?), and what does
 *                  the object itself report (requires/prefersDedicatedAllocation, memoryTypeBits) when it
 *                  is created with the AHB handle type and when it is not? Two buffers, same usage: the
 *                  difference is the contract the layer creates.
 *   2. ext         An AHB imported as VkDeviceMemory without dedicated info, N buffers created the way the
 *                  layer creates them (AHB handle type), bound at different non-zero offsets. The GPU
 *                  writes a distinct pattern into each half by vkCmdFillBuffer and half by a compute
 *                  shader's storage write; every byte is read back twice - through a placed-style CPU
 *                  alias (the blob's dma-buf mmapped, as the layer maps it) and through vkMapMemory.
 *   3. plain       The same, with buffers created without the AHB handle type: is the memory legal for
 *                  them, does the driver accept the bind, is the data correct?
 *
 * What the spec says about 3, because it decides the fix: VUID-VkBindBufferMemoryInfo-memory-02985 exempts
 * a memory import that *is* VkImportAndroidHardwareBufferInfoANDROID with a non-NULL buffer from the rule
 * that the buffer had to be created with the imported handle type. So a plain buffer in AHB-imported
 * memory is legal as long as the data is right, and a buffer that is not external reports no dedicated
 * requirement - which is the contract DXVK's allocator can honour.
 *
 *   ./ahb-dedicated-probe                  every size, every AHB memory type, all three parts
 *   ./ahb-dedicated-probe --sizes 65536,1048576,67108864
 *   ./ahb-dedicated-probe --type 1         one memory type
 *   ./ahb-dedicated-probe --buffers 6      more buffers per allocation
 *   ./ahb-dedicated-probe --only ext|plain|props
 *
 * Runs in a vendor session's environment over ssh (VK_DRIVER_FILES, the Android tree for libhybris), no
 * display. Prints STEP lines and a verdict; exit 0 only if every comparison held.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <ucontext.h>
#include <unistd.h>
#include <vulkan/vulkan.h>
#include <vulkan/vulkan_android.h>

static int failures;
static uint32_t buffers_arg = 4;
static int type_arg = -1;
static const char *only_arg;
static VkDeviceSize sizes[16] = {64u << 10, 1u << 20, 4u << 20, 16u << 20, 64u << 20};
static uint32_t n_sizes = 5;
static int verbosity = 1;

static void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void say(const char *fmt, ...)
{
   va_list ap;
   va_start(ap, fmt);
   fputs("    ", stdout);
   vprintf(fmt, ap);
   putchar('\n');
   fflush(stdout);
   va_end(ap);
}

static void step(const char *name, bool ok, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
static void step(const char *name, bool ok, const char *fmt, ...)
{
   va_list ap;
   va_start(ap, fmt);
   printf("%s STEP %-8s %s ", ok ? "" : "FAIL", name, ok ? "ok  " : "FAIL");
   vprintf(fmt, ap);
   putchar('\n');
   fflush(stdout);
   va_end(ap);
   if (!ok)
      failures++;
}

static const char *vresult(VkResult r)
{
   static char buf[48];
   switch (r) {
   case VK_SUCCESS: return "VK_SUCCESS";
   case VK_ERROR_OUT_OF_HOST_MEMORY: return "VK_ERROR_OUT_OF_HOST_MEMORY";
   case VK_ERROR_OUT_OF_DEVICE_MEMORY: return "VK_ERROR_OUT_OF_DEVICE_MEMORY";
   case VK_ERROR_INITIALIZATION_FAILED: return "VK_ERROR_INITIALIZATION_FAILED";
   case VK_ERROR_DEVICE_LOST: return "VK_ERROR_DEVICE_LOST";
   case VK_ERROR_MEMORY_MAP_FAILED: return "VK_ERROR_MEMORY_MAP_FAILED";
   case VK_ERROR_INVALID_EXTERNAL_HANDLE: return "VK_ERROR_INVALID_EXTERNAL_HANDLE";
   case VK_ERROR_FEATURE_NOT_PRESENT: return "VK_ERROR_FEATURE_NOT_PRESENT";
   case VK_ERROR_INCOMPATIBLE_DRIVER: return "VK_ERROR_INCOMPATIBLE_DRIVER";
   case VK_ERROR_EXTENSION_NOT_PRESENT: return "VK_ERROR_EXTENSION_NOT_PRESENT";
   case VK_ERROR_FORMAT_NOT_SUPPORTED: return "VK_ERROR_FORMAT_NOT_SUPPORTED";
   case VK_INCOMPLETE: return "VK_INCOMPLETE";
   default: break;
   }
   snprintf(buf, sizeof buf, "VkResult %d", (int)r);
   return buf;
}

static const char *prop_name(uint32_t flags)
{
   static char buf[160];
   buf[0] = 0;
#define ADD(f) if (flags & VK_MEMORY_PROPERTY_##f##_BIT) strcat(buf, #f " ")
   ADD(DEVICE_LOCAL);
   ADD(HOST_VISIBLE);
   ADD(HOST_COHERENT);
   ADD(HOST_CACHED);
   ADD(LAZILY_ALLOCATED);
   ADD(PROTECTED);
#undef ADD
   return buf;
}

static const char *ext_features(uint32_t f)
{
   static char buf[128];
   buf[0] = 0;
#define ADD(x) if (f & VK_EXTERNAL_MEMORY_FEATURE_##x##_BIT) strcat(buf, #x " ")
   ADD(EXPORTABLE);
   ADD(IMPORTABLE);
   ADD(DEDICATED_ONLY);
#undef ADD
   return buf[0] ? buf : "none";
}

/* ---- the AHardwareBuffer API, resolved the way the layer resolves it: through libhybris, because this is */
/* a glibc process on the guest and the vendor's libnativewindow is bionic's. -------------------------------- */
struct blob_desc {
   uint32_t width, height, layers, format;
   uint64_t usage;
   uint32_t stride, reserved;
   uint64_t reserved2;
};
struct native_handle_view {
   int version, num_fds, num_ints, data[];
};

static int (*blob_alloc)(const struct blob_desc *, struct AHardwareBuffer **);
static void (*blob_release)(struct AHardwareBuffer *);
static const struct native_handle_view *(*blob_handle)(const struct AHardwareBuffer *);

static bool load_blob_api(void)
{
   if (blob_alloc)
      return true;
   if (access("/system/lib64/libnativewindow.so", R_OK)) {
      step("blob", false, "no /system/lib64/libnativewindow.so: not a vendor session");
      return false;
   }
   void *bridge = dlopen("libhybris-common.so.1", RTLD_LOCAL | RTLD_NOW);
   if (!bridge) {
      step("blob", false, "dlopen libhybris-common.so.1: %s", dlerror());
      return false;
   }
   void *(*op)(const char *, int) = dlsym(bridge, "hybris_dlopen");
   void *(*sym)(void *, const char *) = dlsym(bridge, "hybris_dlsym");
   void *lib = op && sym ? op("/system/lib64/libnativewindow.so", RTLD_NOW) : NULL;
   if (!lib) {
      step("blob", false, "hybris_dlopen libnativewindow.so failed");
      return false;
   }
   blob_alloc = sym(lib, "AHardwareBuffer_allocate");
   blob_release = sym(lib, "AHardwareBuffer_release");
   blob_handle = sym(lib, "AHardwareBuffer_getNativeHandle");
   bool ok = blob_alloc && blob_release && blob_handle;
   step("blob", ok, "AHardwareBuffer_allocate=%p release=%p getNativeHandle=%p", (void *)blob_alloc,
        (void *)blob_release, (void *)blob_handle);
   return ok;
}

/* The descriptor the layer uses for a byte-sized blob: a 1-D BLOB the GPU may use as a data buffer and the
 * CPU may read and write. Same numbers as placed/ahb.inc, so the probe asks about the driver object the
 * layer actually makes. */
static struct AHardwareBuffer *make_blob(VkDeviceSize size)
{
   if (!size || size > UINT32_MAX)
      return NULL;
   struct blob_desc desc = {size, 1, 1, 0x21, 0x1000000 | 3 | 0x30, 0, 0, 0};
   struct AHardwareBuffer *blob = NULL;
   if (blob_alloc(&desc, &blob))
      return NULL;
   return blob;
}

/* ---- device --------------------------------------------------------------------------------------------- */
/* the compute shader: words[start + i] = seed ^ (i * 2654435761), the second half of every buffer */
static const uint32_t kStore[] = {
   0x07230203, 0x00010300, 0x0008000b, 0x0000002a, 0x00000000, 0x00020011,
   0x00000001, 0x0006000b, 0x00000001, 0x4c534c47, 0x6474732e, 0x3035342e,
   0x00000000, 0x0003000e, 0x00000000, 0x00000001, 0x0006000f, 0x00000005,
   0x00000004, 0x6e69616d, 0x00000000, 0x00000013, 0x00060010, 0x00000004,
   0x00000011, 0x00000040, 0x00000001, 0x00000001, 0x00030003, 0x00000002,
   0x000001c2, 0x00040005, 0x00000004, 0x6e69616d, 0x00000000, 0x00030005,
   0x00000008, 0x00000069, 0x00030005, 0x00000009, 0x00000050, 0x00050006,
   0x00000009, 0x00000000, 0x64656573, 0x00000000, 0x00050006, 0x00000009,
   0x00000001, 0x72617473, 0x00000074, 0x00030005, 0x0000000b, 0x00000070,
   0x00080005, 0x00000013, 0x475f6c67, 0x61626f6c, 0x766e496c, 0x7461636f,
   0x496e6f69, 0x00000044, 0x00030005, 0x0000001a, 0x00000042, 0x00050006,
   0x0000001a, 0x00000000, 0x64726f77, 0x00000073, 0x00030005, 0x0000001c,
   0x00000062, 0x00030047, 0x00000009, 0x00000002, 0x00050048, 0x00000009,
   0x00000000, 0x00000023, 0x00000000, 0x00050048, 0x00000009, 0x00000001,
   0x00000023, 0x00000004, 0x00040047, 0x00000013, 0x0000000b, 0x0000001c,
   0x00040047, 0x00000019, 0x00000006, 0x00000004, 0x00030047, 0x0000001a,
   0x00000002, 0x00050048, 0x0000001a, 0x00000000, 0x00000023, 0x00000000,
   0x00040047, 0x0000001c, 0x00000021, 0x00000000, 0x00040047, 0x0000001c,
   0x00000022, 0x00000000, 0x00040047, 0x00000029, 0x0000000b, 0x00000019,
   0x00020013, 0x00000002, 0x00030021, 0x00000003, 0x00000002, 0x00040015,
   0x00000006, 0x00000020, 0x00000000, 0x00040020, 0x00000007, 0x00000007,
   0x00000006, 0x0004001e, 0x00000009, 0x00000006, 0x00000006, 0x00040020,
   0x0000000a, 0x00000009, 0x00000009, 0x0004003b, 0x0000000a, 0x0000000b,
   0x00000009, 0x00040015, 0x0000000c, 0x00000020, 0x00000001, 0x0004002b,
   0x0000000c, 0x0000000d, 0x00000001, 0x00040020, 0x0000000e, 0x00000009,
   0x00000006, 0x00040017, 0x00000011, 0x00000006, 0x00000003, 0x00040020,
   0x00000012, 0x00000001, 0x00000011, 0x0004003b, 0x00000012, 0x00000013,
   0x00000001, 0x0004002b, 0x00000006, 0x00000014, 0x00000000, 0x00040020,
   0x00000015, 0x00000001, 0x00000006, 0x0003001d, 0x00000019, 0x00000006,
   0x0003001e, 0x0000001a, 0x00000019, 0x00040020, 0x0000001b, 0x0000000c,
   0x0000001a, 0x0004003b, 0x0000001b, 0x0000001c, 0x0000000c, 0x0004002b,
   0x0000000c, 0x0000001d, 0x00000000, 0x0004002b, 0x00000006, 0x00000022,
   0x9e3779b1, 0x00040020, 0x00000025, 0x0000000c, 0x00000006, 0x0004002b,
   0x00000006, 0x00000027, 0x00000040, 0x0004002b, 0x00000006, 0x00000028,
   0x00000001, 0x0006002c, 0x00000011, 0x00000029, 0x00000027, 0x00000028,
   0x00000028, 0x00050036, 0x00000002, 0x00000004, 0x00000000, 0x00000003,
   0x000200f8, 0x00000005, 0x0004003b, 0x00000007, 0x00000008, 0x00000007,
   0x00050041, 0x0000000e, 0x0000000f, 0x0000000b, 0x0000000d, 0x0004003d,
   0x00000006, 0x00000010, 0x0000000f, 0x00050041, 0x00000015, 0x00000016,
   0x00000013, 0x00000014, 0x0004003d, 0x00000006, 0x00000017, 0x00000016,
   0x00050080, 0x00000006, 0x00000018, 0x00000010, 0x00000017, 0x0003003e,
   0x00000008, 0x00000018, 0x0004003d, 0x00000006, 0x0000001e, 0x00000008,
   0x00050041, 0x0000000e, 0x0000001f, 0x0000000b, 0x0000001d, 0x0004003d,
   0x00000006, 0x00000020, 0x0000001f, 0x0004003d, 0x00000006, 0x00000021,
   0x00000008, 0x00050084, 0x00000006, 0x00000023, 0x00000021, 0x00000022,
   0x000500c6, 0x00000006, 0x00000024, 0x00000020, 0x00000023, 0x00060041,
   0x00000025, 0x00000026, 0x0000001c, 0x0000001d, 0x0000001e, 0x0003003e,
   0x00000026, 0x00000024, 0x000100fd, 0x00010038,
};

struct gpu {
   VkInstance instance;
   VkPhysicalDevice physical;
   VkDevice device;
   VkQueue queue;
   uint32_t family;
   VkCommandPool pool;
   VkDescriptorSetLayout set_layout;
   VkPipelineLayout pipe_layout;
   VkPipeline pipeline;
   VkDescriptorPool dpool;
   VkPhysicalDeviceMemoryProperties mem;
};

static bool make_instance(struct gpu *g)
{
   VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
                            .pApplicationName = "xdesx-ahb-dedicated-probe",
                            .pEngineName = "ahb-dedicated-probe",
                            .apiVersion = VK_API_VERSION_1_2};
   VkInstanceCreateInfo info = {.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app};
   VkResult r = vkCreateInstance(&info, NULL, &g->instance);
   if (r != VK_SUCCESS) {
      step("instance", false, "vkCreateInstance: %s", vresult(r));
      return false;
   }
   uint32_t count = 0;
   r = vkEnumeratePhysicalDevices(g->instance, &count, NULL);
   if (r != VK_SUCCESS || !count) {
      step("device", false, "vkEnumeratePhysicalDevices: %s, %u devices", vresult(r), count);
      return false;
   }
   VkPhysicalDevice *gpus = calloc(count, sizeof *gpus);
   vkEnumeratePhysicalDevices(g->instance, &count, gpus);
   g->physical = gpus[0];
   free(gpus);
   VkPhysicalDeviceProperties props;
   vkGetPhysicalDeviceProperties(g->physical, &props);
   VkPhysicalDeviceDriverProperties drv = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
   VkPhysicalDeviceProperties2 p2 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &drv};
   vkGetPhysicalDeviceProperties2(g->physical, &p2);
   step("device", true, "%s, api %u.%u.%u driverID=%u (%s)", props.deviceName,
        VK_API_VERSION_MAJOR(props.apiVersion), VK_API_VERSION_MINOR(props.apiVersion),
        VK_API_VERSION_PATCH(props.apiVersion), drv.driverID, drv.driverName);
   return true;
}

static bool ext_offered(VkPhysicalDevice p, const char *name)
{
   uint32_t n = 0;
   vkEnumerateDeviceExtensionProperties(p, NULL, &n, NULL);
   VkExtensionProperties *e = calloc(n ? n : 1, sizeof *e);
   vkEnumerateDeviceExtensionProperties(p, NULL, &n, e);
   bool have = false;
   for (uint32_t i = 0; i < n; i++)
      if (!strcmp(e[i].extensionName, name))
         have = true;
   free(e);
   return have;
}

static bool make_device(struct gpu *g)
{
   if (!ext_offered(g->physical, VK_ANDROID_EXTERNAL_MEMORY_ANDROID_HARDWARE_BUFFER_EXTENSION_NAME)) {
      step("device", false, "%s not offered", VK_ANDROID_EXTERNAL_MEMORY_ANDROID_HARDWARE_BUFFER_EXTENSION_NAME);
      return false;
   }
   uint32_t families = 0;
   vkGetPhysicalDeviceQueueFamilyProperties(g->physical, &families, NULL);
   VkQueueFamilyProperties *q = calloc(families, sizeof *q);
   vkGetPhysicalDeviceQueueFamilyProperties(g->physical, &families, q);
   bool found = false;
   for (uint32_t i = 0; i < families && !found; i++)
      if ((q[i].queueFlags & VK_QUEUE_COMPUTE_BIT) && (q[i].queueFlags & VK_QUEUE_TRANSFER_BIT)) {
         g->family = i;
         found = true;
      }
   free(q);
   if (!found) {
      step("queue", false, "no compute+transfer queue family");
      return false;
   }
   const char *enable[] = {VK_ANDROID_EXTERNAL_MEMORY_ANDROID_HARDWARE_BUFFER_EXTENSION_NAME};
   float priority = 1.0f;
   VkDeviceQueueCreateInfo qi = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
                                 .queueFamilyIndex = g->family,
                                 .queueCount = 1,
                                 .pQueuePriorities = &priority};
   VkDeviceCreateInfo info = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
                              .queueCreateInfoCount = 1,
                              .pQueueCreateInfos = &qi,
                              .enabledExtensionCount = 1,
                              .ppEnabledExtensionNames = enable};
   VkResult r = vkCreateDevice(g->physical, &info, NULL, &g->device);
   if (r != VK_SUCCESS) {
      step("device", false, "vkCreateDevice: %s", vresult(r));
      return false;
   }
   vkGetDeviceQueue(g->device, g->family, 0, &g->queue);
   VkCommandPoolCreateInfo pi = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
                                 .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
                                 .queueFamilyIndex = g->family};
   vkCreateCommandPool(g->device, &pi, NULL, &g->pool);
   vkGetPhysicalDeviceMemoryProperties(g->physical, &g->mem);
   say("memory      %u types:", g->mem.memoryTypeCount);
   for (uint32_t i = 0; i < g->mem.memoryTypeCount; i++)
      say("            %u heap %u %s", i, g->mem.memoryTypes[i].heapIndex,
          prop_name(g->mem.memoryTypes[i].propertyFlags));

   /* the compute pipeline the second half of every buffer is written by */
   VkDescriptorSetLayoutBinding binding = {.binding = 0,
                                           .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                                           .descriptorCount = 1,
                                           .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT};
   VkDescriptorSetLayoutCreateInfo li = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                         .bindingCount = 1,
                                         .pBindings = &binding};
   r = vkCreateDescriptorSetLayout(g->device, &li, NULL, &g->set_layout);
   VkPushConstantRange range = {.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT, .offset = 0, .size = 8};
   VkPipelineLayoutCreateInfo pli = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                     .setLayoutCount = 1,
                                     .pSetLayouts = &g->set_layout,
                                     .pushConstantRangeCount = 1,
                                     .pPushConstantRanges = &range};
   r = vkCreatePipelineLayout(g->device, &pli, NULL, &g->pipe_layout);
   if (r != VK_SUCCESS)
      return false;
   VkShaderModuleCreateInfo si = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
                                  .codeSize = sizeof kStore,
                                  .pCode = kStore};
   VkShaderModule module;
   r = vkCreateShaderModule(g->device, &si, NULL, &module);
   if (r != VK_SUCCESS) {
      step("shader", false, "vkCreateShaderModule: %s", vresult(r));
      return false;
   }
   VkComputePipelineCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
                                     .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                                               .stage = VK_SHADER_STAGE_COMPUTE_BIT,
                                               .module = module,
                                               .pName = "main"},
                                     .layout = g->pipe_layout};
   r = vkCreateComputePipelines(g->device, VK_NULL_HANDLE, 1, &ci, NULL, &g->pipeline);
   vkDestroyShaderModule(g->device, module, NULL);
   if (r != VK_SUCCESS) {
      step("pipeline", false, "vkCreateComputePipelines: %s", vresult(r));
      return false;
   }
   VkDescriptorPoolSize ps = {.type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .descriptorCount = 64};
   VkDescriptorPoolCreateInfo dpi = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
                                     .flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT,
                                     .maxSets = 64,
                                     .poolSizeCount = 1,
                                     .pPoolSizes = &ps};
   r = vkCreateDescriptorPool(g->device, &dpi, NULL, &g->dpool);
   step("pipeline", r == VK_SUCCESS, "storage-buffer compute pipeline: %s", vresult(r));
   return r == VK_SUCCESS;
}

/* ---- part 1: what the driver reports, per usage ---------------------------------------------------------- */
struct usage_case {
   const char *name;
   VkBufferUsageFlags usage;
};
static const struct usage_case usages[] = {
    {"src", VK_BUFFER_USAGE_TRANSFER_SRC_BIT},
    {"dst", VK_BUFFER_USAGE_TRANSFER_DST_BIT},
    {"staging", VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT},
    {"vbo", VK_BUFFER_USAGE_VERTEX_BUFFER_BIT},
    {"ibo", VK_BUFFER_USAGE_INDEX_BUFFER_BIT},
    {"vb-ib", VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT},
    {"vb-ib-dst", VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT |
                      VK_BUFFER_USAGE_TRANSFER_DST_BIT},
    {"ubo", VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT},
    {"ubo-dst", VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT},
    {"ssbo", VK_BUFFER_USAGE_STORAGE_BUFFER_BIT},
    {"ssbo-dst", VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT},
    {"indirect", VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT},
    {"ssbo-ind", VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT},
    /* DXVK's unified/generic buffer and the dxvk-mixed one its allocator creates for small stores */
    {"unified", VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT |
                    VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                    VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT},
    {"generic", VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT |
                    VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT |
                    VK_BUFFER_USAGE_INDEX_BUFFER_BIT},
};

/* One buffer created with and without the AHB handle type, same usage; the difference between the two
 * requirement sets is the contract the layer adds. Returns the external one's dedicated values. */
static void usage_row(struct gpu *g, const struct usage_case *u)
{
   PFN_vkGetPhysicalDeviceExternalBufferProperties query =
       (PFN_vkGetPhysicalDeviceExternalBufferProperties)vkGetInstanceProcAddr(
           g->instance, "vkGetPhysicalDeviceExternalBufferProperties");
   VkPhysicalDeviceExternalBufferInfo bi = {
       .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_BUFFER_INFO,
       .flags = 0,
       .usage = u->usage,
       .handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID};
   VkExternalBufferProperties bp = {.sType = VK_STRUCTURE_TYPE_EXTERNAL_BUFFER_PROPERTIES};
   query(g->physical, &bi, &bp);
   VkExternalMemoryProperties p = bp.externalMemoryProperties;

   /* the same descriptor twice: as the layer makes it, and as DXVK asks for it */
   VkExternalMemoryBufferCreateInfo ext = {
       .sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO,
       .handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID};
   char e_ded[24] = "-", p_ded[24] = "-";
   uint32_t e_types = 0, p_types = 0;
   VkResult e_res = VK_ERROR_INITIALIZATION_FAILED, p_res = VK_ERROR_INITIALIZATION_FAILED;
   for (int mode = 0; mode < 2; mode++) {
      VkBufferCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
                               .pNext = mode ? &ext : NULL,
                               .size = 64u << 10,
                               .usage = u->usage,
                               .sharingMode = VK_SHARING_MODE_EXCLUSIVE};
      VkBuffer b = VK_NULL_HANDLE;
      VkResult r = vkCreateBuffer(g->device, &ci, NULL, &b);
      char *dst = mode ? e_ded : p_ded;
      uint32_t *types = mode ? &e_types : &p_types;
      if (mode)
         e_res = r;
      else
         p_res = r;
      if (r != VK_SUCCESS)
         continue;
      VkMemoryDedicatedRequirements ded = {.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_REQUIREMENTS};
      VkMemoryRequirements2 mr = {.sType = VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2, .pNext = &ded};
      VkBufferMemoryRequirementsInfo2 ri = {.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_REQUIREMENTS_INFO_2,
                                            .buffer = b};
      vkGetBufferMemoryRequirements2(g->device, &ri, &mr);
      snprintf(dst, 24, "%u/%u", ded.requiresDedicatedAllocation, ded.prefersDedicatedAllocation);
      *types = mr.memoryRequirements.memoryTypeBits;
      vkDestroyBuffer(g->device, b, NULL);
   }
   bool same = !strcmp(e_ded, p_ded) && e_types == p_types;
   printf("    %-10s compat=%08x %-34s | with AHB: %-26s ded=%-5s types=%08x | without: %-26s ded=%-5s "
          "types=%08x%s\n",
          u->name, p.compatibleHandleTypes, ext_features(p.externalMemoryFeatures), vresult(e_res), e_ded,
          e_types, vresult(p_res), p_ded, p_types,
          same ? "" : "  <-- the AHB handle type changes this buffer's contract");
   /* the difference is the measurement, not a failure: every usage differs, and that is the finding */
}

static void part_props(struct gpu *g)
{
   printf("    usage      AHB external-buffer properties        | created WITH the AHB handle type     | "
          "created WITHOUT it\n");
   for (size_t i = 0; i < sizeof usages / sizeof *usages; i++)
      usage_row(g, &usages[i]);
   putchar('\n');
   fflush(stdout);
}

/* ---- parts 2 and 3: bind N buffers into one imported AHB, write, read back -------------------------------- */

struct region {
   VkBuffer buffer;
   VkDeviceSize offset, size;
   uint32_t fill; /* the 32-bit pattern vkCmdFillBuffer puts in the first half */
   uint32_t seed; /* the compute shader's seed for the second half             */
   uint32_t types; /* memoryTypeBits the driver reported for it                  */
   unsigned requires_dedicated : 1, prefers_dedicated : 1;
   VkResult bound;
};

/* The dma-buf behind an AHB, found the way the layer finds it: map the imported memory, look up which
 * range of /proc/self/maps the driver's pointer is in, and match that inode against the AHB's own fds. */
static int dma_fd(const struct AHardwareBuffer *blob, const void *native, VkDeviceSize need)
{
   const struct native_handle_view *handle = blob_handle(blob);
   if (!handle || !native)
      return -1;
   FILE *maps = fopen("/proc/self/maps", "r");
   if (!maps)
      return -1;
   char line[1024];
   unsigned long lo, hi, inode;
   unsigned maj, min;
   int found = -1;
   while (fgets(line, sizeof line, maps)) {
      if (sscanf(line, "%lx-%lx %*s %*x %x:%x %lu", &lo, &hi, &maj, &min, &inode) != 5)
         continue;
      if ((uintptr_t)native < lo || (uintptr_t)native >= hi)
         continue;
      for (int k = 0; handle && k < handle->num_fds; k++) {
         struct stat st;
         if (!fstat(handle->data[k], &st) && inode && st.st_ino == inode &&
             st.st_dev == makedev(maj, min) && (uint64_t)st.st_size >= need) {
            found = fcntl(handle->data[k], F_DUPFD_CLOEXEC, 0);
            break;
         }
      }
      break;
   }
   fclose(maps);
   return found;
}

/* Wine's shape: reserve below 4 GiB, then mmap the dma-buf there. The layer does this behind
 * vkMapMemory2 + VK_MEMORY_MAP_PLACED_BIT_EXT; here it is explicit, so the bytes are read through exactly
 * the mapping the layer would hand Wine. */
static void *alias_map(int fd, VkDeviceSize size, VkDeviceSize *at)
{
   for (uintptr_t hint = 0x10000000; hint < 0x30000000ull; hint += 0x01000000) {
      void *p = mmap((void *)hint, size, PROT_READ | PROT_WRITE,
                     MAP_SHARED | MAP_FIXED_NOREPLACE, fd, 0);
      if (p == MAP_FAILED)
         continue;
      if ((uintptr_t)p >= 0x10000000ull && (uintptr_t)p + size <= 0x100000000ull) {
         *at = (VkDeviceSize)(uintptr_t)p;
         return p;
      }
      munmap(p, size);
   }
   void *p = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
   if (p == MAP_FAILED)
      return NULL;
   *at = (VkDeviceSize)(uintptr_t)p;
   return p;
}

/* Every byte of every buffer, twice: the fill-written first half and the compute-written second half. */
static uint32_t verify(const char *what, const void *base, const struct region *r, uint32_t n,
                       VkDeviceSize memory_offset)
{
   const uint32_t *base_words = base;
   uint32_t bad = 0;
   VkDeviceSize first_bad = ~(VkDeviceSize)0;
   for (uint32_t i = 0; i < n; i++) {
      VkDeviceSize half = r[i].size / 2, half_words = half / 4;
      const uint32_t *buf = base_words + (r[i].offset + memory_offset) / 4;
      for (VkDeviceSize w = 0; w < half_words; w++)
         if (buf[w] != r[i].fill && bad++ == 0)
            first_bad = r[i].offset + w * 4;
      for (VkDeviceSize w = half_words; w < r[i].size / 4; w++) {
         uint32_t want = r[i].seed ^ (uint32_t)(w * 2654435761u);
         if (buf[w] != want && bad++ == 0)
            first_bad = r[i].offset + w * 4;
      }
   }
   if (bad)
      say("%s: %u bad words, first at memory offset %llu", what, bad, (unsigned long long)first_bad);
   return bad;
}

struct case_result {
   bool imported, host_visible;
   unsigned alias_ok : 1, map_ok : 1, copy_ok : 1;
   uint32_t bad_alias, bad_map, bad_copy;
   VkDeviceSize memory_size;
   char bind[64];
   char ded[64];
   char types[96];
};

/* One measured case: @blob_size bytes of AHB, @n buffers of the given shape, @type the memory type of the
 * import. @dedicated asks for the memory to be allocated dedicated to the first buffer (the shape the
 * driver's own contract would be honoured in). */
static bool run_case(struct gpu *g, const char *label, int mode, int dedicated, VkDeviceSize blob_size,
                     uint32_t type, struct case_result *out)
{
   memset(out, 0, sizeof *out);
   struct AHardwareBuffer *blob = make_blob(blob_size);
   if (!blob) {
      step(label, false, "AHardwareBuffer_allocate(%llu) failed", (unsigned long long)blob_size);
      return false;
   }
   PFN_vkGetAndroidHardwareBufferPropertiesANDROID props_fn =
       (PFN_vkGetAndroidHardwareBufferPropertiesANDROID)vkGetDeviceProcAddr(
           g->device, "vkGetAndroidHardwareBufferPropertiesANDROID");
   VkAndroidHardwareBufferPropertiesANDROID props = {
       .sType = VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_PROPERTIES_ANDROID};
   VkResult r = props_fn(g->device, blob, &props);
   if (r != VK_SUCCESS) {
      step(label, false, "vkGetAndroidHardwareBufferPropertiesANDROID: %s", vresult(r));
      blob_release(blob);
      return false;
   }
   out->memory_size = props.allocationSize;
   VkDeviceSize A = props.allocationSize;

   /* the buffers, their requirements, and the offsets the suballocator would use */
   uint32_t n = dedicated ? 1 : buffers_arg;
   struct region reg[16];
   VkDeviceSize buf_size = (A / (VkDeviceSize)(2 * n)) & ~(VkDeviceSize)7;
   if (buf_size < 4096)
      buf_size = (A / 8) & ~(VkDeviceSize)7;
   if (buf_size < 256) {
      step(label, false, "allocation %llu too small for %u buffers", (unsigned long long)A, n);
      blob_release(blob);
      return false;
   }
   VkExternalMemoryBufferCreateInfo ext = {
       .sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO,
       .handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID};
   VkBufferCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
                            .pNext = mode ? &ext : NULL,
                            .size = buf_size,
                            .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                                     VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT |
                                     VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                            .sharingMode = VK_SHARING_MODE_EXCLUSIVE};
   VkDeviceSize max_align = 1;
   for (uint32_t i = 0; i < n; i++) {
      memset(&reg[i], 0, sizeof reg[i]);
      r = vkCreateBuffer(g->device, &ci, NULL, &reg[i].buffer);
      if (r != VK_SUCCESS) {
         step(label, false, "vkCreateBuffer %u: %s", i, vresult(r));
         for (uint32_t k = 0; k < i; k++)
            vkDestroyBuffer(g->device, reg[k].buffer, NULL);
         blob_release(blob);
         return false;
      }
      VkMemoryDedicatedRequirements ded = {.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_REQUIREMENTS};
      VkMemoryRequirements2 mr = {.sType = VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2, .pNext = &ded};
      VkBufferMemoryRequirementsInfo2 ri = {.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_REQUIREMENTS_INFO_2,
                                            .buffer = reg[i].buffer};
      vkGetBufferMemoryRequirements2(g->device, &ri, &mr);
      reg[i].size = buf_size;
      reg[i].types = mr.memoryRequirements.memoryTypeBits;
      reg[i].requires_dedicated = ded.requiresDedicatedAllocation == VK_TRUE;
      reg[i].prefers_dedicated = ded.prefersDedicatedAllocation == VK_TRUE;
      if (mr.memoryRequirements.alignment > max_align)
         max_align = mr.memoryRequirements.alignment;
      if (mr.memoryRequirements.size > buf_size)
         buf_size = mr.memoryRequirements.size; /* the requirement is the driver's, not ours */
   }
   VkDeviceSize stride = (buf_size * 2 + max_align - 1) & ~(max_align - 1);
   for (uint32_t i = 0; i < n; i++) {
      reg[i].size = buf_size;
      reg[i].offset = i * stride;
      reg[i].fill = 0xa5000000u | (i << 8) | 0x11;
      reg[i].seed = 0xb0000000u + i * 0x101;
   }
   uint32_t req_set = 0, ded_set = 0;
   for (uint32_t i = 0; i < n; i++) {
      req_set |= reg[i].types;
      ded_set |= reg[i].requires_dedicated ? 1u : 0;
   }
   snprintf(out->types, sizeof out->types, "req=%08x%s", req_set,
            (req_set & (1u << type)) ? " (has type)" : " (NO type)");
   snprintf(out->ded, sizeof out->ded, "ded=%s", ded_set ? "required" : "none");

   /* the import: an AHB as memory, the way the layer does it - VkImportAndroidHardwareBufferInfoANDROID
    * and, unless the caller asked for the legal shape, no VkMemoryDedicatedAllocateInfo */
   VkImportAndroidHardwareBufferInfoANDROID imp = {
       .sType = VK_STRUCTURE_TYPE_IMPORT_ANDROID_HARDWARE_BUFFER_INFO_ANDROID, .buffer = blob};
   VkMemoryDedicatedAllocateInfo ded_info = {.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO,
                                             .buffer = reg[0].buffer};
   VkMemoryAllocateInfo ai = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
                              .pNext = &imp,
                              .allocationSize = props.allocationSize,
                              .memoryTypeIndex = type};
   if (dedicated) {
      ded_info.pNext = &imp;
      ai.pNext = &ded_info;
   }
   VkDeviceMemory memory = VK_NULL_HANDLE;
   r = vkAllocateMemory(g->device, &ai, NULL, &memory);
   if (r != VK_SUCCESS) {
      step(label, false, "vkAllocateMemory import type %u%s: %s", type,
           dedicated ? " dedicated" : "", vresult(r));
      for (uint32_t i = 0; i < n; i++)
         vkDestroyBuffer(g->device, reg[i].buffer, NULL);
      blob_release(blob);
      return false;
   }
   out->imported = true;

   uint32_t bad_bind = 0;
   size_t at = 0;
   for (uint32_t i = 0; i < n; i++) {
      reg[i].bound = vkBindBufferMemory(g->device, reg[i].buffer, memory, reg[i].offset);
      if (reg[i].bound != VK_SUCCESS)
         bad_bind++;
      at += (size_t)snprintf(out->bind + at, sizeof out->bind - at, "%s%llu", i ? "/" : "",
                             (unsigned long long)reg[i].offset);
   }
   if (bad_bind) {
      char detail[128] = "";
      for (uint32_t i = 0; i < n; i++)
         if (reg[i].bound != VK_SUCCESS) {
            snprintf(detail, sizeof detail, " #%u=%s", i, vresult(reg[i].bound));
            break;
         }
      step(label, false, "%s bind into the import failed%s", out->bind, detail);
      vkFreeMemory(g->device, memory, NULL);
      for (uint32_t i = 0; i < n; i++)
         vkDestroyBuffer(g->device, reg[i].buffer, NULL);
      blob_release(blob);
      return false;
   }

   /* The readback the GPU path needs whatever the memory type is: every buffer copied by the GPU into a
    * staging buffer the driver allocated itself, which is the copy a game makes when it has to know. The
    * two CPU views (vkMapMemory, the dma-buf alias) are measured on top of it. */
   VkDeviceSize staging_off[16], staging_size = 0;
   for (uint32_t i = 0; i < n; i++) {
      staging_off[i] = staging_size;
      staging_size += (buf_size + 3) & ~(VkDeviceSize)3;
   }
   VkBufferCreateInfo sci = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
                             .size = staging_size,
                             .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                             .sharingMode = VK_SHARING_MODE_EXCLUSIVE};
   VkBuffer staging = VK_NULL_HANDLE;
   VkDeviceMemory staging_mem = VK_NULL_HANDLE;
   void *staging_view = NULL;
   if (vkCreateBuffer(g->device, &sci, NULL, &staging) == VK_SUCCESS) {
      VkMemoryRequirements sreq;
      vkGetBufferMemoryRequirements(g->device, staging, &sreq);
      uint32_t st = UINT32_MAX;
      for (uint32_t t = 0; t < g->mem.memoryTypeCount && st == UINT32_MAX; t++) {
         uint32_t f = g->mem.memoryTypes[t].propertyFlags;
         if ((sreq.memoryTypeBits & (1u << t)) && (f & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) &&
             (f & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))
            st = t;
      }
      VkMemoryAllocateInfo sai = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
                                  .allocationSize = sreq.size,
                                  .memoryTypeIndex = st};
      if (st == UINT32_MAX || vkAllocateMemory(g->device, &sai, NULL, &staging_mem) != VK_SUCCESS ||
          vkBindBufferMemory(g->device, staging, staging_mem, 0) != VK_SUCCESS ||
          vkMapMemory(g->device, staging_mem, 0, VK_WHOLE_SIZE, 0, &staging_view) != VK_SUCCESS) {
         say("no host-visible staging buffer: the copy readback is not measured");
         if (staging_mem)
            vkFreeMemory(g->device, staging_mem, NULL);
         staging_mem = VK_NULL_HANDLE;
         staging_view = NULL;
      }
   }

   VkCommandBufferAllocateInfo cbi = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
                                      .commandPool = g->pool,
                                      .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
                                      .commandBufferCount = 1};
   VkCommandBuffer cmd;
   vkAllocateCommandBuffers(g->device, &cbi, &cmd);
   VkDescriptorSet sets[16];
   VkDescriptorSetAllocateInfo dsa = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
                                      .descriptorPool = g->dpool,
                                      .descriptorSetCount = n,
                                      .pSetLayouts = NULL};
   VkDescriptorSetLayout layouts[16];
   for (uint32_t i = 0; i < n; i++)
      layouts[i] = g->set_layout;
   dsa.pSetLayouts = layouts;
   vkResetDescriptorPool(g->device, g->dpool, 0);
   r = vkAllocateDescriptorSets(g->device, &dsa, sets);
   if (r != VK_SUCCESS) {
      step(label, false, "vkAllocateDescriptorSets: %s", vresult(r));
      vkFreeCommandBuffers(g->device, g->pool, 1, &cmd);
      vkFreeMemory(g->device, memory, NULL);
      for (uint32_t i = 0; i < n; i++)
         vkDestroyBuffer(g->device, reg[i].buffer, NULL);
      blob_release(blob);
      return false;
   }
   VkCommandBufferBeginInfo bi = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                                  .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
   vkBeginCommandBuffer(cmd, &bi);
   for (uint32_t i = 0; i < n; i++)
      vkCmdFillBuffer(cmd, reg[i].buffer, 0, reg[i].size / 2, reg[i].fill);
   VkMemoryBarrier mb = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
                         .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
                         .dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT};
   vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1,
                        &mb, 0, NULL, 0, NULL);
   vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g->pipeline);
   for (uint32_t i = 0; i < n; i++) {
      VkDescriptorBufferInfo dbi = {.buffer = reg[i].buffer, .offset = 0, .range = VK_WHOLE_SIZE};
      VkWriteDescriptorSet w = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                                .dstSet = sets[i],
                                .dstBinding = 0,
                                .descriptorCount = 1,
                                .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                                .pBufferInfo = &dbi};
      vkUpdateDescriptorSets(g->device, 1, &w, 0, NULL);
      vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g->pipe_layout, 0, 1, &sets[i], 0, NULL);
      uint32_t push[2] = {reg[i].seed, (uint32_t)(reg[i].size / 8)}; /* start word of the second half */
      vkCmdPushConstants(cmd, g->pipe_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof push, push);
      uint32_t words = (uint32_t)(reg[i].size / 8);
      vkCmdDispatch(cmd, (words + 63) / 64, 1, 1);
   }
   if (staging_view) {
      mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
      mb.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
      vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                           VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
      for (uint32_t i = 0; i < n; i++) {
         VkBufferCopy copy = {.srcOffset = 0, .dstOffset = staging_off[i], .size = buf_size};
         vkCmdCopyBuffer(cmd, reg[i].buffer, staging, 1, &copy);
      }
   }
   mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
   mb.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
   vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                        VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
   vkEndCommandBuffer(cmd);
   VkFenceCreateInfo fi = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
   VkFence fence;
   vkCreateFence(g->device, &fi, NULL, &fence);
   VkSubmitInfo sub = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
                       .commandBufferCount = 1,
                       .pCommandBuffers = &cmd};
   r = vkQueueSubmit(g->queue, 1, &sub, fence);
   if (r == VK_SUCCESS)
      r = vkWaitForFences(g->device, 1, &fence, VK_TRUE, 10000000000ull);
   bool gpu_ok = r == VK_SUCCESS;
   if (!gpu_ok) {
      step(label, false, "the GPU work did not complete: %s", vresult(r));
      failures++;
   }
   vkDestroyFence(g->device, fence, NULL);
   vkFreeCommandBuffers(g->device, g->pool, 1, &cmd);

   /* read back 0: the GPU's copy of every buffer, in the driver's own staging memory */
   if (staging_view && gpu_ok) {
      struct region sr[16];
      memcpy(sr, reg, sizeof sr[0] * n);
      for (uint32_t i = 0; i < n; i++)
         sr[i].offset = staging_off[i];
      uint32_t bad = verify("copy", staging_view, sr, n, 0);
      out->bad_copy = bad;
      out->copy_ok = bad == 0;
   }

   /* read back 1: vkMapMemory - and while the driver's own pointer is live, the dma-buf behind the AHB,
    * which is what the layer maps at the placed address */
   bool coherent = !!(g->mem.memoryTypes[type].propertyFlags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
   out->host_visible = !!(g->mem.memoryTypes[type].propertyFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
   void *native = NULL;
   int fd = -1;
   if (out->host_visible &&
       vkMapMemory(g->device, memory, 0, VK_WHOLE_SIZE, 0, &native) == VK_SUCCESS) {
      VkMappedMemoryRange range = {.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE,
                                   .memory = memory,
                                   .offset = 0,
                                   .size = VK_WHOLE_SIZE};
      if (!coherent)
         vkInvalidateMappedMemoryRanges(g->device, 1, &range);
      uint32_t bad = gpu_ok ? verify("vkMapMemory", native, reg, n, 0) : 999999;
      out->bad_map = bad;
      out->map_ok = gpu_ok && bad == 0;
      fd = dma_fd(blob, native, A);
      vkUnmapMemory(g->device, memory);
   }

   /* read back 2: the placed-style CPU alias the layer would hand Wine - the blob's dma-buf mmapped */
   if (fd < 0) {
      /* a device-local blob has no CPU view in the layer either: it is imported, bound and used, and only
       * host-visible blob memory is ever mmapped at the placed address */
      say("type %u is not host-visible: the CPU alias does not exist for it", type);
      if (out->host_visible)
         failures++;
   } else {
      VkDeviceSize addr = 0;
      void *alias = alias_map(fd, A, &addr);
      if (!alias) {
         say("mmap of the dma-buf failed: %s", strerror(errno));
         failures++;
         close(fd);
      } else {
         uint32_t bad = gpu_ok ? verify("alias", alias, reg, n, 0) : 999999;
         out->bad_alias = bad;
         out->alias_ok = gpu_ok && bad == 0;
         say("alias at 0x%llx, driver pointer %p, %llu bytes", (unsigned long long)addr, native,
             (unsigned long long)A);
         munmap(alias, A);
         close(fd);
      }
   }

   vkFreeMemory(g->device, memory, NULL);
   if (staging_view)
      vkUnmapMemory(g->device, staging_mem);
   if (staging_mem)
      vkFreeMemory(g->device, staging_mem, NULL);
   if (staging)
      vkDestroyBuffer(g->device, staging, NULL);
   for (uint32_t i = 0; i < n; i++)
      vkDestroyBuffer(g->device, reg[i].buffer, NULL);
   blob_release(blob);
   return gpu_ok;
}

static const char *size_label(VkDeviceSize s, char *buf, size_t n)
{
   if (s >= (1u << 20) && s % (1u << 20) == 0)
      snprintf(buf, n, "%lluM", (unsigned long long)(s >> 20));
   else
      snprintf(buf, n, "%lluK", (unsigned long long)(s >> 10));
   return buf;
}

static void part_shape(struct gpu *g, int mode)
{
   const char *name = mode ? "ext" : "plain";
   for (uint32_t s = 0; s < n_sizes; s++) {
      struct AHardwareBuffer *blob = make_blob(sizes[s]);
      if (!blob) {
         step(name, false, "%llu: AHardwareBuffer_allocate failed", (unsigned long long)sizes[s]);
         continue;
      }
      PFN_vkGetAndroidHardwareBufferPropertiesANDROID props_fn =
          (PFN_vkGetAndroidHardwareBufferPropertiesANDROID)vkGetDeviceProcAddr(
              g->device, "vkGetAndroidHardwareBufferPropertiesANDROID");
      VkAndroidHardwareBufferPropertiesANDROID props = {
          .sType = VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_PROPERTIES_ANDROID};
      VkResult r = props_fn(g->device, blob, &props);
      blob_release(blob);
      if (r != VK_SUCCESS) {
         step(name, false, "%llu: AHB properties: %s", (unsigned long long)sizes[s], vresult(r));
         continue;
      }
      char sz[24];
      size_label(props.allocationSize, sz, sizeof sz);
      say("blob %llu bytes -> allocationSize %llu (%s), memoryTypeBits %08x", (unsigned long long)sizes[s],
          (unsigned long long)props.allocationSize, sz, props.memoryTypeBits);
      for (uint32_t t = 0; t < g->mem.memoryTypeCount; t++) {
         if (!(props.memoryTypeBits & (1u << t)))
            continue;
         if (type_arg >= 0 && (uint32_t)type_arg != t)
            continue;
         struct case_result cr;
         char label[64];
         snprintf(label, sizeof label, "%s %s t%u", name, sz, t);
         if (!run_case(g, label, mode, 0, sizes[s], t, &cr))
            continue;
         bool ok = cr.copy_ok && (cr.alias_ok || !cr.host_visible) && (cr.map_ok || !cr.host_visible);
         step(label, ok, "%s bind=%s | %s | copy=%s(%u)%s alias=%s(%u) map=%s(%u) host=%d", cr.ded, cr.bind,
              cr.types, cr.copy_ok ? "ok" : "BAD", cr.bad_copy, cr.copy_ok ? "" : " <-- ",
              cr.alias_ok ? "ok" : (cr.host_visible ? "BAD" : "n/a"), cr.bad_alias,
              cr.map_ok ? "ok" : (cr.host_visible ? "BAD" : "n/a"), cr.bad_map, cr.host_visible);
      }
   }
}

/* The legal shape, as a control: memory imported dedicated to one external buffer, bound at offset 0. If
 * this holds too, the driver is not refusing the import or the contents - only the contract. */
static void part_dedicated(struct gpu *g, VkDeviceSize size)
{
   struct AHardwareBuffer *blob = make_blob(size);
   if (!blob) {
      step("dedicated", false, "AHardwareBuffer_allocate(%llu) failed", (unsigned long long)size);
      return;
   }
   PFN_vkGetAndroidHardwareBufferPropertiesANDROID props_fn =
       (PFN_vkGetAndroidHardwareBufferPropertiesANDROID)vkGetDeviceProcAddr(
           g->device, "vkGetAndroidHardwareBufferPropertiesANDROID");
   VkAndroidHardwareBufferPropertiesANDROID props = {
       .sType = VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_PROPERTIES_ANDROID};
   VkResult r = props_fn(g->device, blob, &props);
   blob_release(blob);
   if (r != VK_SUCCESS) {
      step("dedicated", false, "AHB properties: %s", vresult(r));
      return;
   }
   char sz[24];
   size_label(props.allocationSize, sz, sizeof sz);
   for (uint32_t t = 0; t < g->mem.memoryTypeCount; t++) {
      if (!(props.memoryTypeBits & (1u << t)))
         continue;
      if (type_arg >= 0 && (uint32_t)type_arg != t)
         continue;
      struct case_result cr;
      char label[64];
      snprintf(label, sizeof label, "dedicated %s t%u", sz, t);
      if (!run_case(g, label, 1, 1, size, t, &cr))
         continue;
      step(label, cr.copy_ok && (cr.alias_ok || !cr.host_visible) && (cr.map_ok || !cr.host_visible),
           "%s bind=%s | %s | copy=%s(%u) alias=%s(%u) map=%s(%u) host=%d", cr.ded, cr.bind, cr.types,
           cr.copy_ok ? "ok" : "BAD", cr.bad_copy, cr.alias_ok ? "ok" : (cr.host_visible ? "BAD" : "n/a"),
           cr.bad_alias, cr.map_ok ? "ok" : (cr.host_visible ? "BAD" : "n/a"), cr.bad_map, cr.host_visible);
   }
}

/* Where a fault happened, without ptrace: the guest has none, and a layer that crashes inside a call leaves
 * nothing else. */
static void crash(int sig, siginfo_t *si, void *uc)
{
   void *pc = (void *)(uintptr_t)((ucontext_t *)uc)->uc_mcontext.pc;
   Dl_info info;
   if (dladdr(pc, &info) && info.dli_fname)
      fprintf(stderr, "\nCRASH signal %d at %p (si_addr %p): %s + 0x%lx\n", sig, pc, si->si_addr,
              info.dli_fname, (unsigned long)((char *)pc - (char *)info.dli_fbase));
   else
      fprintf(stderr, "\nCRASH signal %d at %p (si_addr %p)\n", sig, pc, si->si_addr);
   fflush(stderr);
   _exit(3);
}

/* The other route to the same low alias, which would carry no external contract at all: the driver's own
 * memory, exported as an fd and mmapped at a low address. The upstream layer did exactly this and the
 * Qualcomm patch replaced it with the AHB, so what the driver answers here decides whether "do not add the
 * AHB handle type to buffers" also means "do not use AHBs for buffer memory". */
static void part_export(struct gpu *g)
{
   PFN_vkGetPhysicalDeviceExternalBufferProperties query =
       (PFN_vkGetPhysicalDeviceExternalBufferProperties)vkGetInstanceProcAddr(
           g->instance, "vkGetPhysicalDeviceExternalBufferProperties");
   VkExternalMemoryHandleTypeFlags kinds[3] = {VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT,
                                              VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT,
                                              VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID};
   const char *names[3] = {"OPAQUE_FD", "DMA_BUF_EXT", "AHB"};
   VkBufferUsageFlags usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                              VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT |
                              VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
   for (int k = 0; k < 3; k++) {
      VkPhysicalDeviceExternalBufferInfo bi = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_BUFFER_INFO,
                                               .usage = usage,
                                               .handleType = kinds[k]};
      VkExternalBufferProperties bp = {.sType = VK_STRUCTURE_TYPE_EXTERNAL_BUFFER_PROPERTIES};
      query(g->physical, &bi, &bp);
      say("export %-12s compat=%08x %s", names[k], bp.externalMemoryProperties.compatibleHandleTypes,
          ext_features(bp.externalMemoryProperties.externalMemoryFeatures));
   }

   for (int k = 0; k < 2; k++) {
      VkExternalMemoryBufferCreateInfo ext = {.sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO,
                                              .handleTypes = kinds[k]};
      VkBufferCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
                               .pNext = &ext,
                               .size = 256u << 10,
                               .usage = usage,
                               .sharingMode = VK_SHARING_MODE_EXCLUSIVE};
      VkBuffer b = VK_NULL_HANDLE;
      VkResult r = vkCreateBuffer(g->device, &ci, NULL, &b);
      if (r != VK_SUCCESS) {
         step(names[k], false, "vkCreateBuffer with the external chain: %s", vresult(r));
         continue;
      }
      VkMemoryRequirements req;
      vkGetBufferMemoryRequirements(g->device, b, &req);
      uint32_t t = UINT32_MAX;
      for (uint32_t i = 0; i < g->mem.memoryTypeCount && t == UINT32_MAX; i++) {
         uint32_t f = g->mem.memoryTypes[i].propertyFlags;
         if ((req.memoryTypeBits & (1u << i)) && (f & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) &&
             (f & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))
            t = i;
      }
      VkExportMemoryAllocateInfo ex = {.sType = VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO,
                                       .handleTypes = kinds[k]};
      VkMemoryAllocateInfo ai = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
                                 .pNext = &ex,
                                 .allocationSize = req.size,
                                 .memoryTypeIndex = t};
      VkDeviceMemory mem = VK_NULL_HANDLE;
      r = t == UINT32_MAX ? VK_ERROR_FEATURE_NOT_PRESENT : vkAllocateMemory(g->device, &ai, NULL, &mem);
      VkResult bres = r == VK_SUCCESS ? vkBindBufferMemory(g->device, b, mem, 0) : r;
      if (bres == VK_ERROR_INVALID_EXTERNAL_HANDLE && r == VK_SUCCESS) {
         /* the driver's answer to an exported buffer that is not dedicated - and the control that says so */
         vkFreeMemory(g->device, mem, NULL);
         mem = VK_NULL_HANDLE;
         VkMemoryDedicatedAllocateInfo dm = {.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO,
                                             .buffer = b,
                                             .pNext = &ex};
         ai.pNext = &dm;
         VkResult dr = vkAllocateMemory(g->device, &ai, NULL, &mem);
         VkResult db = dr == VK_SUCCESS ? vkBindBufferMemory(g->device, b, mem, 0) : dr;
         step(names[k], db == VK_SUCCESS,
              "same buffer with VkMemoryDedicatedAllocateInfo: allocate %s, bind %s (the plain bind above "
              "was refused, so an exported buffer here must be a dedicated allocation)",
              vresult(dr), vresult(db));
         if (mem)
            vkFreeMemory(g->device, mem, NULL);
         vkDestroyBuffer(g->device, b, NULL);
         continue;
      }
      if (r != VK_SUCCESS || bres != VK_SUCCESS) {
         step(names[k], false, "export from type %d: allocate %s, bind %s", (int)t, vresult(r),
              vresult(bres));
         if (mem)
            vkFreeMemory(g->device, mem, NULL);
         vkDestroyBuffer(g->device, b, NULL);
         continue;
      }
      PFN_vkGetMemoryFdKHR get_fd =
          (PFN_vkGetMemoryFdKHR)vkGetDeviceProcAddr(g->device, "vkGetMemoryFdKHR");
      VkMemoryGetFdInfoKHR fi = {.sType = VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR,
                                 .memory = mem,
                                 .handleType = kinds[k]};
      int fd = -1;
      r = get_fd ? get_fd(g->device, &fi, &fd) : VK_ERROR_EXTENSION_NOT_PRESENT;
      struct stat st;
      if (r != VK_SUCCESS || fd < 0 || fstat(fd, &st)) {
         step(names[k], false, "vkGetMemoryFdKHR: %s fd=%d", vresult(r), fd);
         vkDestroyBuffer(g->device, b, NULL);
         vkFreeMemory(g->device, mem, NULL);
         continue;
      }
      VkDeviceSize at = 0;
      void *alias = alias_map(fd, (VkDeviceSize)st.st_size, &at);
      if (!alias) {
         step(names[k], false, "mmap of the exported fd failed: %s", strerror(errno));
         close(fd);
         vkDestroyBuffer(g->device, b, NULL);
         vkFreeMemory(g->device, mem, NULL);
         continue;
      }
      VkCommandBufferAllocateInfo cbi = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
                                         .commandPool = g->pool,
                                         .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
                                         .commandBufferCount = 1};
      VkCommandBuffer cmd;
      vkAllocateCommandBuffers(g->device, &cbi, &cmd);
      VkCommandBufferBeginInfo bi = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                                     .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
      vkBeginCommandBuffer(cmd, &bi);
      vkCmdFillBuffer(cmd, b, 0, req.size / 2, 0xc0de0000u | (uint32_t)k);
      vkCmdFillBuffer(cmd, b, req.size / 2, req.size / 2, 0xbeef0000u | (uint32_t)k);
      VkMemoryBarrier mb = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
                            .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
                            .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
      vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &mb, 0,
                           NULL, 0, NULL);
      vkEndCommandBuffer(cmd);
      VkFenceCreateInfo fci = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
      VkFence fence;
      vkCreateFence(g->device, &fci, NULL, &fence);
      VkSubmitInfo sub = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
                          .commandBufferCount = 1,
                          .pCommandBuffers = &cmd};
      r = vkQueueSubmit(g->queue, 1, &sub, fence);
      if (r == VK_SUCCESS)
         r = vkWaitForFences(g->device, 1, &fence, VK_TRUE, 5000000000ull);
      const uint32_t *w = alias;
      uint32_t bad = 0;
      bool cov = st.st_size >= (off_t)req.size;
      for (VkDeviceSize i = 0; cov && i < req.size / 4; i++) {
         uint32_t want = i < req.size / 8 ? (0xc0de0000u | (uint32_t)k) : (0xbeef0000u | (uint32_t)k);
         if (w[i] != want)
            bad++;
      }
      step(names[k], r == VK_SUCCESS && bad == 0 && cov,
           "exported %llu bytes at 0x%llx (fd size %lld), fill read back: %s (%u bad)", (unsigned long long)req.size,
           (unsigned long long)at, (long long)st.st_size, cov ? "ok" : "fd shorter than the allocation", bad);
      munmap(alias, (size_t)st.st_size);
      close(fd);
      vkDestroyFence(g->device, fence, NULL);
      vkFreeCommandBuffers(g->device, g->pool, 1, &cmd);
      vkDestroyBuffer(g->device, b, NULL);
      vkFreeMemory(g->device, mem, NULL);
   }
}

int main(int argc, char **argv)
{
   /* No ptrace in this guest: a crash has to name its own site. si_addr plus the module and offset is what
    * is left when a layer (validation, the placed layer) faults inside a call that has no error path. */
   struct sigaction sa = {.sa_sigaction = crash, .sa_flags = SA_SIGINFO};
   sigaction(SIGSEGV, &sa, NULL);
   sigaction(SIGBUS, &sa, NULL);
   sigaction(SIGABRT, &sa, NULL);
   setvbuf(stdout, NULL, _IONBF, 0);
   for (int i = 1; i < argc; i++) {
      if (!strcmp(argv[i], "--sizes") && i + 1 < argc) {
         n_sizes = 0;
         char *list = argv[++i], *p = list;
         while (*p && n_sizes < 16) {
            sizes[n_sizes++] = strtoull(p, &p, 0);
            if (*p == ',')
               p++;
         }
      } else if (!strcmp(argv[i], "--type") && i + 1 < argc) {
         type_arg = (int)strtol(argv[++i], NULL, 0);
      } else if (!strcmp(argv[i], "--buffers") && i + 1 < argc) {
         buffers_arg = (uint32_t)strtoul(argv[++i], NULL, 0);
         if (buffers_arg < 2 || buffers_arg > 16)
            buffers_arg = 4;
      } else if (!strcmp(argv[i], "--only") && i + 1 < argc) {
         only_arg = argv[++i];
      } else if (!strcmp(argv[i], "--quiet")) {
         verbosity = 0;
      } else {
         fprintf(stderr, "usage: %s [--sizes A,B,..] [--type N] [--buffers N] [--only props|ext|plain]\n",
                 argv[0]);
         return 2;
      }
   }
   if (!load_blob_api())
      return 1;
   struct gpu g = {0};
   if (!make_instance(&g) || !make_device(&g))
      return 1;
   if (!only_arg || !strcmp(only_arg, "props"))
      part_props(&g);
   if (!only_arg || !strcmp(only_arg, "ext"))
      part_shape(&g, 1);
   if (!only_arg || !strcmp(only_arg, "plain"))
      part_shape(&g, 0);
   /* the alternative route (the driver's own memory, exported as an fd) is measured on request: the driver
    * refuses it, so it is not a case this probe can pass, only the answer to "could the AHB be avoided" */
   if (only_arg && !strcmp(only_arg, "export"))
      part_export(&g);
   if (!only_arg)
      part_dedicated(&g, sizes[0] < (4u << 20) ? (4u << 20) : sizes[0]);
   printf("%s VERDICT %s\n", failures ? "FAIL" : "", failures ? "failures" : "every case passed");
   return failures ? 1 : 0;
}
