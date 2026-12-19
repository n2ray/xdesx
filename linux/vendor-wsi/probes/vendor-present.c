// Short-lived guest process. Verify pixels from the X server, across a swapchain recreation.
#define VK_USE_PLATFORM_XLIB_KHR
#include <vulkan/vulkan.h>
#include <X11/Xutil.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#define CHECK(call) do { VkResult r = (call); if (r != VK_SUCCESS) { \
    fprintf(stderr, "%s: VkResult %d\n", #call, (int)r); exit(1); } } while (0)

static Display *display;
static Window window;
static VkSurfaceKHR surface;
static VkPhysicalDevice gpu;
static VkDevice device;
static VkQueue queue;
static VkCommandPool pool;

static void fail(const char *message) {
    fprintf(stderr, "%s\n", message);
    exit(1);
}

static void check_present(VkResult result) {
    if (result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR) {
        fprintf(stderr, "Swapchain acquire/present: VkResult %d\n", result);
        exit(1);
    }
}

static void verify_pixel(int pos, int red) {
    Visual *visual = DefaultVisual(display, DefaultScreen(display));
    unsigned long mask = visual->red_mask | visual->green_mask | visual->blue_mask;
    unsigned long expected = red ? visual->red_mask : visual->green_mask;
    for (int attempt = 0; attempt < 100; ++attempt) {
        XImage *sample = XGetImage(display, window, pos, pos, 1, 1, AllPlanes, ZPixmap);
        if (!sample) fail("XGetImage failed");
        unsigned long pixel = XGetPixel(sample, 0, 0);
        XDestroyImage(sample);
        if ((pixel & mask) == expected) return;
        usleep(20000);
    }
    fail("Presented pixel did not reach the X11 window");
}

static void draw(VkSwapchainKHR chain, const VkImage *images, int pos, int red) {
    VkFence fence;
    VkFenceCreateInfo fence_info = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    CHECK(vkCreateFence(device, &fence_info, NULL, &fence));
    uint32_t index;
    check_present(vkAcquireNextImageKHR(device, chain, 3000000000ULL, VK_NULL_HANDLE, fence, &index));
    CHECK(vkWaitForFences(device, 1, &fence, VK_TRUE, 3000000000ULL));
    VkCommandBuffer cmd;
    VkCommandBufferAllocateInfo alloc = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    CHECK(vkAllocateCommandBuffers(device, &alloc, &cmd));
    VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    CHECK(vkBeginCommandBuffer(cmd, &begin));
    VkImageMemoryBarrier barrier = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .image = images[index],
        .subresourceRange = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .levelCount = 1, .layerCount = 1}};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
        0, 0, NULL, 0, NULL, 1, &barrier);
    VkClearColorValue color = {.float32 = {red, !red, 0, 1}};
    vkCmdClearColorImage(cmd, images[index], barrier.newLayout, &color, 1, &barrier.subresourceRange);
    barrier.oldLayout = barrier.newLayout;
    barrier.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = 0;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
        0, 0, NULL, 0, NULL, 1, &barrier);
    CHECK(vkEndCommandBuffer(cmd));
    VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd};
    CHECK(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE));
    CHECK(vkQueueWaitIdle(queue));
    VkPresentInfoKHR present = {.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
        .swapchainCount = 1, .pSwapchains = &chain, .pImageIndices = &index};
    check_present(vkQueuePresentKHR(queue, &present));
    CHECK(vkQueueWaitIdle(queue));
    verify_pixel(pos, red);
    vkFreeCommandBuffers(device, pool, 1, &cmd);
    vkDestroyFence(device, fence, NULL);
}

static void test_size(unsigned size) {
    XResizeWindow(display, window, size, size);
    XSync(display, False);
    VkSurfaceCapabilitiesKHR caps;
    CHECK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(gpu, surface, &caps));
    const VkExtent2D extents[] = {caps.currentExtent, caps.minImageExtent, caps.maxImageExtent};
    for (int e = 0; e < 3; ++e)
        if (extents[e].width != size || extents[e].height != size) fail("Surface extent is not the window's size");
    uint32_t count;
    CHECK(vkGetPhysicalDeviceSurfaceFormatsKHR(gpu, surface, &count, NULL));
    VkSurfaceFormatKHR *formats = calloc(count, sizeof(*formats));
    if (!formats || !count) fail("No surface formats");
    CHECK(vkGetPhysicalDeviceSurfaceFormatsKHR(gpu, surface, &count, formats));
    uint32_t i = 0;
    while (i < count && formats[i].format != VK_FORMAT_B8G8R8A8_UNORM &&
           formats[i].format != VK_FORMAT_R8G8B8A8_UNORM) ++i;
    if (i == count) fail("No usable X11 surface format");
    VkImageUsageFlags usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if ((caps.supportedUsageFlags & usage) != usage) fail("Missing swapchain usage");
    VkSwapchainCreateInfoKHR info = {.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
        .surface = surface, .minImageCount = caps.minImageCount, .imageFormat = formats[i].format,
        .imageColorSpace = formats[i].colorSpace, .imageExtent = {size, size}, .imageArrayLayers = 1,
        .imageUsage = usage,
        .preTransform = caps.currentTransform, .compositeAlpha = caps.supportedCompositeAlpha & -caps.supportedCompositeAlpha,
        .presentMode = VK_PRESENT_MODE_FIFO_KHR, .clipped = VK_TRUE};
    free(formats);
    VkSwapchainKHR chain;
    CHECK(vkCreateSwapchainKHR(device, &info, NULL, &chain));
    CHECK(vkGetSwapchainImagesKHR(device, chain, &count, NULL));
    VkImage *images = calloc(count, sizeof(*images));
    if (!images || !count) fail("No swapchain images");
    CHECK(vkGetSwapchainImagesKHR(device, chain, &count, images));
    draw(chain, images, size - 4, 1);
    draw(chain, images, size - 4, 0);
    free(images);
    vkDestroySwapchainKHR(device, chain, NULL);
}

int main(void) {
    alarm(20);
    display = XOpenDisplay(NULL);
    if (!display) fail("Cannot open the xdesx desktop");
    XSetWindowAttributes attr = {.override_redirect = True};
    window = XCreateWindow(display, DefaultRootWindow(display), 8, 8, 48, 48, 0, CopyFromParent,
        InputOutput, CopyFromParent, CWOverrideRedirect, &attr);
    XMapRaised(display, window);
    XSync(display, False);
    const char *extensions[] = {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_XLIB_SURFACE_EXTENSION_NAME};
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_2};
    VkInstanceCreateInfo instance_info = {.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        .pApplicationInfo = &app, .enabledExtensionCount = 2, .ppEnabledExtensionNames = extensions};
    VkInstance instance;
    CHECK(vkCreateInstance(&instance_info, NULL, &instance));
    VkXlibSurfaceCreateInfoKHR surface_info = {.sType = VK_STRUCTURE_TYPE_XLIB_SURFACE_CREATE_INFO_KHR,
        .dpy = display, .window = window};
    CHECK(vkCreateXlibSurfaceKHR(instance, &surface_info, NULL, &surface));
    uint32_t count = 1;
    CHECK(vkEnumeratePhysicalDevices(instance, &count, &gpu));
    if (!count) fail("No Vulkan GPU");
    VkPhysicalDeviceDriverProperties driver = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
    VkPhysicalDeviceProperties2 props = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &driver};
    vkGetPhysicalDeviceProperties2(gpu, &props);
    fprintf(stderr, "%s, driver %s (%u)\n", props.properties.deviceName, driver.driverName, props.properties.driverVersion);
    if (driver.driverID != VK_DRIVER_ID_QUALCOMM_PROPRIETARY) fail("Expected the Qualcomm proprietary driver");
    vkGetPhysicalDeviceQueueFamilyProperties(gpu, &count, NULL);
    VkQueueFamilyProperties *families = calloc(count, sizeof(*families));
    if (!families) fail("Cannot enumerate queues");
    vkGetPhysicalDeviceQueueFamilyProperties(gpu, &count, families);
    uint32_t family = 0;
    for (; family < count; ++family) {
        VkBool32 supported;
        CHECK(vkGetPhysicalDeviceSurfaceSupportKHR(gpu, family, surface, &supported));
        if (supported && (families[family].queueFlags & VK_QUEUE_GRAPHICS_BIT)) break;
    }
    free(families);
    if (family == count) fail("No graphics and presentation queue");
    float priority = 1;
    VkDeviceQueueCreateInfo q = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueFamilyIndex = family, .queueCount = 1, .pQueuePriorities = &priority};
    const char *swapchain = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
    VkDeviceCreateInfo dev = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
        .queueCreateInfoCount = 1, .pQueueCreateInfos = &q, .enabledExtensionCount = 1, .ppEnabledExtensionNames = &swapchain};
    CHECK(vkCreateDevice(gpu, &dev, NULL, &device));
    vkGetDeviceQueue(device, family, 0, &queue);
    VkCommandPoolCreateInfo pool_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = family};
    CHECK(vkCreateCommandPool(device, &pool_info, NULL, &pool));
    test_size(48);
    test_size(72);
    vkDestroyCommandPool(device, pool, NULL);
    vkDestroyDevice(device, NULL);
    vkDestroySurfaceKHR(instance, surface, NULL);
    vkDestroyInstance(instance, NULL);
    XCloseDisplay(display);
    return 0;
}
