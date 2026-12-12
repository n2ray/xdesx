/* The allocation the GFXReconstruct capture layer changes, measured without a game (round 142).
 *
 * When an application enables bufferDeviceAddress, the capture layer turns on
 * bufferDeviceAddressCaptureReplay at vkCreateDevice (framework/graphics/vulkan_device_util.cpp,
 * EnableRequiredBufferDeviceAddressFeatures) and then, at vkAllocateMemory, adds
 * VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_CAPTURE_REPLAY_BIT to the application's VkMemoryAllocateFlagsInfo
 * and asks the driver for the allocation's opaque capture address
 * (framework/encode/vulkan_capture_manager.cpp, OverrideAllocateMemory). On this stack the vendor ICD
 * reports bufferDeviceAddressCaptureReplay = true, so that path is taken here and nowhere else:
 * DXVK 3.1.1 enables bufferDeviceAddress, DXVK 2.6.2 does not - which is the one measured difference
 * between the capture run that worked (600 frames) and the one where the game died at its first
 * vkAllocateMemory (round 138's cap311).
 *
 * This probe makes that call, and nothing else, so it can be run in each layer chain by hand:
 *
 *   ./capture-replay-probe                 the call the capture layer produces (capture-replay on)
 *   ./capture-replay-probe --replay 0      the application's own call (what DXVK makes on its own)
 *   ./capture-replay-probe --type 4        one memory type only
 *   ./capture-replay-probe --size 65536    another allocation size (DXVK's chunk is much larger)
 *   ./capture-replay-probe --map           also map each allocation, placed, like the placed layer expects
 *
 * Every memory type the buffer's requirements allow is tried, one STEP each, so a crash names the type
 * it died on by being the step that never printed. Exit 0 only if every type worked. Needs a vendor
 * session's environment (VK_DRIVER_FILES, XDESX_GPU_DIR), not an X server.
 */
#define _GNU_SOURCE
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>

static int      failures;
static int      replay_arg   = 1;
static int      type_arg     = -1;
static uint64_t size_arg     = 65536;
static bool     map_arg;
static bool     verbose_flag;
static uint64_t placed_target = 0x10000000ull;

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
   printf("STEP %-26s %s ", name, ok ? "PASS" : "FAIL");
   va_start(ap, fmt);
   vprintf(fmt, ap);
   putchar('\n');
   fflush(stdout);
   va_end(ap);
   if (!ok)
      failures++;
}

/* Printed before the call that can take the process down, so the last line of the output names it. */
static void mark(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void mark(const char *fmt, ...)
{
   va_list ap;
   fputs("MARK ", stdout);
   va_start(ap, fmt);
   vprintf(fmt, ap);
   putchar('\n');
   fflush(stdout);
   va_end(ap);
}

static const char *vresult(VkResult r)
{
   static char buf[32];
   switch (r)
   {
      case VK_SUCCESS: return "VK_SUCCESS";
      case VK_ERROR_OUT_OF_HOST_MEMORY: return "VK_ERROR_OUT_OF_HOST_MEMORY";
      case VK_ERROR_OUT_OF_DEVICE_MEMORY: return "VK_ERROR_OUT_OF_DEVICE_MEMORY";
      case VK_ERROR_INITIALIZATION_FAILED: return "VK_ERROR_INITIALIZATION_FAILED";
      case VK_ERROR_DEVICE_LOST: return "VK_ERROR_DEVICE_LOST";
      case VK_ERROR_MEMORY_MAP_FAILED: return "VK_ERROR_MEMORY_MAP_FAILED";
      case VK_ERROR_INVALID_EXTERNAL_HANDLE: return "VK_ERROR_INVALID_EXTERNAL_HANDLE";
      case VK_ERROR_FEATURE_NOT_PRESENT: return "VK_ERROR_FEATURE_NOT_PRESENT";
      case VK_ERROR_INVALID_OPAQUE_CAPTURE_ADDRESS: return "VK_ERROR_INVALID_OPAQUE_CAPTURE_ADDRESS";
      default: snprintf(buf, sizeof buf, "VkResult %d", (int)r); return buf;
   }
}

static const char *mem_flags(VkMemoryPropertyFlags f)
{
   static char buf[128];
   buf[0] = 0;
   if (f & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) strcat(buf, "DEVICE_LOCAL ");
   if (f & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) strcat(buf, "HOST_VISIBLE ");
   if (f & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) strcat(buf, "HOST_COHERENT ");
   if (f & VK_MEMORY_PROPERTY_HOST_CACHED_BIT) strcat(buf, "HOST_CACHED ");
   if (f & VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT) strcat(buf, "LAZILY_ALLOCATED ");
   if (f & VK_MEMORY_PROPERTY_PROTECTED_BIT) strcat(buf, "PROTECTED ");
   return buf;
}

int main(int argc, char **argv)
{
   for (int i = 1; i < argc; i++)
   {
      if (!strcmp(argv[i], "--replay") && i + 1 < argc)
         replay_arg = atoi(argv[++i]);
      else if (!strcmp(argv[i], "--type") && i + 1 < argc)
         type_arg = atoi(argv[++i]);
      else if (!strcmp(argv[i], "--size") && i + 1 < argc)
         size_arg = strtoull(argv[++i], NULL, 0);
      else if (!strcmp(argv[i], "--map"))
         map_arg = true;
      else if (!strcmp(argv[i], "--at") && i + 1 < argc)
         placed_target = strtoull(argv[++i], NULL, 0);
      else if (!strcmp(argv[i], "--verbose"))
         verbose_flag = true;
      else
      {
         fprintf(stderr, "usage: %s [--replay 0|1] [--type N] [--size N] [--map] [--verbose]\n", argv[0]);
         return 2;
      }
   }
   setvbuf(stdout, NULL, _IOLBF, 0);

   say("capture-replay %s, size %llu, type %s, map %s", replay_arg ? "on" : "off",
       (unsigned long long)size_arg, type_arg < 0 ? "every type the buffer allows" : "as asked",
       map_arg ? "yes" : "no");

   /* ---- instance --------------------------------------------------------------------------- */
   uint32_t api = VK_API_VERSION_1_3;
   VkApplicationInfo app = { VK_STRUCTURE_TYPE_APPLICATION_INFO, NULL, "capture-replay-probe", 1,
                             "xdesx", 1, api };
   const char *want_ext[] = { "VK_KHR_get_physical_device_properties2" };
   uint32_t    available = 0;
   vkEnumerateInstanceExtensionProperties(NULL, &available, NULL);
   VkExtensionProperties *have = calloc(available ? available : 1, sizeof *have);
   vkEnumerateInstanceExtensionProperties(NULL, &available, have);
   for (size_t i = 0; i < sizeof want_ext / sizeof *want_ext; i++)
   {
      bool found = false;
      for (uint32_t k = 0; k < available; k++)
         if (!strcmp(have[k].extensionName, want_ext[i]))
            found = true;
      if (!found)
      {
         step("instance extension", false, "%s is not offered", want_ext[i]);
         return 1;
      }
   }
   VkInstanceCreateInfo ici = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, NULL, 0, &app, 0, NULL, 1, want_ext };
   VkInstance           instance;
   VkResult             r = vkCreateInstance(&ici, NULL, &instance);
   step("vkCreateInstance", r == VK_SUCCESS, "%s", vresult(r));
   if (r != VK_SUCCESS)
      return 1;

   uint32_t count = 0;
   vkEnumeratePhysicalDevices(instance, &count, NULL);
   if (!count)
   {
      step("physical device", false, "none");
      return 1;
   }
   VkPhysicalDevice *pds = calloc(count, sizeof *pds);
   vkEnumeratePhysicalDevices(instance, &count, pds);
   VkPhysicalDevice pd = pds[0];
   VkPhysicalDeviceProperties props;
   vkGetPhysicalDeviceProperties(pd, &props);
   say("device %s, driver %u.%u.%u, api %u.%u.%u", props.deviceName, VK_VERSION_MAJOR(props.driverVersion),
       VK_VERSION_MINOR(props.driverVersion), VK_VERSION_PATCH(props.driverVersion),
       VK_VERSION_MAJOR(props.apiVersion), VK_VERSION_MINOR(props.apiVersion),
       VK_VERSION_PATCH(props.apiVersion));

   VkPhysicalDeviceMemoryProperties mp;
   vkGetPhysicalDeviceMemoryProperties(pd, &mp);
   for (uint32_t i = 0; i < mp.memoryTypeCount; i++)
      say("memory type %u: %s", i, mem_flags(mp.memoryTypes[i].propertyFlags));

   /* ---- what the driver says about the two capture-replay features --------------------------- */
   VkPhysicalDeviceVulkan12Features sup12;
   VkPhysicalDeviceFeatures2         sup2;
   memset(&sup12, 0, sizeof sup12);
   memset(&sup2, 0, sizeof sup2);
   sup12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
   sup2.sType  = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
   sup2.pNext  = &sup12;
   vkGetPhysicalDeviceFeatures2(pd, &sup2);
   step("bufferDeviceAddress", sup12.bufferDeviceAddress == VK_TRUE, "supported: %s",
        sup12.bufferDeviceAddress ? "yes" : "no");
   step("bufferDeviceAddressCaptureReplay", true, "supported: %s (this is the feature the capture layer "
        "turns on by itself when the application asks for bufferDeviceAddress)",
        sup12.bufferDeviceAddressCaptureReplay ? "yes" : "no");
   if (replay_arg && (!sup12.bufferDeviceAddress || !sup12.bufferDeviceAddressCaptureReplay))
   {
      say("the driver cannot do what was asked - nothing to measure, --replay 0 for the application's call");
      return 1;
   }

   /* ---- device ------------------------------------------------------------------------------ */
   /* The one thing the placed layer asks of its client: that it enables VK_EXT_map_memory_placed
    * and VK_KHR_map_memory2. The layer advertises both itself and turns its emulation on for the
    * device that enables them - which is what DXVK does and why the game's log has its
    * "DD_PLACED device active" line. Without them this probe measures the driver alone. */
   uint32_t decount = 0;
   vkEnumerateDeviceExtensionProperties(pd, NULL, &decount, NULL);
   VkExtensionProperties *deavail = calloc(decount ? decount : 1, sizeof *deavail);
   vkEnumerateDeviceExtensionProperties(pd, NULL, &decount, deavail);
   const char *want[2] = { "VK_EXT_map_memory_placed", "VK_KHR_map_memory2" };
   const char *enable[2];
   uint32_t    n_enable = 0;
   for (int w = 0; w < 2; w++)
   {
      bool have = false;
      for (uint32_t i = 0; i < decount; i++)
         if (!strcmp(deavail[i].extensionName, want[w]))
            have = true;
      say("device extension %s %s", want[w], have ? "offered" : "not offered");
      if (have)
         enable[n_enable++] = want[w];
   }
   free(deavail);

   VkPhysicalDeviceMapMemoryPlacedFeaturesEXT placed;
   memset(&placed, 0, sizeof placed);
   placed.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAP_MEMORY_PLACED_FEATURES_EXT;
   if (n_enable)
   {
      VkPhysicalDeviceFeatures2 pf2;
      memset(&pf2, 0, sizeof pf2);
      pf2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
      pf2.pNext = &placed;
      vkGetPhysicalDeviceFeatures2(pd, &pf2);
      say("placed features: memoryMapPlaced=%u memoryUnmapReserve=%u", placed.memoryMapPlaced,
          placed.memoryUnmapReserve);
      placed.memoryMapRangePlaced = VK_FALSE;
   }

   VkPhysicalDeviceVulkan12Features f12;
   memset(&f12, 0, sizeof f12);
   f12.sType               = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
   f12.bufferDeviceAddress = sup12.bufferDeviceAddress;
   if (replay_arg)
      f12.bufferDeviceAddressCaptureReplay = sup12.bufferDeviceAddressCaptureReplay;
   f12.pNext = n_enable ? &placed : NULL;
   uint32_t qn = 0;
   vkGetPhysicalDeviceQueueFamilyProperties(pd, &qn, NULL);
   VkQueueFamilyProperties *qf = calloc(qn ? qn : 1, sizeof *qf);
   vkGetPhysicalDeviceQueueFamilyProperties(pd, &qn, qf);
   uint32_t qi = 0;
   for (uint32_t i = 0; i < qn; i++)
      if (qf[i].queueFlags & VK_QUEUE_GRAPHICS_BIT)
      {
         qi = i;
         break;
      }
   float                   prio = 1.0f;
   VkDeviceQueueCreateInfo qci;
   memset(&qci, 0, sizeof qci);
   qci.sType            = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
   qci.queueFamilyIndex = qi;
   qci.queueCount       = 1;
   qci.pQueuePriorities = &prio;
   VkDeviceCreateInfo dci;
   memset(&dci, 0, sizeof dci);
   dci.sType                = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
   dci.pNext                = &f12;
   dci.queueCreateInfoCount = 1;
   dci.pQueueCreateInfos    = &qci;
   dci.enabledExtensionCount   = n_enable;
   dci.ppEnabledExtensionNames = n_enable ? enable : NULL;
   VkDevice device;
   r = vkCreateDevice(pd, &dci, NULL, &device);
   step("vkCreateDevice", r == VK_SUCCESS, "%s (bufferDeviceAddress %d, captureReplay %d)", vresult(r),
        f12.bufferDeviceAddress, f12.bufferDeviceAddressCaptureReplay);
   if (r != VK_SUCCESS)
      return 1;
   PFN_vkMapMemory2KHR    map2   = (PFN_vkMapMemory2KHR)vkGetDeviceProcAddr(device, "vkMapMemory2KHR");
   PFN_vkUnmapMemory2KHR  unmap2 = (PFN_vkUnmapMemory2KHR)vkGetDeviceProcAddr(device, "vkUnmapMemory2KHR");
   say("vkMapMemory2KHR %s, vkUnmapMemory2KHR %s", map2 ? "present" : "absent", unmap2 ? "present" : "absent");

   /* ---- one buffer, then one allocation per memory type it allows --------------------------- */
   VkBufferCreateInfo bci = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, NULL, 0, size_arg,
                              VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                                  VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                  VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                              VK_SHARING_MODE_EXCLUSIVE, 0, NULL };
   VkBuffer buffer;
   r = vkCreateBuffer(device, &bci, NULL, &buffer);
   step("vkCreateBuffer", r == VK_SUCCESS, "%llu bytes, %s", (unsigned long long)size_arg, vresult(r));
   if (r != VK_SUCCESS)
      return 1;
   VkMemoryRequirements req;
   vkGetBufferMemoryRequirements(device, buffer, &req);
   say("requirements size %llu align %llu typeBits 0x%x", (unsigned long long)req.size,
       (unsigned long long)req.alignment, req.memoryTypeBits);

   for (uint32_t t = 0; t < mp.memoryTypeCount; t++)
   {
      /* --type N asks for that memory type even when this buffer could not be bound to it: this probe
       * makes the application's calls, and the placed layer decides what the driver does with them. */
      if (type_arg >= 0)
      {
         if ((uint32_t)type_arg != t)
            continue;
         if (!(req.memoryTypeBits & (1u << t)))
            say("type %u is not in this buffer's typeBits (0x%x) - asked for by name, so the allocation is "
                "the application's call shape and not a bindable one", t, req.memoryTypeBits);
      }
      else if (!(req.memoryTypeBits & (1u << t)))
         continue;
      char name[48];

      /* Without the flag the memory can still be imported as an AHardwareBuffer by the placed
       * layer; with it the allocation also has an opaque capture address. Both are DXVK's shape. */
      VkMemoryAllocateFlagsInfo flags = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO, NULL,
                                          VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT, 0 };
      if (replay_arg)
         flags.flags |= VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_CAPTURE_REPLAY_BIT;
      VkMemoryAllocateInfo info = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &flags, req.size, t };

      snprintf(name, sizeof name, "vkAllocateMemory type %u", t);
      mark("%s (flags 0x%x: DEVICE_ADDRESS%s)", name, flags.flags,
           replay_arg ? " | DEVICE_ADDRESS_CAPTURE_REPLAY" : "");
      VkDeviceMemory mem = VK_NULL_HANDLE;
      r                  = vkAllocateMemory(device, &info, NULL, &mem);
      /* The first line after the mark: if the process dies in the call, this is what is missing. */
      step(name, r == VK_SUCCESS, "%s, handle %p, %s", vresult(r), (void *)mem, mem_flags(mp.memoryTypes[t].propertyFlags));
      if (r != VK_SUCCESS)
         continue;

      /* What the capture layer does with every allocation that carries the device-address bit. */
      VkDeviceMemoryOpaqueCaptureAddressInfo oi = { VK_STRUCTURE_TYPE_DEVICE_MEMORY_OPAQUE_CAPTURE_ADDRESS_INFO,
                                                    NULL, mem };
      snprintf(name, sizeof name, "opaque address type %u", t);
      mark("%s", name);
      uint64_t opaque = vkGetDeviceMemoryOpaqueCaptureAddress(device, &oi);
      step(name, true, "0x%llx", (unsigned long long)opaque);

      if (mp.memoryTypes[t].propertyFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)
      {
         /* Informational: the buffer was never bound, so 0 here is the driver's answer for an
          * unbound buffer, not a failure. What this step is for is that the call happens at all
          * after the allocation. */
         VkBufferDeviceAddressInfo bi = { VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, NULL, buffer };
         mark("device address type %u", t);
         VkDeviceAddress addr = vkGetBufferDeviceAddress(device, &bi);
         say("device address type %u: 0x%llx (unbound buffer)", t, (unsigned long long)addr);

         if (map_arg)
         {
            /* The placed map Wine asks for: the application picks the address (0x10000000 is the one
             * a 32-bit process gets), and the placed layer answers with an alias of the blob it
             * imported in vkAllocateMemory. */
            snprintf(name, sizeof name, "placed map type %u", t);
            mark("%s at 0x%x", name, placed_target);
            void *p = NULL;
            if (map2)
            {
               VkMemoryMapPlacedInfoEXT pinfo;
               memset(&pinfo, 0, sizeof pinfo);
               pinfo.sType        = VK_STRUCTURE_TYPE_MEMORY_MAP_PLACED_INFO_EXT;
               pinfo.pPlacedAddress = (void *)(uintptr_t)placed_target;
               VkMemoryMapInfoKHR minfo;
               memset(&minfo, 0, sizeof minfo);
               minfo.sType     = VK_STRUCTURE_TYPE_MEMORY_MAP_INFO_KHR;
               minfo.pNext     = &pinfo;
               minfo.memory    = mem;
               minfo.offset    = 0;
               minfo.size      = VK_WHOLE_SIZE;
               VkResult mr     = map2(device, &minfo, &p);
               step(name, mr == VK_SUCCESS, "%s at %p", vresult(mr), p);
               if (mr == VK_SUCCESS)
               {
                  if (p)
                     memset(p, 0xa5, 64);
                  snprintf(name, sizeof name, "unmap2 placed type %u", t);
                  mark("%s", name);
                  VkMemoryUnmapInfoKHR uinfo;
                  memset(&uinfo, 0, sizeof uinfo);
                  uinfo.sType  = VK_STRUCTURE_TYPE_MEMORY_UNMAP_INFO_KHR;
                  uinfo.memory = mem;
                  VkResult ur  = unmap2 ? unmap2(device, &uinfo) : VK_SUCCESS;
                  step(name, ur == VK_SUCCESS, "%s", vresult(ur));
               }
            }
            else
            {
               VkResult mr = vkMapMemory(device, mem, 0, VK_WHOLE_SIZE, 0, &p);
               step(name, mr == VK_SUCCESS, "no vkMapMemory2KHR: plain vkMapMemory %s at %p", vresult(mr), p);
               if (mr == VK_SUCCESS)
                  vkUnmapMemory(device, mem);
            }
         }
      }

      snprintf(name, sizeof name, "vkFreeMemory type %u", t);
      mark("%s", name);
      vkFreeMemory(device, mem, NULL);
      step(name, true, "freed");
   }

   vkDestroyBuffer(device, buffer, NULL);
   vkDestroyDevice(device, NULL);
   vkDestroyInstance(instance, NULL);
   printf("VERDICT %s - %d failure(s)\n", failures ? "FAIL" : "PASS", failures);
   return failures ? 1 : 0;
}
