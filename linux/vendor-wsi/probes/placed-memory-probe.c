/* The placed layer's memory, measured by the GPU itself (round 106).
 *
 * The layer hands DXVK an AHardwareBuffer where the driver would have given it memory: a dma-buf the GPU
 * can reach, mapped a second time at a low fixed address so that 32-bit code can hold the pointer. A
 * device loss is what a buffer the GPU cannot read looks like, and neither log could say whether the
 * pages the CPU writes are the pages the GPU reads. This probe asks exactly that, with nothing of Wine
 * or DXVK in the way: one host-visible buffer (the layer's blob path, where the CPU's pointer is an
 * alias), one device-local buffer (the driver's own memory), and two transfers - A -> B and B -> A' -
 * so one submission has the GPU read what the CPU wrote and another has it write what the CPU then reads.
 *
 *   ./placed-memory-probe            4 MiB, the layer on if the environment enables it
 *   ./placed-memory-probe --size N   another size
 *   ./placed-memory-probe --type 4   a memory type index, whatever the requirements say
 *   ./placed-memory-probe --hold 60  keep submitting for 60 s: a device that dies on its own says so here
 *
 * Run it as `xdesx-wine-vulkan ./placed-memory-probe` for the placed layer, and without that wrapper for
 * the driver's own memory. Prints STEP lines and a verdict; exit 0 only if every comparison held.
 * No display: it needs a vendor session's environment (VK_DRIVER_FILES, XDESX_GPU_DIR), not an X server. */
#define _GNU_SOURCE
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <vulkan/vulkan.h>

static int failures;
static uint32_t size_arg = 4u << 20;
static int type_arg = -1;
static int hold_arg;
static bool holding; /* in --hold: a round that passes is not news, the one that fails is */

static void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void say(const char *fmt, ...)
{
   if (holding) /* in --hold only the failures are news */
      return;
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
   if (ok && holding)
      return;
   va_list ap;
   va_start(ap, fmt);
   printf("%s STEP %-12s %s ", ok ? "" : "FAIL", name, ok ? "PASS" : "FAIL");
   vprintf(fmt, ap);
   putchar('\n');
   fflush(stdout);
   va_end(ap);
   if (!ok)
      failures++;
}

static const char *vresult(VkResult r)
{
   static char buf[32];
   switch (r) {
   case VK_SUCCESS: return "VK_SUCCESS";
   case VK_ERROR_OUT_OF_HOST_MEMORY: return "VK_ERROR_OUT_OF_HOST_MEMORY";
   case VK_ERROR_OUT_OF_DEVICE_MEMORY: return "VK_ERROR_OUT_OF_DEVICE_MEMORY";
   case VK_ERROR_INITIALIZATION_FAILED: return "VK_ERROR_INITIALIZATION_FAILED";
   case VK_ERROR_DEVICE_LOST: return "VK_ERROR_DEVICE_LOST";
   case VK_ERROR_MEMORY_MAP_FAILED: return "VK_ERROR_MEMORY_MAP_FAILED";
   case VK_ERROR_INVALID_EXTERNAL_HANDLE: return "VK_ERROR_INVALID_EXTERNAL_HANDLE";
   case VK_ERROR_FEATURE_NOT_PRESENT: return "VK_ERROR_FEATURE_NOT_PRESENT";
   case VK_ERROR_EXTENSION_NOT_PRESENT: return "VK_ERROR_EXTENSION_NOT_PRESENT";
   case VK_TIMEOUT: return "VK_TIMEOUT";
   default: snprintf(buf, sizeof buf, "VkResult %d", (int)r); return buf;
   }
}

static const char *prop_name(uint32_t flags)
{
   static char buf[128];
   buf[0] = 0;
#define ADD(f) if (flags & VK_MEMORY_PROPERTY_##f##_BIT) strcat(buf, #f " ")
   ADD(DEVICE_LOCAL); ADD(HOST_VISIBLE); ADD(HOST_COHERENT); ADD(HOST_CACHED); ADD(LAZILY_ALLOCATED);
#undef ADD
   return buf;
}

struct gpu {
   VkInstance instance;
   VkPhysicalDevice physical;
   VkDevice device;
   VkQueue queue;
   uint32_t family;
   VkCommandPool pool;
   VkPhysicalDeviceMemoryProperties mem;
};

/* The buffer this probe is about: usage a DXVK buffer has, the memory the requirements then allow. */
struct buffer {
   VkBuffer handle;
   VkDeviceMemory memory;
   VkDeviceSize size;
   uint32_t type;
   void *mapped;
};

static bool make_instance(struct gpu *g)
{
   VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
                            .pApplicationName = "xdesx-placed-memory-probe",
                            .pEngineName = "placed-memory-probe",
                            .apiVersion = VK_API_VERSION_1_2};
   VkInstanceCreateInfo info = {.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app};
   VkResult r = vkCreateInstance(&info, NULL, &g->instance);
   if (r != VK_SUCCESS) {
      step("instance", false, "vkCreateInstance: %s", vresult(r));
      return false;
   }
   uint32_t layers = 0;
   vkEnumerateInstanceLayerProperties(&layers, NULL);
   VkLayerProperties *lp = calloc(layers ? layers : 1, sizeof *lp);
   vkEnumerateInstanceLayerProperties(&layers, lp);
   say("layers      %u in the instance:", layers);
   for (uint32_t i = 0; i < layers; i++)
      say("            %s", lp[i].layerName);
   free(lp);

   uint32_t count = 0;
   r = vkEnumeratePhysicalDevices(g->instance, &count, NULL);
   if (r != VK_SUCCESS || !count) {
      step("device", false, "vkEnumeratePhysicalDevices: %s", vresult(r));
      return false;
   }
   VkPhysicalDevice *gpus = calloc(count, sizeof *gpus);
   vkEnumeratePhysicalDevices(g->instance, &count, gpus);
   g->physical = gpus[0];
   free(gpus);
   VkPhysicalDeviceProperties props;
   vkGetPhysicalDeviceProperties(g->physical, &props);
   step("device", true, "%s, %s", props.deviceName, vresult(r));
   return true;
}

static bool make_device(struct gpu *g)
{
   uint32_t families = 0;
   vkGetPhysicalDeviceQueueFamilyProperties(g->physical, &families, NULL);
   VkQueueFamilyProperties *q = calloc(families, sizeof *q);
   vkGetPhysicalDeviceQueueFamilyProperties(g->physical, &families, q);
   bool found = false;
   for (uint32_t i = 0; i < families && !found; i++)
      if (q[i].queueFlags & (VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT)) {
         g->family = i;
         found = true;
      }
   free(q);
   if (!found) {
      step("queue", false, "no graphics or compute queue family");
      return false;
   }

   /* The one thing the placed layer asks of its client: that it wants VK_EXT_map_memory_placed. The
    * layer advertises the extension itself (the driver does not have it), fills in its features, and
    * turns its emulation on for the device that enables it - which is what DXVK does. */
   uint32_t count = 0;
   vkEnumerateDeviceExtensionProperties(g->physical, NULL, &count, NULL);
   VkExtensionProperties *avail = calloc(count ? count : 1, sizeof *avail);
   vkEnumerateDeviceExtensionProperties(g->physical, NULL, &count, avail);
   const char *want[2] = {VK_EXT_MAP_MEMORY_PLACED_EXTENSION_NAME, VK_KHR_MAP_MEMORY_2_EXTENSION_NAME};
   const char *enable[2];
   uint32_t n_enable = 0;
   for (int w = 0; w < 2; w++) {
      bool have = false;
      for (uint32_t i = 0; i < count; i++)
         if (!strcmp(avail[i].extensionName, want[w]))
            have = true;
      say("extension   %s %s", want[w], have ? "offered" : "not offered");
      if (have)
         enable[n_enable++] = want[w];
   }
   free(avail);
   if (!n_enable) {
      step("device", false, "neither map_memory_placed nor map_memory2 is offered: the placed layer is not in this instance");
      return false;
   }

   VkPhysicalDeviceMapMemoryPlacedFeaturesEXT placed = {
      .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAP_MEMORY_PLACED_FEATURES_EXT};
   VkPhysicalDeviceFeatures2 features = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,
                                         .pNext = &placed};
   vkGetPhysicalDeviceFeatures2(g->physical, &features);
   step("features", placed.memoryMapPlaced == VK_TRUE, "memoryMapPlaced=%u memoryUnmapReserve=%u",
        placed.memoryMapPlaced, placed.memoryUnmapReserve);
   placed.memoryMapRangePlaced = VK_FALSE;

   float priority = 1.0f;
   VkDeviceQueueCreateInfo qi = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
                                 .queueFamilyIndex = g->family,
                                 .queueCount = 1,
                                 .pQueuePriorities = &priority};
   VkDeviceCreateInfo info = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
                              .pNext = &placed,
                              .queueCreateInfoCount = 1,
                              .pQueueCreateInfos = &qi,
                              .enabledExtensionCount = n_enable,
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
   r = vkCreateCommandPool(g->device, &pi, NULL, &g->pool);
   vkGetPhysicalDeviceMemoryProperties(g->physical, &g->mem);
   say("memory      %u types:", g->mem.memoryTypeCount);
   for (uint32_t i = 0; i < g->mem.memoryTypeCount; i++)
      say("            %u heap %u %s", i, g->mem.memoryTypes[i].heapIndex,
          prop_name(g->mem.memoryTypes[i].propertyFlags));
   return r == VK_SUCCESS;
}

/* A buffer whose requirements are the layer's to adjust, allocated in the first type they allow that
 * matches @want. want_host chooses the CPU-visible buffer (DXVK's dynamic buffers, the blob path). */
static bool make_buffer(struct gpu *g, const char *what, VkDeviceSize size, bool want_host, struct buffer *b)
{
   VkBufferCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
                            .size = size,
                            .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                                     VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                     VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
                            .sharingMode = VK_SHARING_MODE_EXCLUSIVE};
   VkResult r = vkCreateBuffer(g->device, &ci, NULL, &b->handle);
   if (r != VK_SUCCESS) {
      step(what, false, "vkCreateBuffer: %s", vresult(r));
      return false;
   }
   VkBufferMemoryRequirementsInfo2 ri = {.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_REQUIREMENTS_INFO_2,
                                         .buffer = b->handle};
   VkMemoryRequirements2 mr = {.sType = VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2};
   vkGetBufferMemoryRequirements2(g->device, &ri, &mr);
   VkMemoryRequirements req = mr.memoryRequirements;
   say("%s requirements size %llu align %llu types %08x", what, (unsigned long long)req.size,
       (unsigned long long)req.alignment, req.memoryTypeBits);

   int type = -1;
   if (type_arg >= 0 && (req.memoryTypeBits & (1u << type_arg)))
      type = type_arg;
   for (uint32_t i = 0; i < g->mem.memoryTypeCount && type < 0; i++) {
      uint32_t f = g->mem.memoryTypes[i].propertyFlags;
      if (!(req.memoryTypeBits & (1u << i)))
         continue;
      if (want_host ? ((f & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) && (f & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))
                    : ((f & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) && !(f & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)))
         type = (int)i;
   }
   for (uint32_t i = 0; i < g->mem.memoryTypeCount && type < 0; i++)
      if (req.memoryTypeBits & (1u << i))
         type = (int)i;
   if (type < 0) {
      step(what, false, "no memory type for the requirements %08x", req.memoryTypeBits);
      return false;
   }
   b->type = (uint32_t)type;
   b->size = size;
   VkMemoryAllocateInfo ai = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
                              .allocationSize = req.size,
                              .memoryTypeIndex = b->type};
   r = vkAllocateMemory(g->device, &ai, NULL, &b->memory);
   if (r != VK_SUCCESS) {
      step(what, false, "vkAllocateMemory type %u: %s", b->type, vresult(r));
      return false;
   }
   r = vkBindBufferMemory(g->device, b->handle, b->memory, 0);
   if (r != VK_SUCCESS) {
      step(what, false, "vkBindBufferMemory: %s", vresult(r));
      return false;
   }
   step(what, true, "type %u (%s) %llu bytes", b->type, prop_name(g->mem.memoryTypes[b->type].propertyFlags),
        (unsigned long long)size);
   return true;
}

/* The mapping Wine makes: the caller names the address, as VK_EXT_map_memory_placed defines it. Wine
 * reserves a range below 4 GiB (the address space its 32-bit code can hold) and asks the driver to put
 * the memory there; on this backend the layer answers by mapping the blob's dma-buf at that address
 * with MAP_FIXED and handing back the alias. This is the one path round 105's game log shows
 * ("DD_PLACED map size=4194304 alias=0xbd60000"), so it is the one this probe must take. */
static VkResult map_placed(struct gpu *g, VkDeviceMemory memory, void **out, void **reserved_out)
{
   const size_t page = 4096;
   size_t length = ((size_t)size_arg + page - 1) / page * page;
   void *reserved = MAP_FAILED;
   for (uintptr_t hint = 0x10000000; hint < 0x30000000ull && reserved == MAP_FAILED; hint += 0x01000000) {
      void *p = mmap((void *)hint, length, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE,
                     -1, 0);
      if (p == MAP_FAILED)
         continue;
      if ((uintptr_t)p >= 0x10000000ull && (uintptr_t)p + length <= 0x100000000ull)
         reserved = p;
      else
         munmap(p, length);
   }
   if (reserved == MAP_FAILED) {
      step("map", false, "no free range below 4 GiB for %zu bytes", length);
      return VK_ERROR_MEMORY_MAP_FAILED;
   }
   *reserved_out = reserved;
   VkMemoryMapPlacedInfoEXT place = {.sType = VK_STRUCTURE_TYPE_MEMORY_MAP_PLACED_INFO_EXT,
                                     .pPlacedAddress = reserved};
   VkMemoryMapInfoKHR info = {.sType = VK_STRUCTURE_TYPE_MEMORY_MAP_INFO_KHR,
                              .flags = VK_MEMORY_MAP_PLACED_BIT_EXT,
                              .memory = memory,
                              .offset = 0,
                              .size = VK_WHOLE_SIZE,
                              .pNext = &place};
   return vkMapMemory2(g->device, &info, out);
}

/* The submission: two copies with the GPU's own work between them. */
static bool submit(struct gpu *g, VkBuffer a, VkBuffer b, VkBuffer c, VkDeviceSize size)
{
   VkCommandBufferAllocateInfo ai = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
                                     .commandPool = g->pool,
                                     .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
                                     .commandBufferCount = 1};
   VkCommandBuffer cmd;
   VkResult r = vkAllocateCommandBuffers(g->device, &ai, &cmd);
   if (r != VK_SUCCESS) {
      step("submit", false, "vkAllocateCommandBuffers: %s", vresult(r));
      return false;
   }
   VkCommandBufferBeginInfo bi = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                                  .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
   vkBeginCommandBuffer(cmd, &bi);
   VkBufferCopy copy = {.srcOffset = 0, .dstOffset = 0, .size = size};
   vkCmdCopyBuffer(cmd, a, b, 1, &copy); /* the GPU reads what the CPU wrote */
   VkBufferMemoryBarrier barrier = {.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
                                    .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
                                    .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
                                    .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                    .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                    .buffer = b,
                                    .offset = 0,
                                    .size = VK_WHOLE_SIZE};
   vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 1,
                        &barrier, 0, NULL);
   vkCmdFillBuffer(cmd, b, 0, 64, 0xa5a5a5a5u); /* and the GPU writes its own mark */
   barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
   barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
   vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 1,
                        &barrier, 0, NULL);
   vkCmdCopyBuffer(cmd, b, c, 1, &copy);        /* which the CPU then reads            */
   r = vkEndCommandBuffer(cmd);
   if (r != VK_SUCCESS) {
      step("submit", false, "vkEndCommandBuffer: %s", vresult(r));
      return false;
   }
   VkFenceCreateInfo fi = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
   VkFence fence;
   vkCreateFence(g->device, &fi, NULL, &fence);
   VkSubmitInfo si = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
                      .commandBufferCount = 1,
                      .pCommandBuffers = &cmd};
   r = vkQueueSubmit(g->queue, 1, &si, fence);
   if (r == VK_SUCCESS)
      r = vkWaitForFences(g->device, 1, &fence, VK_TRUE, 3000000000ull);
   bool ok = r == VK_SUCCESS;
   step("submit", ok, "two copies and one fill: %s", vresult(r));
   if (ok) {
      r = vkQueueWaitIdle(g->queue);
      step("idle", r == VK_SUCCESS, "vkQueueWaitIdle: %s", vresult(r));
   }
   vkDestroyFence(g->device, fence, NULL);
   vkFreeCommandBuffers(g->device, g->pool, 1, &cmd);
   return ok;
}

/* The upload a texture load is: vkCmdCopyBufferToImage out of the CPU-visible (blob) staging memory,
 * then back out of the image with vkCmdCopyImageToBuffer, so both directions of the texture path cross
 * the boundary the layer creates. The image itself gets the driver's memory (the layer excludes blob
 * types from an image's requirements), which is the pairing DXVK has when it loads a PNG. */
static bool texture_roundtrip(struct gpu *g, VkBuffer staging, VkBuffer readback,
                              void *readback_view, void *cpu_view, uint32_t width,
                              uint32_t height)
{
   const size_t pixels = (size_t)width * height * 4;
   VkImageCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
                           .imageType = VK_IMAGE_TYPE_2D,
                           .format = VK_FORMAT_R8G8B8A8_UNORM,
                           .extent = {width, height, 1},
                           .mipLevels = 1,
                           .arrayLayers = 1,
                           .samples = VK_SAMPLE_COUNT_1_BIT,
                           .tiling = VK_IMAGE_TILING_OPTIMAL,
                           .usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                                    VK_IMAGE_USAGE_SAMPLED_BIT,
                           .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
                           .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED};
   VkImage image;
   VkResult r = vkCreateImage(g->device, &ci, NULL, &image);
   if (r != VK_SUCCESS) {
      step("texture", false, "vkCreateImage: %s", vresult(r));
      return false;
   }
   VkImageMemoryRequirementsInfo2 ri = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_REQUIREMENTS_INFO_2,
                                        .image = image};
   VkMemoryRequirements2 mr = {.sType = VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2};
   vkGetImageMemoryRequirements2(g->device, &ri, &mr);
   int type = -1;
   for (uint32_t i = 0; i < g->mem.memoryTypeCount && type < 0; i++)
      if (mr.memoryRequirements.memoryTypeBits & (1u << i))
         type = (int)i;
   say("texture     %ux%u, requirements types %08x, taking type %d", width, height,
       mr.memoryRequirements.memoryTypeBits, type);
   VkMemoryAllocateInfo ai = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
                              .allocationSize = mr.memoryRequirements.size,
                              .memoryTypeIndex = (uint32_t)type};
   VkDeviceMemory memory;
   r = vkAllocateMemory(g->device, &ai, NULL, &memory);
   if (r != VK_SUCCESS) {
      step("texture", false, "vkAllocateMemory for the image: %s", vresult(r));
      return false;
   }
   vkBindImageMemory(g->device, image, memory, 0);
   step("texture", true, "bound to type %d", type);

   uint8_t *p = cpu_view;
   for (size_t i = 0; i < pixels; i++)
      p[i] = (uint8_t)(i * 11u + 5u);

   VkCommandBufferAllocateInfo cai = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
                                      .commandPool = g->pool,
                                      .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
                                      .commandBufferCount = 1};
   VkCommandBuffer cmd;
   r = vkAllocateCommandBuffers(g->device, &cai, &cmd);
   if (r != VK_SUCCESS) {
      step("texture", false, "vkAllocateCommandBuffers: %s", vresult(r));
      vkDestroyImage(g->device, image, NULL);
      vkFreeMemory(g->device, memory, NULL);
      return false;
   }
   VkCommandBufferBeginInfo bi = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                                  .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
   vkBeginCommandBuffer(cmd, &bi);
   VkImageMemoryBarrier to_dst = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
                                  .srcAccessMask = 0,
                                  .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
                                  .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
                                  .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                  .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                  .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                  .image = image,
                                  .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
   vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0,
                        NULL, 1, &to_dst);
   VkBufferImageCopy region = {.bufferOffset = 0,
                               .bufferRowLength = 0,
                               .bufferImageHeight = 0,
                               .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                               .imageOffset = {0, 0, 0},
                               .imageExtent = {width, height, 1}};
   vkCmdCopyBufferToImage(cmd, staging, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
   VkImageMemoryBarrier to_src = to_dst;
   to_src.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
   to_src.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
   to_src.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
   to_src.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
   vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0,
                        NULL, 1, &to_src);
   vkCmdCopyImageToBuffer(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback, 1, &region);
   vkEndCommandBuffer(cmd);
   VkFenceCreateInfo fi = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
   VkFence fence;
   vkCreateFence(g->device, &fi, NULL, &fence);
   VkSubmitInfo si = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1,
                      .pCommandBuffers = &cmd};
   r = vkQueueSubmit(g->queue, 1, &si, fence);
   if (r == VK_SUCCESS)
      r = vkWaitForFences(g->device, 1, &fence, VK_TRUE, 5000000000ull);
   step("tex-submit", r == VK_SUCCESS, "upload and readback of a %ux%u texture: %s", width, height,
        vresult(r));
   if (r != VK_SUCCESS)
      return false;

   const uint8_t *got = readback_view;
   size_t wrong = 0;
   for (size_t i = 0; i < pixels; i++)
      if (got[i] != (uint8_t)(i * 11u + 5u))
         wrong++;
   step("tex-roundtrip", wrong == 0, "the CPU's pixels through the image and back: %zu of %zu bytes wrong",
        wrong, pixels);
   vkQueueWaitIdle(g->queue);
   vkDestroyFence(g->device, fence, NULL);
   vkFreeCommandBuffers(g->device, g->pool, 1, &cmd);
   vkDestroyImage(g->device, image, NULL);
   vkFreeMemory(g->device, memory, NULL);
   return wrong == 0;
}

int main(int argc, char **argv)
{
   for (int i = 1; i < argc; i++) {
      if (!strcmp(argv[i], "--size") && i + 1 < argc)
         size_arg = (uint32_t)strtoul(argv[++i], NULL, 0);
      else if (!strcmp(argv[i], "--type") && i + 1 < argc)
         type_arg = atoi(argv[++i]);
      else if (!strcmp(argv[i], "--hold") && i + 1 < argc)
         hold_arg = atoi(argv[++i]);
      else {
         fprintf(stderr, "usage: %s [--size BYTES] [--type INDEX] [--hold SECONDS]\n", argv[0]);
         return 2;
      }
   }
   say("probe       %u bytes, VK_DRIVER_FILES=%s", size_arg, getenv("VK_DRIVER_FILES") ?: "(unset)");
   say("placed      XDESX_WINE_PLACED=%s VK_INSTANCE_LAYERS=%s", getenv("XDESX_WINE_PLACED") ?: "(unset)",
       getenv("VK_INSTANCE_LAYERS") ?: "(unset)");

   struct gpu g = {0};
   if (!make_instance(&g) || !make_device(&g))
      return 1;

   struct buffer cpu = {0}, gpu_read = {0}, back = {0};
   if (!make_buffer(&g, "host", size_arg, true, &cpu) ||
       !make_buffer(&g, "device", size_arg, false, &gpu_read) ||
       !make_buffer(&g, "readback", size_arg, true, &back))
      return 1;

   void *reserved = NULL;
   VkResult r = map_placed(&g, cpu.memory, &cpu.mapped, &reserved);
   if (r != VK_SUCCESS) {
      say("placed map unavailable (%s): falling back to the driver's own mapping", vresult(r));
      r = vkMapMemory(g.device, cpu.memory, 0, VK_WHOLE_SIZE, 0, &cpu.mapped);
   }
   if (r != VK_SUCCESS) {
      step("map", false, "vkMapMemory of the host buffer: %s", vresult(r));
      return 1;
   }
   uintptr_t addr = (uintptr_t)cpu.mapped;
   step("map", addr != 0 && addr < 0x100000000ull, "the CPU's pointer is %p%s%s", cpu.mapped,
        addr && addr < 0x100000000ull ? " (below 4 GiB)" : " (above 4 GiB: no 32-bit code could hold it)",
        reserved && reserved == cpu.mapped ? ", the address the caller reserved" : "");

   /* What the CPU writes, the GPU must read back unchanged; what the GPU fills, the CPU must see. */
   uint8_t *p = cpu.mapped;
   for (uint32_t i = 0; i < size_arg; i++)
      p[i] = (uint8_t)(i * 7u + 3u);
   uint32_t *q = cpu.mapped;
   for (uint32_t i = 0; i < 16; i++)
      q[i] = 0x5a5a0000u + i;

   if (!submit(&g, cpu.handle, gpu_read.handle, back.handle, size_arg))
      return 1;

   void *seen = NULL;
   r = vkMapMemory(g.device, back.memory, 0, VK_WHOLE_SIZE, 0, &seen);
   if (r != VK_SUCCESS) {
      step("readback", false, "vkMapMemory of the readback buffer: %s", vresult(r));
      return 1;
   }
   const uint32_t *got = seen;
   uint32_t mismatched = 0, mark = 0;
   for (uint32_t i = 0; i < 16; i++)
      if (got[i] != 0xa5a5a5a5u) {
         mismatched++;
         if (i == 0)
            mark = got[i];
      }
   step("gpu-write", mismatched == 0, "the GPU's fill seen by the CPU: %u of 16 words wrong%s", mismatched,
        mismatched ? "" : "");
   if (mismatched)
      say("first word %08x, expected a5a5a5a5", mark);

   mismatched = 0;
   const uint8_t *g2 = seen;
   for (uint32_t i = 64; i < size_arg; i++)
      if (g2[i] != (uint8_t)(i * 7u + 3u))
         mismatched++;
   step("gpu-read", mismatched == 0, "the CPU's pattern read by the GPU: %u of %u bytes wrong", mismatched,
        size_arg - 64);

   /* Then the same memory through a texture, which is what the game was doing when it lost the device. */
   if (size_arg >= 256u * 256u * 4u)
      texture_roundtrip(&g, cpu.handle, back.handle, seen, cpu.mapped, 256, 256);
   else
      say("texture     skipped: needs a 256x256 RGBA8 staging buffer");

   /* A game's device lives for minutes and loses the device about five seconds after its swapchain, so
    * "the driver cannot survive in this environment" needs a client that keeps submitting. In --hold every
    * round is the same transfer plus a fresh image, and the first failure ends it: a device that dies on
    * its own prints one FAIL line and the time, one that survives prints the round count. */
   if (hold_arg > 0) {
      struct timespec t0, now;
      double elapsed = 0;
      int rounds = 0;
      bool ok = true;
      clock_gettime(CLOCK_MONOTONIC, &t0);
      holding = true;
      while (ok && elapsed < hold_arg) {
         p[0] = (uint8_t)(rounds * 3u); /* a different transfer every round */
         ok = submit(&g, cpu.handle, gpu_read.handle, back.handle, size_arg);
         if (ok && size_arg >= 256u * 256u * 4u)
            ok = texture_roundtrip(&g, cpu.handle, back.handle, seen, cpu.mapped, 256, 256);
         rounds++;
         clock_gettime(CLOCK_MONOTONIC, &now);
         elapsed = (double)(now.tv_sec - t0.tv_sec) + (double)(now.tv_nsec - t0.tv_nsec) / 1e9;
      }
      holding = false;
      step("hold", ok, "%d rounds of transfer and texture in %.1f s", rounds, elapsed);
   }

   printf("%s verdict     %s\n", failures ? "FAIL" : "PASS",
          failures ? "the GPU and the CPU do not agree on this memory" : "the GPU reads and writes what the CPU sees");
   return failures ? 1 : 0;
}
