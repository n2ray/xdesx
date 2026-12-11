/* Round 138 - a Vulkan client that presents through the xdesx WSI layer without an X server.
 *
 * Why: the round 137 capture step put GFXReconstruct BELOW the implicit WSI layer. That layer
 * consumes vkCreateSwapchainKHR itself (it hands the application its own images and never calls
 * down), so the capture layer never records a swapchain creation - while every later call
 * (vkGetSwapchainImagesKHR, vkAcquireNextImageKHR, vkQueuePresentKHR, vkDestroySwapchainKHR) arrives
 * with a handle it never saw created. On the game that showed as
 *
 *     [gfxrecon] WARNING - vulkan_wrappers::GetWrapper() couldn't find Handle: 0x...'s wrapper
 *
 * and a capture with 0 frames, and the game exited ~6 s in.
 *
 * This program reproduces that shape without X, through the same layer's headless backend
 * (VK_EXT_headless_surface - compiled into the installed layer, see wsi/headless/): instance,
 * headless surface, swapchain, the layer's own images, a clear per frame, a present, and (with
 * --recreate) the second vkCreateSwapchainKHR that hands the first one back as oldSwapchain - which
 * is the call that makes the capture layer resolve a swapchain handle it never recorded.
 *
 * Usage: headless-swapchain [--width N] [--height N] [--frames N] [--images N] [--recreate]
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>

static int failures = 0;

#define STEP(cond, fmt, ...)                                                                \
    do {                                                                                    \
        int ok_ = (cond);                                                                   \
        if (!ok_) ++failures;                                                               \
        printf(" STEP %-42s %s  " fmt "\n", #cond, ok_ ? "PASS" : "FAIL", ##__VA_ARGS__);   \
        fflush(stdout);                                                                     \
    } while (0)

static const char *vkr(VkResult r)
{
    switch (r) {
    case VK_SUCCESS: return "VK_SUCCESS";
    case VK_NOT_READY: return "VK_NOT_READY";
    case VK_TIMEOUT: return "VK_TIMEOUT";
    case VK_INCOMPLETE: return "VK_INCOMPLETE";
    case VK_SUBOPTIMAL_KHR: return "VK_SUBOPTIMAL_KHR";
    case VK_ERROR_OUT_OF_HOST_MEMORY: return "VK_ERROR_OUT_OF_HOST_MEMORY";
    case VK_ERROR_OUT_OF_DEVICE_MEMORY: return "VK_ERROR_OUT_OF_DEVICE_MEMORY";
    case VK_ERROR_INITIALIZATION_FAILED: return "VK_ERROR_INITIALIZATION_FAILED";
    case VK_ERROR_DEVICE_LOST: return "VK_ERROR_DEVICE_LOST";
    case VK_ERROR_MEMORY_MAP_FAILED: return "VK_ERROR_MEMORY_MAP_FAILED";
    case VK_ERROR_LAYER_NOT_PRESENT: return "VK_ERROR_LAYER_NOT_PRESENT";
    case VK_ERROR_EXTENSION_NOT_PRESENT: return "VK_ERROR_EXTENSION_NOT_PRESENT";
    case VK_ERROR_FEATURE_NOT_PRESENT: return "VK_ERROR_FEATURE_NOT_PRESENT";
    case VK_ERROR_SURFACE_LOST_KHR: return "VK_ERROR_SURFACE_LOST_KHR";
    case VK_ERROR_OUT_OF_DATE_KHR: return "VK_ERROR_OUT_OF_DATE_KHR";
    case VK_ERROR_FORMAT_NOT_SUPPORTED: return "VK_ERROR_FORMAT_NOT_SUPPORTED";
    default: return "VkResult?";
    }
}

/* Clear each presented image and present it - the smallest thing a game does with a swapchain. */
static uint32_t present_n(VkDevice device, VkQueue queue, VkSwapchainKHR swapchain, uint32_t frames,
                          float tint)
{
    uint32_t image_count = 0, presented = 0;
    if (vkGetSwapchainImagesKHR(device, swapchain, &image_count, NULL) != VK_SUCCESS || !image_count) {
        printf(" vkGetSwapchainImagesKHR (count) failed\n");
        return 0;
    }
    VkImage images[16] = {0};
    if (image_count > 16) image_count = 16;
    VkResult r = vkGetSwapchainImagesKHR(device, swapchain, &image_count, images);
    STEP(r == VK_SUCCESS, "vkGetSwapchainImagesKHR: %s, %u image(s), first 0x%llx", vkr(r), image_count,
         (unsigned long long)(uintptr_t)images[0]);
    if (r != VK_SUCCESS) return 0;

    VkCommandPoolCreateInfo pci = {0};
    pci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    pci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pci.queueFamilyIndex = 0;
    VkCommandPool pool = VK_NULL_HANDLE;
    vkCreateCommandPool(device, &pci, NULL, &pool);
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkCommandBufferAllocateInfo cbi = {0};
    cbi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    cbi.commandPool = pool;
    cbi.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cbi.commandBufferCount = 1;
    vkAllocateCommandBuffers(device, &cbi, &cmd);

    VkSemaphoreCreateInfo sem = {0};
    sem.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    VkFenceCreateInfo fci = {0};
    fci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;

    for (uint32_t f = 0; f < frames; ++f) {
        VkSemaphore acquired = VK_NULL_HANDLE, rendered = VK_NULL_HANDLE;
        vkCreateSemaphore(device, &sem, NULL, &acquired);
        vkCreateSemaphore(device, &sem, NULL, &rendered);
        uint32_t index = 0;
        r = vkAcquireNextImageKHR(device, swapchain, 1000000000ull, acquired, VK_NULL_HANDLE, &index);
        if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) {
            printf(" frame %u: vkAcquireNextImageKHR -> %s\n", f, vkr(r));
            break;
        }
        VkCommandBufferBeginInfo bi = {0};
        bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkBeginCommandBuffer(cmd, &bi);
        VkImageMemoryBarrier barrier = {0};
        barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = images[index % image_count];
        barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        barrier.subresourceRange.levelCount = 1;
        barrier.subresourceRange.layerCount = 1;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                             0, NULL, 0, NULL, 1, &barrier);
        VkClearColorValue clear = {{tint + 0.01f * (float)f, 0.2f, 0.4f, 1.0f}};
        VkImageSubresourceRange range = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdClearColorImage(cmd, images[index % image_count], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                             &clear, 1, &range);
        barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = 0;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0,
                             0, NULL, 0, NULL, 1, &barrier);
        vkEndCommandBuffer(cmd);

        VkFence fence = VK_NULL_HANDLE;
        vkCreateFence(device, &fci, NULL, &fence);
        VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
        VkSubmitInfo si = {0};
        si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        si.waitSemaphoreCount = 1;
        si.pWaitSemaphores = &acquired;
        si.pWaitDstStageMask = &wait_stage;
        si.commandBufferCount = 1;
        si.pCommandBuffers = &cmd;
        si.signalSemaphoreCount = 1;
        si.pSignalSemaphores = &rendered;
        r = vkQueueSubmit(queue, 1, &si, fence);
        if (r != VK_SUCCESS) { printf(" frame %u: vkQueueSubmit -> %s\n", f, vkr(r)); break; }
        r = vkWaitForFences(device, 1, &fence, VK_TRUE, 1000000000ull);
        vkDestroyFence(device, fence, NULL);
        if (r != VK_SUCCESS) { printf(" frame %u: vkWaitForFences -> %s\n", f, vkr(r)); break; }

        VkPresentInfoKHR pi = {0};
        pi.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
        pi.waitSemaphoreCount = 1;
        pi.pWaitSemaphores = &rendered;
        pi.swapchainCount = 1;
        pi.pSwapchains = &swapchain;
        pi.pImageIndices = &index;
        r = vkQueuePresentKHR(queue, &pi);
        if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) {
            printf(" frame %u: vkQueuePresentKHR -> %s\n", f, vkr(r));
            break;
        }
        ++presented;
        vkDestroySemaphore(device, acquired, NULL);
        vkDestroySemaphore(device, rendered, NULL);
    }
    vkDeviceWaitIdle(device);
    vkDestroyCommandPool(device, pool, NULL);
    return presented;
}

static VkResult make_swapchain(VkDevice device, VkSurfaceKHR surface, VkFormat format, VkExtent2D extent,
                               uint32_t images, VkSurfaceCapabilitiesKHR caps,
                               VkSwapchainKHR old, VkSwapchainKHR *out)
{
    VkSwapchainCreateInfoKHR sci = {0};
    sci.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    sci.surface = surface;
    sci.minImageCount = images;
    sci.imageFormat = format;
    sci.imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    sci.imageExtent = extent;
    sci.imageArrayLayers = 1;
    sci.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    sci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    sci.preTransform = (caps.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR)
                           ? VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR
                           : caps.currentTransform;
    sci.compositeAlpha = (caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR)
                             ? VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR
                             : VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
    sci.presentMode = VK_PRESENT_MODE_FIFO_KHR;
    sci.clipped = VK_TRUE;
    sci.oldSwapchain = old;
    return vkCreateSwapchainKHR(device, &sci, NULL, out);
}

int main(int argc, char **argv)
{
    uint32_t width = 256, height = 256, frames = 6, images = 3;
    int recreate = 0;
    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--width") && i + 1 < argc) width = (uint32_t)atoi(argv[++i]);
        else if (!strcmp(argv[i], "--height") && i + 1 < argc) height = (uint32_t)atoi(argv[++i]);
        else if (!strcmp(argv[i], "--frames") && i + 1 < argc) frames = (uint32_t)atoi(argv[++i]);
        else if (!strcmp(argv[i], "--images") && i + 1 < argc) images = (uint32_t)atoi(argv[++i]);
        else if (!strcmp(argv[i], "--recreate")) recreate = 1;
    }

    VkResult r;
    VkInstance instance = VK_NULL_HANDLE;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    VkSwapchainKHR swapchain = VK_NULL_HANDLE, swapchain2 = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;

    const char *instance_extensions[] = {VK_KHR_SURFACE_EXTENSION_NAME,
                                         VK_EXT_HEADLESS_SURFACE_EXTENSION_NAME};
    VkApplicationInfo app = {0};
    app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app.pApplicationName = "headless-swapchain";
    app.apiVersion = VK_API_VERSION_1_2;
    VkInstanceCreateInfo ici = {0};
    ici.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    ici.pApplicationInfo = &app;
    ici.enabledExtensionCount = 2;
    ici.ppEnabledExtensionNames = instance_extensions;

    r = vkCreateInstance(&ici, NULL, &instance);
    STEP(r == VK_SUCCESS, "vkCreateInstance: %s", vkr(r));
    if (r != VK_SUCCESS) return 1;

    uint32_t count = 0;
    r = vkEnumeratePhysicalDevices(instance, &count, NULL);
    STEP(r == VK_SUCCESS && count > 0, "vkEnumeratePhysicalDevices: %s, %u device(s)", vkr(r), count);
    if (r != VK_SUCCESS || count == 0) return 1;
    VkPhysicalDevice devices[8] = {0};
    if (count > 8) count = 8;
    vkEnumeratePhysicalDevices(instance, &count, devices);
    physical = devices[0];
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(physical, &props);
    printf(" device %s (API %u.%u.%u)\n", props.deviceName, VK_VERSION_MAJOR(props.apiVersion),
           VK_VERSION_MINOR(props.apiVersion), VK_VERSION_PATCH(props.apiVersion));

    VkHeadlessSurfaceCreateInfoEXT hsi = {0};
    hsi.sType = VK_STRUCTURE_TYPE_HEADLESS_SURFACE_CREATE_INFO_EXT;
    r = vkCreateHeadlessSurfaceEXT(instance, &hsi, NULL, &surface);
    STEP(r == VK_SUCCESS, "vkCreateHeadlessSurfaceEXT: %s", vkr(r));
    if (r != VK_SUCCESS) return 1;

    VkSurfaceCapabilitiesKHR caps = {0};
    r = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical, surface, &caps);
    STEP(r == VK_SUCCESS, "surface capabilities: %s, min %u max %u images", vkr(r), caps.minImageCount,
         caps.maxImageCount);
    if (r != VK_SUCCESS) return 1;

    VkSurfaceFormatKHR formats[16];
    uint32_t format_count = 16;
    r = vkGetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &format_count, formats);
    STEP(r == VK_SUCCESS && format_count > 0, "surface formats: %s, %u format(s), first %d", vkr(r),
         format_count, format_count ? (int)formats[0].format : -1);
    VkPresentModeKHR modes[8];
    uint32_t mode_count = 8;
    r = vkGetPhysicalDeviceSurfacePresentModesKHR(physical, surface, &mode_count, modes);
    STEP(r == VK_SUCCESS && mode_count > 0, "present modes: %s, %u mode(s)", vkr(r), mode_count);
    if (r != VK_SUCCESS) return 1;

    uint32_t queue_count = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(physical, &queue_count, NULL);
    VkQueueFamilyProperties queues[16];
    if (queue_count > 16) queue_count = 16;
    vkGetPhysicalDeviceQueueFamilyProperties(physical, &queue_count, queues);
    uint32_t family = UINT32_MAX;
    for (uint32_t i = 0; i < queue_count; ++i) {
        VkBool32 supported = VK_FALSE;
        vkGetPhysicalDeviceSurfaceSupportKHR(physical, i, surface, &supported);
        if ((queues[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && supported) { family = i; break; }
    }
    STEP(family != UINT32_MAX, "a graphics queue family that presents: %d", (int)family);
    if (family == UINT32_MAX) return 1;

    float priority = 1.0f;
    VkDeviceQueueCreateInfo qci = {0};
    qci.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    qci.queueFamilyIndex = family;
    qci.queueCount = 1;
    qci.pQueuePriorities = &priority;
    const char *device_extensions[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
    VkPhysicalDeviceFeatures features = {0};
    VkDeviceCreateInfo dci = {0};
    dci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    dci.queueCreateInfoCount = 1;
    dci.pQueueCreateInfos = &qci;
    dci.enabledExtensionCount = 1;
    dci.ppEnabledExtensionNames = device_extensions;
    dci.pEnabledFeatures = &features;
    r = vkCreateDevice(physical, &dci, NULL, &device);
    STEP(r == VK_SUCCESS, "vkCreateDevice: %s", vkr(r));
    if (r != VK_SUCCESS) return 1;
    vkGetDeviceQueue(device, family, 0, &queue);

    VkFormat format = format_count ? formats[0].format : VK_FORMAT_B8G8R8A8_UNORM;
    if (format == VK_FORMAT_UNDEFINED) format = VK_FORMAT_B8G8R8A8_UNORM;
    for (uint32_t i = 0; i < format_count; ++i) {
        if (formats[i].format == VK_FORMAT_B8G8R8A8_UNORM) { format = formats[i].format; break; }
    }
    if (images < caps.minImageCount) images = caps.minImageCount;
    if (caps.maxImageCount && images > caps.maxImageCount) images = caps.maxImageCount;
    VkExtent2D extent = {width, height};

    r = make_swapchain(device, surface, format, extent, images, caps, VK_NULL_HANDLE, &swapchain);
    STEP(r == VK_SUCCESS, "vkCreateSwapchainKHR %ux%u, %u images: %s", extent.width, extent.height,
         images, vkr(r));
    if (r != VK_SUCCESS) return 1;

    uint32_t first = recreate && frames > 1 ? frames / 2 : frames;
    uint32_t presented = present_n(device, queue, swapchain, first, 0.05f);
    STEP(presented == first, "swapchain 1: presented %u of %u frame(s)", presented, first);

    if (recreate) {
        /* A second swapchain that hands the first back as oldSwapchain: the call the capture layer
         * below the WSI layer cannot resolve, because the layer never passed the creation down. */
        VkExtent2D extent2 = {width + 64, height + 64};
        r = make_swapchain(device, surface, format, extent2, images, caps, swapchain, &swapchain2);
        STEP(r == VK_SUCCESS, "vkCreateSwapchainKHR (oldSwapchain = the layer's): %s", vkr(r));
        if (r == VK_SUCCESS) {
            uint32_t more = present_n(device, queue, swapchain2, frames - first, 0.5f);
            STEP(more == frames - first, "swapchain 2: presented %u of %u frame(s)", more, frames - first);
            vkDestroySwapchainKHR(device, swapchain, NULL);
            vkDestroySwapchainKHR(device, swapchain2, NULL);
        } else {
            vkDestroySwapchainKHR(device, swapchain, NULL);
        }
    } else {
        vkDestroySwapchainKHR(device, swapchain, NULL);
    }

    vkDestroyDevice(device, NULL);
    vkDestroySurfaceKHR(instance, surface, NULL);
    vkDestroyInstance(instance, NULL);

    printf(" DONE %d failure(s)\n", failures);
    return failures == 0 ? 0 : 1;
}
