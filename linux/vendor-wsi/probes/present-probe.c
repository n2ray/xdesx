// SPDX-License-Identifier: MIT
//
// xdesx: does a Vulkan client's X11 presentation under the vendor ICD complete - and does the swapchain keep
// handing images back? One run, every wait bounded, one PASS/FAIL line per step.
//
// Written for round 103 (Townscaper hangs after loading under the Qualcomm driver, nothing spinning): the shape
// asked for here is the shape DXVK asks for, because the layer's X11 modules treat a second client differently
// from the first. DXVK (v3.1.x, what DroidDeck-Proton ships) creates the surface through wine, takes
// minImageCount + 1 images, presents FIFO, chains VkPresentIdKHR and VkSwapchainPresentFenceInfoKHR, waits on the
// present fence after every present and on vkWaitForPresentKHR on its own "dxvk-frame" thread, and blocks in
// vkAcquireNextImageKHR with an infinite timeout until a Presented image comes back.
//
// Every one of those waits is done here with a timeout instead, so a present that never completes, a fence that
// never signals or an image that is never recycled is a line in the output and an exit code, not a hang. The
// layer's own diagnostics (xdesx-ahb: ...) go to stderr beside these lines.
//
// Build on the phone (the image has libvulkan1, not libvulkan-dev):
//   gcc -O2 -Wall -Wextra -std=gnu11 -I <dir holding vulkan/> present-probe.c -l:libvulkan.so.1 -lX11 -o present-probe
// Run from the desktop's terminal of a vendor session (xdesk-session has already sourced xdesk-gpu-env). The window
// is 320x200 at 48,48 unless --size asks for another: at the desktop's own size the swapchain is the one a fullscreen
// game gets (round 105: four 2560x1600 AHardwareBuffers, not four 320x200 ones), which is the half this probe can
// measure without a game.
//
// Round 125 shapes, because the layer's own presentation extensions are now the suspect and each can be taken away
// from either side: --inflight N keeps N frames on the GPU (DXVK keeps one slot per swapchain image), --id2 asks for
// the present id/wait version 2, --no-wait drops the present id and its wait, --no-maintenance drops the present
// fence. --seconds N runs against the clock instead of a frame count, so a loss that arrives "about 20 s in" is
// inside the run. --features prints what the layer answers for the five feature structs and exits: that is how a
// XDESX_WSI_HIDE_EXT switch is read on a phone without a desktop.
//
// Exit: 0 verdict PASS, 1 FAIL, 3 LOST (VK_ERROR_DEVICE_LOST - the verdict this probe exists for).

#define VK_USE_PLATFORM_XLIB_KHR
#include <vulkan/vulkan.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>

#include <errno.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define ACQUIRE_NS 500000000ull
#define GPU_NS     500000000ull
#define PRESENT_NS 500000000ull

enum
{
   EXIT_OK = 0,
   EXIT_FAIL = 1,
   EXIT_LOST = 3
};

static int failures;
/* VK_ERROR_DEVICE_LOST, seen anywhere: the verdict this round is about, and a different exit code so a runner
 * can tell "the device died" from "a wait did not finish". */
static bool device_lost;

static int64_t now_ns(void)
{
   struct timespec t;
   clock_gettime(CLOCK_MONOTONIC, &t);
   return (int64_t) t.tv_sec * 1000000000 + t.tv_nsec;
}

static void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void say(const char *fmt, ...)
{
   va_list args;
   va_start(args, fmt);
   vfprintf(stdout, fmt, args);
   va_end(args);
   fputc('\n', stdout);
   fflush(stdout);
}

static void pass(const char *step, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void pass(const char *step, const char *fmt, ...)
{
   va_list args;
   printf("STEP %-14s PASS ", step);
   va_start(args, fmt);
   vprintf(fmt, args);
   va_end(args);
   fputc('\n', stdout);
   fflush(stdout);
}

static void fail(const char *step, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void fail(const char *step, const char *fmt, ...)
{
   va_list args;
   printf("STEP %-14s FAIL ", step);
   va_start(args, fmt);
   vprintf(fmt, args);
   va_end(args);
   fputc('\n', stdout);
   fflush(stdout);
   ++failures;
}

static void note(const char *step, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void note(const char *step, const char *fmt, ...)
{
   va_list args;
   printf("STEP %-14s NOTE ", step);
   va_start(args, fmt);
   vprintf(fmt, args);
   va_end(args);
   fputc('\n', stdout);
   fflush(stdout);
}

static const char *result_name(VkResult r)
{
   switch (r)
   {
   case VK_SUCCESS: return "VK_SUCCESS";
   case VK_NOT_READY: return "VK_NOT_READY";
   case VK_TIMEOUT: return "VK_TIMEOUT";
   case VK_SUBOPTIMAL_KHR: return "VK_SUBOPTIMAL_KHR";
   case VK_ERROR_OUT_OF_DATE_KHR: return "VK_ERROR_OUT_OF_DATE_KHR";
   case VK_ERROR_SURFACE_LOST_KHR: return "VK_ERROR_SURFACE_LOST_KHR";
   case VK_ERROR_DEVICE_LOST: return "VK_ERROR_DEVICE_LOST";
   case VK_ERROR_INITIALIZATION_FAILED: return "VK_ERROR_INITIALIZATION_FAILED";
   case VK_ERROR_FEATURE_NOT_PRESENT: return "VK_ERROR_FEATURE_NOT_PRESENT";
   case VK_ERROR_FORMAT_NOT_SUPPORTED: return "VK_ERROR_FORMAT_NOT_SUPPORTED";
   case VK_ERROR_EXTENSION_NOT_PRESENT: return "VK_ERROR_EXTENSION_NOT_PRESENT";
   case VK_ERROR_OUT_OF_DEVICE_MEMORY: return "VK_ERROR_OUT_OF_DEVICE_MEMORY";
   default: return "VkResult?";
   }
}

// What the layer and the server are asked about before anything is created: the environment decides which of the
// layer's X11 modules runs, so it belongs in the output of every run.
static void print_environment(void)
{
   const char *names[] = {"XDESX_VENDOR_VULKAN", "XDESX_GPU_DIR", "XDESX_AHB_WSI", "XDESX_KOPPER",
                          "XDESX_WINE_PLACED", "VK_DRIVER_FILES", "VK_ICD_FILENAMES", "VK_INSTANCE_LAYERS",
                          "VK_LOADER_LAYERS_ENABLE", "VK_LOADER_LAYERS_DISABLE", "VK_ADD_LAYER_PATH",
                          "HYBRIS_ANDROID_SDK_VERSION", "DISPLAY", "XAUTHORITY", "WSI_X11_FORCE_SHM"};
   for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); ++i)
   {
      const char *v = getenv(names[i]);
      say("env         %-26s %s", names[i], v ? v : "(unset)");
   }
}

// The desktop's two root properties: the frame cap the layer paces presents to, and which display the desktop is
// on. Both are written by the X server, and both change what a present does.
static void print_root_properties(Display *display)
{
   const char *names[] = {"_XDESX_FRAME_CAP", "_XDESX_TARGET_DISPLAY"};
   Window root = DefaultRootWindow(display);
   for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); ++i)
   {
      Atom atom = XInternAtom(display, names[i], True);
      Atom type = None;
      int format = 0;
      unsigned long count = 0, after = 0;
      unsigned char *data = NULL;
      if (atom == None)
      {
         say("root        %-26s (atom does not exist)", names[i]);
         continue;
      }
      if (XGetWindowProperty(display, root, atom, 0, 1, False, AnyPropertyType, &type, &format, &count, &after,
                             &data) != Success ||
          data == NULL)
      {
         say("root        %-26s (not set)", names[i]);
         continue;
      }
      if (format == 32)
         say("root        %-26s %lu", names[i], *(unsigned long *) data);
      else
         say("root        %-26s %.32s", names[i], (char *) data);
      XFree(data);
   }
}

static void print_extensions(Display *display)
{
   // The layer itself asks the server for DRI3 1.2 and Present 1.0 before it presents a swapchain image; what it
   // gets decides whether the AHB path is used at all.
   int count = 0;
   char **names = XListExtensions(display, &count);
   bool dri3 = false, present = false, shm = false;
   for (int i = 0; i < count; ++i)
   {
      if (!strcmp(names[i], "DRI3")) dri3 = true;
      if (!strcmp(names[i], "Present")) present = true;
      if (!strcmp(names[i], "MIT-SHM")) shm = true;
   }
   say("server      DRI3=%d Present=%d MIT-SHM=%d (%d extensions)", dri3, present, shm, count);
   if (names) XFreeExtensionList(names);
}

typedef struct context
{
   Display *display;
   Window window;
   VkInstance instance;
   VkSurfaceKHR surface;
   VkPhysicalDevice gpu;
   VkDevice device;
   VkQueue queue;
   uint32_t family;
   VkCommandPool pool;
   VkSwapchainKHR chain;
   VkFormat format;
   VkColorSpaceKHR colorspace;
   VkExtent2D extent;
   uint32_t image_count;
   VkImage *images;
} context;

static bool make_instance(context *c, bool need_present_wait, bool need_maintenance)
{
   uint32_t available = 0;
   if (vkEnumerateInstanceExtensionProperties(NULL, &available, NULL) != VK_SUCCESS || !available)
   {
      fail("instance", "no instance extensions enumerated");
      return false;
   }
   VkExtensionProperties *props = calloc(available, sizeof(*props));
   vkEnumerateInstanceExtensionProperties(NULL, &available, props);
   bool surface_ext = false, xlib_ext = false;
   say("loader      %u instance extensions", available);
   for (uint32_t i = 0; i < available; ++i)
   {
      if (!strcmp(props[i].extensionName, VK_KHR_SURFACE_EXTENSION_NAME)) surface_ext = true;
      if (!strcmp(props[i].extensionName, VK_KHR_XLIB_SURFACE_EXTENSION_NAME)) xlib_ext = true;
   }
   free(props);
   if (!surface_ext || !xlib_ext)
   {
      fail("instance", "the loader offers no %s / %s", VK_KHR_SURFACE_EXTENSION_NAME,
           VK_KHR_XLIB_SURFACE_EXTENSION_NAME);
      return false;
   }

   const char *extensions[] = {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_XLIB_SURFACE_EXTENSION_NAME};
   VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
                            .pApplicationName = "xdesx-present-probe",
                            .pEngineName = "present-probe",
                            .apiVersion = VK_API_VERSION_1_2};
   VkInstanceCreateInfo info = {.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
                                .pApplicationInfo = &app,
                                .enabledExtensionCount = 2,
                                .ppEnabledExtensionNames = extensions};
   VkResult r = vkCreateInstance(&info, NULL, &c->instance);
   if (r != VK_SUCCESS)
   {
      fail("instance", "vkCreateInstance: %s", result_name(r));
      return false;
   }

   // Which layers are in the instance: the WSI layer must be one of them or nothing X11 exists for this ICD.
   uint32_t layers = 0;
   vkEnumerateInstanceLayerProperties(&layers, NULL);
   VkLayerProperties *layer_props = calloc(layers ? layers : 1, sizeof(*layer_props));
   vkEnumerateInstanceLayerProperties(&layers, layer_props);
   bool wsi = false;
   for (uint32_t i = 0; i < layers; ++i)
   {
      say("layer       %s (%u)", layer_props[i].layerName, layer_props[i].implementationVersion);
      if (!strcmp(layer_props[i].layerName, "VK_LAYER_window_system_integration")) wsi = true;
   }
   free(layer_props);
   if (wsi)
      pass("instance", "%u layers, the X11 WSI layer among them", layers);
   else
      fail("instance", "%u layers, no VK_LAYER_window_system_integration: no Vulkan client can have an X11 surface",
           layers);
   (void) need_present_wait;
   (void) need_maintenance;
   return true;
}

static bool make_surface(context *c)
{
   VkXlibSurfaceCreateInfoKHR info = {.sType = VK_STRUCTURE_TYPE_XLIB_SURFACE_CREATE_INFO_KHR,
                                      .dpy = c->display,
                                      .window = c->window};
   VkResult r = vkCreateXlibSurfaceKHR(c->instance, &info, NULL, &c->surface);
   if (r != VK_SUCCESS)
   {
      fail("surface", "vkCreateXlibSurfaceKHR: %s", result_name(r));
      return false;
   }
   pass("surface", "xlib surface on a %dx%d window", c->extent.width, c->extent.height);
   return true;
}

static bool pick_gpu(context *c)
{
   uint32_t count = 0;
   VkResult r = vkEnumeratePhysicalDevices(c->instance, &count, NULL);
   if (r != VK_SUCCESS || !count)
   {
      fail("device", "vkEnumeratePhysicalDevices: %s", count ? result_name(r) : "no Vulkan device");
      return false;
   }
   VkPhysicalDevice *gpus = calloc(count, sizeof(*gpus));
   vkEnumeratePhysicalDevices(c->instance, &count, gpus);
   for (uint32_t i = 0; i < count; ++i)
   {
      VkPhysicalDeviceProperties props = {};
      vkGetPhysicalDeviceProperties(gpus[i], &props);
      VkPhysicalDeviceDriverProperties driver = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
      VkPhysicalDeviceProperties2 props2 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &driver};
      vkGetPhysicalDeviceProperties2(gpus[i], &props2);
      say("device      %u: %s driverID=%d api=%u.%u.%u %s", i, props.deviceName, driver.driverID,
          VK_API_VERSION_MAJOR(props.apiVersion), VK_API_VERSION_MINOR(props.apiVersion),
          VK_API_VERSION_PATCH(props.apiVersion), driver.driverName);

      uint32_t families = 0;
      vkGetPhysicalDeviceQueueFamilyProperties(gpus[i], &families, NULL);
      VkQueueFamilyProperties *queue_props = calloc(families, sizeof(*queue_props));
      vkGetPhysicalDeviceQueueFamilyProperties(gpus[i], &families, queue_props);
      uint32_t chosen = UINT32_MAX;
      for (uint32_t f = 0; f < families; ++f)
      {
         VkBool32 supported = VK_FALSE;
         vkGetPhysicalDeviceSurfaceSupportKHR(gpus[i], f, c->surface, &supported);
         if (supported && (queue_props[f].queueFlags & VK_QUEUE_GRAPHICS_BIT))
         {
            chosen = f;
            break;
         }
      }
      free(queue_props);
      if (chosen == UINT32_MAX)
      {
         note("device", "  no graphics+present queue");
         continue;
      }
      c->gpu = gpus[i];
      c->family = chosen;
      break;
   }
   free(gpus);
   if (c->gpu == VK_NULL_HANDLE)
   {
      fail("device", "no device has a graphics queue that presents to this surface");
      return false;
   }

   VkPhysicalDeviceProperties props = {};
   vkGetPhysicalDeviceProperties(c->gpu, &props);
   VkPhysicalDeviceDriverProperties driver = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
   VkPhysicalDeviceProperties2 props2 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &driver};
   vkGetPhysicalDeviceProperties2(c->gpu, &props2);
   pass("device", "%s, %s, driver %u", props.deviceName, driver.driverName, props.driverVersion);
   return true;
}

static bool query_surface(context *c)
{
   VkSurfaceCapabilitiesKHR caps = {};
   VkResult r = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(c->gpu, c->surface, &caps);
   if (r != VK_SUCCESS)
   {
      fail("caps", "vkGetPhysicalDeviceSurfaceCapabilitiesKHR: %s", result_name(r));
      return false;
   }
   say("caps        imageCount %u..%u extent %ux%u usage=0x%x transform=0x%x composite=0x%x",
       caps.minImageCount, caps.maxImageCount, caps.currentExtent.width, caps.currentExtent.height,
       caps.supportedUsageFlags, caps.currentTransform, caps.supportedCompositeAlpha);

   uint32_t formats = 0;
   vkGetPhysicalDeviceSurfaceFormatsKHR(c->gpu, c->surface, &formats, NULL);
   VkSurfaceFormatKHR *format_props = calloc(formats ? formats : 1, sizeof(*format_props));
   vkGetPhysicalDeviceSurfaceFormatsKHR(c->gpu, c->surface, &formats, format_props);
   c->format = VK_FORMAT_UNDEFINED;
   c->colorspace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
   for (uint32_t i = 0; i < formats; ++i)
   {
      say("format      %d colorspace=%d", format_props[i].format, format_props[i].colorSpace);
      if (c->format == VK_FORMAT_UNDEFINED && (format_props[i].format == VK_FORMAT_B8G8R8A8_UNORM ||
                                               format_props[i].format == VK_FORMAT_R8G8B8A8_UNORM))
      {
         c->format = format_props[i].format;
         c->colorspace = format_props[i].colorSpace;
      }
   }
   free(format_props);

   uint32_t modes = 0;
   vkGetPhysicalDeviceSurfacePresentModesKHR(c->gpu, c->surface, &modes, NULL);
   VkPresentModeKHR *mode_props = calloc(modes ? modes : 1, sizeof(*mode_props));
   vkGetPhysicalDeviceSurfacePresentModesKHR(c->gpu, c->surface, &modes, mode_props);
   bool fifo = false;
   for (uint32_t i = 0; i < modes; ++i)
   {
      say("present     mode %d", mode_props[i]);
      if (mode_props[i] == VK_PRESENT_MODE_FIFO_KHR) fifo = true;
   }
   free(mode_props);

   if (c->format == VK_FORMAT_UNDEFINED)
   {
      fail("caps", "no 8-bit BGRA/RGBA swapchain format offered");
      return false;
   }
   if (!fifo)
   {
      fail("caps", "FIFO is not offered - a Vulkan client cannot present here");
      return false;
   }
   if (!(caps.supportedUsageFlags & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT))
   {
      fail("caps", "no COLOR_ATTACHMENT usage: nothing can be rendered into a swapchain image");
      return false;
   }
   c->extent = caps.currentExtent;
   if (c->extent.width == UINT32_MAX || !c->extent.width || !c->extent.height)
   {
      c->extent.width = 320;
      c->extent.height = 200;
   }
   pass("caps", "format %d, %ux%u, minImageCount %u", c->format, c->extent.width, c->extent.height,
        caps.minImageCount);
   (void) r;
   return true;
}

typedef struct features
{
   bool present_id;
   bool present_wait;
   bool present_id2;
   bool present_wait2;
   bool maintenance;
   bool present_timing;
   // vkWaitForPresentKHR and its version 2 are extension commands: the loader exports no trampoline for them, so
   // they come from the device's proc address once the device exists.
   PFN_vkWaitForPresentKHR wait_present;
   PFN_vkWaitForPresent2KHR wait_present2;
} features;

// What a shape asks for. The layer can now answer a group as absent (XDESX_WSI_HIDE_EXT), and these options are
// the same choice from this side: a client that does not enable a group cannot use it either way, so one binary
// measures every shape in a single run - no layer rebuild, no second build of the probe.
typedef struct options
{
   uint32_t frames;
   uint32_t seconds;
   uint32_t inflight;
   bool id2;              // present id/wait version 2 instead of version 1
   bool no_wait;          // no present id at all: no VkPresentIdKHR, no vkWaitForPresentKHR
   bool no_maintenance;   // no swapchain maintenance1: no present fence, no present mode chain
} options;

static bool make_device(context *c, features *f, const options *o);

static bool make_device(context *c, features *f, const options *o)
{
   VkPhysicalDevicePresentIdFeaturesKHR present_id = {
      .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_ID_FEATURES_KHR};
   VkPhysicalDevicePresentWaitFeaturesKHR present_wait = {
      .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_WAIT_FEATURES_KHR};
   VkPhysicalDevicePresentId2FeaturesKHR present_id2 = {
      .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_ID_2_FEATURES_KHR};
   VkPhysicalDevicePresentWait2FeaturesKHR present_wait2 = {
      .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_WAIT_2_FEATURES_KHR};
   VkPhysicalDeviceSwapchainMaintenance1FeaturesKHR maintenance = {
      .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SWAPCHAIN_MAINTENANCE_1_FEATURES_KHR};
   VkPhysicalDevicePresentTimingFeaturesEXT present_timing = {
      .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_TIMING_FEATURES_EXT};
   VkPhysicalDeviceFeatures2 features = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,
                                         .pNext = &present_id};
   present_id.pNext = &present_wait;
   present_wait.pNext = &present_id2;
   present_id2.pNext = &present_wait2;
   present_wait2.pNext = &maintenance;
   maintenance.pNext = &present_timing;
   vkGetPhysicalDeviceFeatures2(c->gpu, &features);
   f->present_id = present_id.presentId == VK_TRUE;
   f->present_wait = present_wait.presentWait == VK_TRUE;
   f->present_id2 = present_id2.presentId2 == VK_TRUE;
   f->present_wait2 = present_wait2.presentWait2 == VK_TRUE;
   f->maintenance = maintenance.swapchainMaintenance1 == VK_TRUE;
   f->present_timing = present_timing.presentTiming == VK_TRUE;
   say("feature     presentId=%d presentWait=%d presentId2=%d presentWait2=%d swapchainMaintenance1=%d "
       "presentTiming=%d",
       f->present_id, f->present_wait, f->present_id2, f->present_wait2, f->maintenance, f->present_timing);

   // What this run uses: the version the shape asks for, and nothing the layer reported absent.
   const bool use_id2 = o->id2 && !o->no_wait && f->present_id2;
   const bool use_id = !o->id2 && !o->no_wait && f->present_id;
   const bool use_wait2 = use_id2 && f->present_wait2;
   const bool use_wait = use_id && f->present_wait;
   const bool use_maintenance = !o->no_maintenance && f->maintenance;

   uint32_t count = 0;
   vkEnumerateDeviceExtensionProperties(c->gpu, NULL, &count, NULL);
   VkExtensionProperties *ext_props = calloc(count ? count : 1, sizeof(*ext_props));
   vkEnumerateDeviceExtensionProperties(c->gpu, NULL, &count, ext_props);
   const char *wanted[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME,
                           VK_KHR_PRESENT_ID_EXTENSION_NAME,
                           VK_KHR_PRESENT_ID_2_EXTENSION_NAME,
                           VK_KHR_PRESENT_WAIT_EXTENSION_NAME,
                           VK_KHR_PRESENT_WAIT_2_EXTENSION_NAME,
                           VK_KHR_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME};
   bool present[sizeof(wanted) / sizeof(wanted[0])] = {false};
   for (size_t w = 0; w < sizeof(wanted) / sizeof(wanted[0]); ++w)
   {
      for (uint32_t i = 0; i < count; ++i)
      {
         if (!strcmp(ext_props[i].extensionName, wanted[w]))
         {
            present[w] = true;
            break;
         }
      }
   }
   free(ext_props);
   if (!present[0])
   {
      fail("device", "the ICD does not offer VK_KHR_swapchain");
      return false;
   }

   const char *enabled[6];
   uint32_t enabled_count = 0;
   enabled[enabled_count++] = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
   if (use_id2 && present[2]) enabled[enabled_count++] = VK_KHR_PRESENT_ID_2_EXTENSION_NAME;
   if (use_id && present[1]) enabled[enabled_count++] = VK_KHR_PRESENT_ID_EXTENSION_NAME;
   if (use_wait2 && present[4]) enabled[enabled_count++] = VK_KHR_PRESENT_WAIT_2_EXTENSION_NAME;
   if (use_wait && present[3]) enabled[enabled_count++] = VK_KHR_PRESENT_WAIT_EXTENSION_NAME;
   if (use_maintenance && present[5]) enabled[enabled_count++] = VK_KHR_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME;

   VkPhysicalDeviceFeatures2 enabled_features = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
   void **link = &enabled_features.pNext;
   if (use_id)
   {
      present_id.presentId = VK_TRUE;
      present_id.pNext = NULL;
      *link = &present_id;
      link = &present_id.pNext;
   }
   if (use_wait)
   {
      present_wait.presentWait = VK_TRUE;
      present_wait.pNext = NULL;
      *link = &present_wait;
      link = &present_wait.pNext;
   }
   if (use_id2)
   {
      present_id2.presentId2 = VK_TRUE;
      present_id2.pNext = NULL;
      *link = &present_id2;
      link = &present_id2.pNext;
   }
   if (use_wait2)
   {
      present_wait2.presentWait2 = VK_TRUE;
      present_wait2.pNext = NULL;
      *link = &present_wait2;
      link = &present_wait2.pNext;
   }
   if (use_maintenance)
   {
      maintenance.swapchainMaintenance1 = VK_TRUE;
      maintenance.pNext = NULL;
      *link = &maintenance;
   }

   float priority = 1.0f;
   VkDeviceQueueCreateInfo queue = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
                                    .queueFamilyIndex = c->family,
                                    .queueCount = 1,
                                    .pQueuePriorities = &priority};
   VkDeviceCreateInfo info = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
                              .pNext = enabled_features.pNext ? enabled_features.pNext : NULL,
                              .queueCreateInfoCount = 1,
                              .pQueueCreateInfos = &queue,
                              .enabledExtensionCount = enabled_count,
                              .ppEnabledExtensionNames = enabled};
   VkResult r = vkCreateDevice(c->gpu, &info, NULL, &c->device);
   if (r != VK_SUCCESS)
   {
      fail("device", "vkCreateDevice: %s", result_name(r));
      return false;
   }
   vkGetDeviceQueue(c->device, c->family, 0, &c->queue);
   f->wait_present = (PFN_vkWaitForPresentKHR) vkGetDeviceProcAddr(c->device, "vkWaitForPresentKHR");
   f->wait_present2 = (PFN_vkWaitForPresent2KHR) vkGetDeviceProcAddr(c->device, "vkWaitForPresent2KHR");
   f->present_id = use_id;
   f->present_wait = use_wait && f->wait_present != NULL;
   f->present_id2 = use_id2;
   f->present_wait2 = use_wait2 && f->wait_present2 != NULL;
   f->maintenance = use_maintenance;
   VkCommandPoolCreateInfo pool = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
                                   .queueFamilyIndex = c->family};
   if (vkCreateCommandPool(c->device, &pool, NULL, &c->pool) != VK_SUCCESS)
   {
      fail("device", "vkCreateCommandPool failed");
      return false;
   }
   pass("device", "device with %u extensions (presentId%s=%d, presentWait%s=%d, maintenance1=%d)", enabled_count,
        o->id2 ? "2" : "", f->present_id || f->present_id2, o->id2 ? "2" : "", f->present_wait || f->present_wait2,
        f->maintenance);
   return true;
}

static bool make_swapchain(context *c, const features *f, const options *o)
{
   VkSurfaceCapabilitiesKHR caps = {};
   vkGetPhysicalDeviceSurfaceCapabilitiesKHR(c->gpu, c->surface, &caps);
   // What DXVK asks for: one more than the minimum, FIFO, colour-attachment and transfer-destination only, no
   // storage (the layer's AHB path refuses storage in get_surface_capabilities).
   uint32_t images = caps.minImageCount + 1;
   if (caps.maxImageCount && images > caps.maxImageCount) images = caps.maxImageCount;
   VkCompositeAlphaFlagBitsKHR alpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
   if (!(caps.supportedCompositeAlpha & alpha)) alpha = (VkCompositeAlphaFlagBitsKHR) (caps.supportedCompositeAlpha & -caps.supportedCompositeAlpha);
   VkSwapchainCreateFlagsKHR flags = 0;
   if (o->id2 && f->present_id2 && f->present_wait2)
   {
      // The version 2 pair is opt-in per swapchain: without these flags vkWaitForPresent2KHR is not the
      // command the spec says the swapchain supports (DXVK sets them from the surface's own capabilities).
      flags |= VK_SWAPCHAIN_CREATE_PRESENT_ID_2_BIT_KHR | VK_SWAPCHAIN_CREATE_PRESENT_WAIT_2_BIT_KHR;
   }
   VkSwapchainCreateInfoKHR info = {
      .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
      .flags = flags,
      .surface = c->surface,
      .minImageCount = images,
      .imageFormat = c->format,
      .imageColorSpace = c->colorspace,
      .imageExtent = c->extent,
      .imageArrayLayers = 1,
      .imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
      .imageSharingMode = VK_SHARING_MODE_EXCLUSIVE,
      .preTransform = caps.currentTransform,
      .compositeAlpha = alpha,
      .presentMode = VK_PRESENT_MODE_FIFO_KHR,
      .clipped = VK_TRUE};
   int64_t start = now_ns();
   VkResult r = vkCreateSwapchainKHR(c->device, &info, NULL, &c->chain);
   int64_t took = now_ns() - start;
   if (r != VK_SUCCESS)
   {
      fail("swapchain", "vkCreateSwapchainKHR(%ux%u, %u images, FIFO): %s after %lld ms", c->extent.width,
           c->extent.height, images, result_name(r), (long long) (took / 1000000));
      return false;
   }
   vkGetSwapchainImagesKHR(c->device, c->chain, &c->image_count, NULL);
   c->images = calloc(c->image_count ? c->image_count : 1, sizeof(*c->images));
   vkGetSwapchainImagesKHR(c->device, c->chain, &c->image_count, c->images);
   pass("swapchain", "%u images in %lld ms", c->image_count, (long long) (took / 1000000));
   if (c->image_count < 2)
      note("swapchain", "fewer than two images: presents cannot overlap");
   return true;
}

typedef struct frame_stats
{
   uint32_t presented;
   uint32_t acquire_timeouts;
   uint32_t gpu_timeouts;
   uint32_t present_errors;
   uint32_t fence_timeouts;
   uint32_t wait_timeouts;
   int64_t acquire_worst;
   int64_t wait_worst;
   uint32_t stall_frame;
} frame_stats;

typedef struct slot
{
   VkSemaphore acquired;
   VkSemaphore rendered;
   VkFence submitted;
   VkFence present_fence;
} slot;

// A device loss anywhere is this round's verdict, not a failed step: mark it and let main say so once.
static bool lost(const char *step, uint32_t frame, VkResult r)
{
   device_lost = true;
   fail(step, "frame %u: %s - the device is gone", frame + 1, result_name(r));
   return false;
}

// One frame as DXVK presents it: acquire with a wait, submit, present with the present id and the present fence
// chained on - and no wait here. DXVK waits on a slot's present fence when it is about to use that slot again, and
// runs its vkWaitForPresentKHR from its own "dxvk-frame" thread; run_frames makes both of those waits one frame
// later, which is the overlap a present fence that signals early or never would show up in.
static bool present_frame(context *c, const features *f, const slot *s, uint32_t index, VkCommandBuffer cmd,
                          frame_stats *stats)
{
   int64_t start = now_ns();
   uint32_t image = 0;
   VkResult r = vkAcquireNextImageKHR(c->device, c->chain, ACQUIRE_NS, s->acquired, VK_NULL_HANDLE, &image);
   int64_t waited = now_ns() - start;
   if (waited > stats->acquire_worst) stats->acquire_worst = waited;
   if (r == VK_ERROR_DEVICE_LOST)
   {
      ++stats->acquire_timeouts;
      return lost("acquire", index, r);
   }
   if (r == VK_TIMEOUT)
   {
      // The signature of round 103: no PresentIdleNotify for any image, so the swapchain never hands one back.
      ++stats->acquire_timeouts;
      if (!stats->stall_frame) stats->stall_frame = index + 1;
      fail("acquire", "frame %u did not get an image within %u ms (%u presented before it)", index + 1,
           (unsigned) (ACQUIRE_NS / 1000000), stats->presented);
      return false;
   }
   if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR)
   {
      fail("acquire", "frame %u: %s", index + 1, result_name(r));
      return false;
   }

   vkResetCommandBuffer(cmd, 0);
   VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                                     .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
   vkBeginCommandBuffer(cmd, &begin);
   VkImageMemoryBarrier barrier = {
      .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
      .srcAccessMask = 0,
      .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
      .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
      .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
      .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
      .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
      .image = c->images[image],
      .subresourceRange = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .levelCount = 1, .layerCount = 1}};
   vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0,
                        NULL, 1, &barrier);
   bool green = (index % 2) == 0;
   VkClearColorValue color = {.float32 = {green ? 0.0f : 1.0f, green ? 1.0f : 0.0f, 0.0f, 1.0f}};
   vkCmdClearColorImage(cmd, c->images[image], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &color, 1,
                        &barrier.subresourceRange);
   barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
   barrier.dstAccessMask = 0;
   barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
   barrier.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
   vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, NULL, 0,
                        NULL, 1, &barrier);
   vkEndCommandBuffer(cmd);

   VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
                          .waitSemaphoreCount = 1,
                          .pWaitSemaphores = &s->acquired,
                          .pWaitDstStageMask = (VkPipelineStageFlags[]){VK_PIPELINE_STAGE_TRANSFER_BIT},
                          .commandBufferCount = 1,
                          .pCommandBuffers = &cmd,
                          .signalSemaphoreCount = 1,
                          .pSignalSemaphores = &s->rendered};
   vkResetFences(c->device, 1, &s->submitted);
   r = vkQueueSubmit(c->queue, 1, &submit, s->submitted);
   if (r != VK_SUCCESS)
      return r == VK_ERROR_DEVICE_LOST ? lost("submit", index, r)
                                      : (fail("submit", "frame %u: %s", index + 1, result_name(r)), false);

   uint64_t present_id = index + 1;
   VkPresentIdKHR id_info = {.sType = VK_STRUCTURE_TYPE_PRESENT_ID_KHR,
                             .swapchainCount = 1,
                             .pPresentIds = &present_id};
   VkPresentId2KHR id2_info = {.sType = VK_STRUCTURE_TYPE_PRESENT_ID_2_KHR,
                               .swapchainCount = 1,
                               .pPresentIds = &present_id};
   VkSwapchainPresentFenceInfoKHR fence_info = {.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_FENCE_INFO_KHR,
                                                .swapchainCount = 1,
                                                .pFences = &s->present_fence};
   VkPresentInfoKHR present = {.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
                               .waitSemaphoreCount = 1,
                               .pWaitSemaphores = &s->rendered,
                               .swapchainCount = 1,
                               .pSwapchains = &c->chain,
                               .pImageIndices = &image};
   if (f->maintenance)
   {
      vkResetFences(c->device, 1, &s->present_fence);
      fence_info.pNext = present.pNext;
      present.pNext = &fence_info;
   }
   if (f->present_id)
   {
      id_info.pNext = present.pNext;
      present.pNext = &id_info;
   }
   else if (f->present_id2)
   {
      id2_info.pNext = present.pNext;
      present.pNext = &id2_info;
   }
   r = vkQueuePresentKHR(c->queue, &present);
   if (r < 0)
   {
      ++stats->present_errors;
      return r == VK_ERROR_DEVICE_LOST ? lost("present", index, r)
                                      : (fail("present", "frame %u: %s", index + 1, result_name(r)), false);
   }
   ++stats->presented;
   return true;
}

// The two waits DXVK makes later: the present fence of the slot it is about to reuse, and vkWaitForPresentKHR for
// the present id of the frame whose slot is being reused. Both have a timeout here; DXVK's present wait has none.
static bool wait_for_present_frame(context *c, const features *f, const slot *s, uint32_t older, frame_stats *stats)
{
   if (f->maintenance)
   {
      VkResult r = vkWaitForFences(c->device, 1, &s->present_fence, VK_TRUE, PRESENT_NS);
      if (r == VK_ERROR_DEVICE_LOST)
         return lost("fence", older, r);
      if (r != VK_SUCCESS)
      {
         ++stats->fence_timeouts;
         fail("fence", "frame %u: the present fence did not signal within %u ms (%s) - DXVK waits on this "
              "before it reuses the slot", older + 1, (unsigned) (PRESENT_NS / 1000000), result_name(r));
         return false;
      }
   }

   if (!f->present_wait && !f->present_wait2)
      return true;

   int64_t start = now_ns();
   VkResult r;
   if (f->present_wait2)
   {
      VkPresentWait2InfoKHR wait_info = {.sType = VK_STRUCTURE_TYPE_PRESENT_WAIT_2_INFO_KHR,
                                         .presentId = older + 1,
                                         .timeout = PRESENT_NS};
      r = f->wait_present2(c->device, c->chain, &wait_info);
   }
   else
   {
      r = f->wait_present(c->device, c->chain, older + 1, PRESENT_NS);
   }
   int64_t waited = now_ns() - start;
   if (waited > stats->wait_worst) stats->wait_worst = waited;
   if (r == VK_ERROR_DEVICE_LOST)
      return lost("present_wait", older, r);
   if (r != VK_SUCCESS && r != VK_ERROR_OUT_OF_DATE_KHR && r != VK_ERROR_SURFACE_LOST_KHR)
   {
      ++stats->wait_timeouts;
      fail("present_wait", "frame %u id %u: vkWaitForPresent%s did not return in %u ms (%s) - DXVK's "
           "'dxvk-frame' thread waits on this with no timeout", older + 1, older + 1,
           f->present_wait2 ? "2KHR" : "KHR", (unsigned) (PRESENT_NS / 1000000), result_name(r));
      return false;
   }
   return true;
}

static bool run_frames(context *c, const features *f, const options *o, frame_stats *stats)
{
   slot slots[4] = {};
   const uint32_t slot_count = o->inflight > 4 ? 4 : (o->inflight ? o->inflight : 1);
   VkSemaphoreCreateInfo sem = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
   VkFenceCreateInfo fence = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
   for (uint32_t i = 0; i < slot_count; ++i)
   {
      if (vkCreateSemaphore(c->device, &sem, NULL, &slots[i].acquired) != VK_SUCCESS ||
          vkCreateSemaphore(c->device, &sem, NULL, &slots[i].rendered) != VK_SUCCESS ||
          vkCreateFence(c->device, &fence, NULL, &slots[i].submitted) != VK_SUCCESS ||
          (f->maintenance && vkCreateFence(c->device, &fence, NULL, &slots[i].present_fence) != VK_SUCCESS))
      {
         fail("setup", "cannot create the semaphores and fences a present needs");
         return false;
      }
   }
   VkCommandBufferAllocateInfo alloc = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
                                        .commandPool = c->pool,
                                        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
                                        .commandBufferCount = 1};
   VkCommandBuffer cmd = VK_NULL_HANDLE;
   vkAllocateCommandBuffers(c->device, &alloc, &cmd);

   say("shape       %u frame(s) in flight, present id %s, present wait %s, present fence %s",
       slot_count, f->present_id2 ? "2" : (f->present_id ? "1" : "off"),
       (f->present_wait || f->present_wait2) ? "on" : "off", f->maintenance ? "on" : "off");

   int64_t start = now_ns();
   const int64_t limit = (int64_t) o->seconds * 1000000000;
   bool ok = true;
   uint32_t i = 0;
   for (; ok && i < o->frames; ++i)
   {
      if (limit > 0 && i >= slot_count && now_ns() - start >= limit)
         break;
      slot *s = &slots[i % slot_count];
      if (i >= slot_count && !wait_for_present_frame(c, f, s, i - slot_count, stats))
      {
         ok = false;
         break;
      }
      ok = present_frame(c, f, s, i, cmd, stats);
      if (ok && i && (i + 1) % 300 == 0)
         say("progress    %u frames, worst acquire %lld ms, worst present wait %lld ms", i + 1,
             (long long) (stats->acquire_worst / 1000000), (long long) (stats->wait_worst / 1000000));
   }
   // The waits the pipeline deferred for the frames still in flight: leaving them out would hide exactly the
   // fence that never signals.
   for (uint32_t k = 0; ok && k < slot_count && k < i; ++k)
      ok = wait_for_present_frame(c, f, &slots[k], i - slot_count + k, stats);
   for (uint32_t k = 0; ok && k < slot_count; ++k)
   {
      VkResult r = vkWaitForFences(c->device, 1, &slots[k].submitted, VK_TRUE, GPU_NS);
      if (r == VK_ERROR_DEVICE_LOST)
         ok = lost("gpu", i ? i - 1 : 0, r);
      else if (r != VK_SUCCESS)
      {
         ++stats->gpu_timeouts;
         fail("gpu", "the submit fence of slot %u did not signal within %u ms (%s)", k,
              (unsigned) (GPU_NS / 1000000), result_name(r));
         ok = false;
      }
   }
   int64_t total = now_ns() - start;

   vkDeviceWaitIdle(c->device);
   vkFreeCommandBuffers(c->device, c->pool, 1, &cmd);
   for (uint32_t k = 0; k < slot_count; ++k)
   {
      vkDestroyFence(c->device, slots[k].submitted, NULL);
      if (slots[k].present_fence != VK_NULL_HANDLE) vkDestroyFence(c->device, slots[k].present_fence, NULL);
      vkDestroySemaphore(c->device, slots[k].acquired, NULL);
      vkDestroySemaphore(c->device, slots[k].rendered, NULL);
   }

   if (stats->presented)
   {
      double fps = stats->presented * 1e9 / (total ? (double) total : 1.0);
      say("frames      %u presented in %lld ms (%.1f/s), worst acquire %lld ms, worst present wait %lld ms",
          stats->presented, (long long) (total / 1000000), fps,
          (long long) (stats->acquire_worst / 1000000), (long long) (stats->wait_worst / 1000000));
   }
   return ok;
}

// The last frame's colour has to be readable from the window itself: a present that "succeeds" while the server
// never puts the pixmap on the window looks exactly like a hang from inside the client.
//
// The sample point is clamped to the screen: a window larger than the screen cannot be read beyond it, and an
// X error there would end this program with a BadMatch instead of a verdict.
static int ignore_x_error(Display *display, XErrorEvent *event)
{
   (void) display;
   (void) event;
   return 0;
}

static void check_pixels(context *c, uint32_t frames)
{
   if (!frames)
   {
      note("pixels", "no frame was presented");
      return;
   }
   bool green = ((frames - 1) % 2) == 0;
   Visual *visual = DefaultVisual(c->display, DefaultScreen(c->display));
   unsigned long mask = visual->red_mask | visual->green_mask | visual->blue_mask;
   unsigned long want = green ? visual->green_mask : visual->red_mask;
   int x = (int) c->extent.width / 2, y = (int) c->extent.height / 2;
   int screen = DefaultScreen(c->display);
   if (x >= DisplayWidth(c->display, screen)) x = DisplayWidth(c->display, screen) - 2;
   if (y >= DisplayHeight(c->display, screen)) y = DisplayHeight(c->display, screen) - 2;
   int (*previous)(Display *, XErrorEvent *) = XSetErrorHandler(ignore_x_error);
   for (int attempt = 0; attempt < 100; ++attempt)
   {
      XImage *sample = XGetImage(c->display, c->window, x, y, 1, 1, AllPlanes, ZPixmap);
      if (!sample)
      {
         break;
      }
      unsigned long pixel = XGetPixel(sample, 0, 0);
      XDestroyImage(sample);
      if ((pixel & mask) == want)
      {
         XSetErrorHandler(previous);
         pass("pixels", "the %s frame is on the window at %d,%d", green ? "last (green)" : "last (red)", x, y);
         return;
      }
      usleep(20000);
   }
   XSetErrorHandler(previous);
   fail("pixels", "the window at %d,%d never showed the last presented frame (wanted %s)", x, y,
        green ? "green" : "red");
}

static void teardown(context *c)
{
   if (c->device != VK_NULL_HANDLE)
   {
      vkDeviceWaitIdle(c->device);
      if (c->chain != VK_NULL_HANDLE) vkDestroySwapchainKHR(c->device, c->chain, NULL);
      if (c->pool != VK_NULL_HANDLE) vkDestroyCommandPool(c->device, c->pool, NULL);
      vkDestroyDevice(c->device, NULL);
   }
   if (c->surface != VK_NULL_HANDLE) vkDestroySurfaceKHR(c->instance, c->surface, NULL);
   if (c->instance != VK_NULL_HANDLE) vkDestroyInstance(c->instance, NULL);
   free(c->images);
}

int main(int argc, char **argv)
{
   options o = {.frames = 300, .inflight = 1};
   bool mapped = true;
   bool features_only = false;
   bool frames_given = false;
   uint32_t width = 320, height = 200, x = 48, y = 48;
   for (int i = 1; i < argc; ++i)
   {
      if (!strcmp(argv[i], "--frames") && i + 1 < argc)
      {
         o.frames = (uint32_t) atoi(argv[++i]);
         frames_given = true;
      }
      else if (!strcmp(argv[i], "--seconds") && i + 1 < argc)
         o.seconds = (uint32_t) atoi(argv[++i]);
      else if (!strcmp(argv[i], "--inflight") && i + 1 < argc)
         o.inflight = (uint32_t) atoi(argv[++i]);
      else if (!strcmp(argv[i], "--id2"))
         o.id2 = true;
      else if (!strcmp(argv[i], "--no-wait"))
         o.no_wait = true;
      else if (!strcmp(argv[i], "--no-maintenance"))
         o.no_maintenance = true;
      else if (!strcmp(argv[i], "--features"))
         features_only = true;
      else if (!strcmp(argv[i], "--unmapped"))
         mapped = false;
      else if (!strcmp(argv[i], "--size") && i + 1 < argc)
      {
         // A fullscreen game's swapchain is the size of the screen, and an AHardwareBuffer of that size is a
         // different allocation from a small one: this is how the same present is asked for at that size.
         if (sscanf(argv[++i], "%ux%u", &width, &height) != 2 || !width || !height)
         {
            fprintf(stderr, "--size wants WIDTHxHEIGHT\n");
            return EXIT_FAIL;
         }
         x = y = 0;
      }
      else
      {
         fprintf(stderr, "usage: %s [--frames N] [--seconds N] [--inflight N] [--id2] [--no-wait] "
                 "[--no-maintenance] [--features] [--unmapped] [--size WxH]\n", argv[0]);
         return EXIT_FAIL;
      }
   }
   // A present path that hangs must not take the terminal with it; the runs themselves are bounded, this is the
   // backstop for a wait inside the loader or a driver.
   if (o.seconds && !frames_given)
      o.frames = UINT32_MAX; // the time limit is the limit
   alarm((o.seconds ? o.seconds : 180) + 120);

   context c = {};
   c.instance = VK_NULL_HANDLE;
   features f = {};
   frame_stats stats = {};

   if (features_only)
   {
      // What the layer says it supports, without a window: how a switch (XDESX_WSI_HIDE_EXT) is read on a phone
      // whose desktop is not running.
      bool ok = make_instance(&c, false, false) && pick_gpu(&c) && make_device(&c, &f, &o);
      teardown(&c);
      printf("verdict     %s\n", ok && failures == 0 ? "PASS" : "FAIL");
      return ok && failures == 0 ? EXIT_OK : EXIT_FAIL;
   }

   say("present-probe - Vulkan X11 presentation on this desktop, %s, window %ux%u at %u,%u%s",
       o.seconds ? "a time limit" : "a frame count", width, height, x, y,
       mapped ? "" : ", into a window that is never mapped");
   print_environment();

   c.display = XOpenDisplay(NULL);
   if (!c.display)
   {
      fail("display", "cannot open %s - is this the desktop's terminal?", getenv("DISPLAY") ? getenv("DISPLAY") : "DISPLAY");
      printf("verdict     FAIL (no display to present to)\n");
      return EXIT_FAIL;
   }
   print_extensions(c.display);
   print_root_properties(c.display);

   XSetWindowAttributes attrs = {.override_redirect = True, .background_pixel = BlackPixel(c.display, 0)};
   c.window = XCreateWindow(c.display, DefaultRootWindow(c.display), x, y, width, height, 0, CopyFromParent, InputOutput,
                            CopyFromParent, CWOverrideRedirect | CWBackPixel, &attrs);
   if (mapped)
   {
      XMapRaised(c.display, c.window);
      XSync(c.display, False);
      usleep(200000);
   }
   else
   {
      say("window      created, never mapped (presents to a window the server cannot show)");
   }

   bool ok = make_instance(&c, !o.no_wait, !o.no_maintenance) && make_surface(&c) && pick_gpu(&c) && query_surface(&c);
   ok = ok && make_device(&c, &f, &o) && make_swapchain(&c, &f, &o);
   if (ok) ok = run_frames(&c, &f, &o, &stats);
   if (ok) check_pixels(&c, stats.presented);

   if (stats.acquire_timeouts)
      fail("verdict", "%u acquire(s) timed out or lost the device; the swapchain stopped handing images back after "
           "%u frames", stats.acquire_timeouts, stats.stall_frame ? stats.stall_frame - 1 : stats.presented);
   if (stats.fence_timeouts)
      fail("verdict", "%u present fence(s) never signalled", stats.fence_timeouts);
   if (stats.wait_timeouts)
      fail("verdict", "%u present wait(s) never returned", stats.wait_timeouts);
   if (stats.gpu_timeouts)
      fail("verdict", "%u submit fence(s) never signalled: the GPU work itself did not finish", stats.gpu_timeouts);

   bool pass_all = ok && failures == 0;
   printf("verdict     %s (presented %u, acquire timeouts %u, submit timeouts %u, present fence timeouts %u, "
          "present-wait timeouts %u)%s\n",
          device_lost ? "LOST" : (pass_all ? "PASS" : "FAIL"), stats.presented, stats.acquire_timeouts,
          stats.gpu_timeouts, stats.fence_timeouts, stats.wait_timeouts,
          device_lost ? ": VK_ERROR_DEVICE_LOST" : "");

   // Leave the last frame on screen for a moment: a person watching the phone is the other half of this check.
   if (mapped && stats.presented && !device_lost)
   {
      XSync(c.display, False);
      usleep(2000000);
   }
   teardown(&c);
   XDestroyWindow(c.display, c.window);
   XCloseDisplay(c.display);
   return device_lost ? EXIT_LOST : (pass_all ? EXIT_OK : EXIT_FAIL);
}
