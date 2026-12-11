/* Round 138 - "testwsi": a stand-in for the xdesx WSI layer's one structural habit.
 *
 * The installed VK_LAYER_window_system_integration layer takes vkCreateSwapchainKHR over for the
 * X11 surface types it supports (layer/swapchain_api.cpp:
 *
 *     if (!device_data.should_layer_create_swapchain(surface))
 *         return device_data.disp.CreateSwapchainKHR(...);
 *     ...  *pSwapchain = reinterpret_cast<VkSwapchainKHR>(sc.release());
 *
 * i.e. it builds its own swapchain object, hands the application its own images, and never calls
 * down. A capture layer BELOW it therefore records no vkCreateSwapchainKHR at all, while every later
 * call arrives with a swapchain handle it never saw created - which is what round 137's capture log
 * shows ("vulkan_wrappers::GetWrapper() couldn't find Handle: 0x...'s wrapper") and why that capture
 * works out to 0 frames, no swapchain and no replayable swapchain state.
 *
 * The real layer's swapchain needs the phone's own X server (AHB + DRI3 pixmap-from-buffers with the
 * xdesx modifier) and cannot be driven from an SSH session. This layer reproduces exactly the shape
 * that matters - a lower layer that owns the swapchain - on a VK_EXT_headless_surface, which the
 * vendor ICD supports, so the capture layer's behaviour with and without it can be measured here.
 *
 * It is a test double, not part of the stack: built and used only under ~/cbt/r138.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>
#include <vulkan/vk_layer.h>

#define TESTWSI_LAYER_NAME "VK_LAYER_XDESX_testwsi"

typedef struct {
    VkImage images[8];
    VkDeviceMemory memory[8];
    uint32_t count;
    uint32_t next;
} test_swapchain;

static struct {
    PFN_vkGetInstanceProcAddr gipa; /* the next layer's, instance level */
    PFN_vkGetDeviceProcAddr gdpa;   /* the next layer's, device level */
    VkInstance instance;
    PFN_vkCreateImage CreateImage;
    PFN_vkDestroyImage DestroyImage;
    PFN_vkGetImageMemoryRequirements GetImageMemoryRequirements;
    PFN_vkAllocateMemory AllocateMemory;
    PFN_vkFreeMemory FreeMemory;
    PFN_vkBindImageMemory BindImageMemory;
    PFN_vkGetDeviceQueue GetDeviceQueue;
    PFN_vkQueueSubmit QueueSubmit;
    PFN_vkCreateSwapchainKHR CreateSwapchainKHR;
    PFN_vkDestroySwapchainKHR DestroySwapchainKHR;
    PFN_vkGetSwapchainImagesKHR GetSwapchainImagesKHR;
    PFN_vkAcquireNextImageKHR AcquireNextImageKHR;
    PFN_vkQueuePresentKHR QueuePresentKHR;
    PFN_vkDestroyDevice DestroyDevice;
    VkDevice device;
    VkQueue queue;
    VkPhysicalDeviceMemoryProperties memory_properties;
} g;

/* --- the swapchain the layer owns ------------------------------------------------------------- */

static VKAPI_ATTR VkResult VKAPI_CALL testwsi_CreateSwapchainKHR(
    VkDevice device, const VkSwapchainCreateInfoKHR *info, const VkAllocationCallbacks *allocator,
    VkSwapchainKHR *swapchain)
{
    (void)device;
    test_swapchain *sc = (test_swapchain *)calloc(1, sizeof(*sc));
    if (sc == NULL) {
        return VK_ERROR_OUT_OF_HOST_MEMORY;
    }
    sc->count = info->minImageCount < 1 ? 1 : info->minImageCount;
    if (sc->count > 8) {
        sc->count = 8;
    }

    VkImageCreateInfo image_info = {0};
    image_info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    image_info.imageType = VK_IMAGE_TYPE_2D;
    image_info.format = info->imageFormat;
    image_info.extent.width = info->imageExtent.width;
    image_info.extent.height = info->imageExtent.height;
    image_info.extent.depth = 1;
    image_info.mipLevels = 1;
    image_info.arrayLayers = 1;
    image_info.samples = VK_SAMPLE_COUNT_1_BIT;
    image_info.tiling = VK_IMAGE_TILING_OPTIMAL;
    image_info.usage = info->imageUsage;
    image_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    image_info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

    for (uint32_t i = 0; i < sc->count; ++i) {
        VkResult r = g.CreateImage(g.device, &image_info, allocator, &sc->images[i]);
        if (r != VK_SUCCESS) {
            fprintf(stderr, "testwsi: vkCreateImage failed: %d\n", (int)r);
            return r;
        }
        VkMemoryRequirements requirements;
        g.GetImageMemoryRequirements(g.device, sc->images[i], &requirements);
        uint32_t type = UINT32_MAX;
        for (uint32_t t = 0; t < g.memory_properties.memoryTypeCount; ++t) {
            if ((requirements.memoryTypeBits & (1u << t)) &&
                (g.memory_properties.memoryTypes[t].propertyFlags &
                 VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) {
                type = t;
                break;
            }
        }
        if (type == UINT32_MAX) {
            for (uint32_t t = 0; t < g.memory_properties.memoryTypeCount; ++t) {
                if (requirements.memoryTypeBits & (1u << t)) { type = t; break; }
            }
        }
        VkMemoryAllocateInfo memory_info = {0};
        memory_info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        memory_info.allocationSize = requirements.size;
        memory_info.memoryTypeIndex = type;
        r = g.AllocateMemory(g.device, &memory_info, allocator, &sc->memory[i]);
        if (r != VK_SUCCESS) {
            return r;
        }
        r = g.BindImageMemory(g.device, sc->images[i], sc->memory[i], 0);
        if (r != VK_SUCCESS) {
            return r;
        }
    }

    *swapchain = (VkSwapchainKHR)(uintptr_t)sc;
    fprintf(stderr, "testwsi: swapchain %p, %ux%u, %u image(s) of my own\n", (void *)sc,
            info->imageExtent.width, info->imageExtent.height, sc->count);
    return VK_SUCCESS;
}

static VKAPI_ATTR void VKAPI_CALL testwsi_DestroySwapchainKHR(VkDevice device, VkSwapchainKHR swapchain,
                                                             const VkAllocationCallbacks *allocator)
{
    test_swapchain *sc = (test_swapchain *)swapchain;
    if (sc == NULL) {
        return;
    }
    for (uint32_t i = 0; i < sc->count; ++i) {
        if (sc->images[i] != VK_NULL_HANDLE) {
            g.DestroyImage(device, sc->images[i], allocator);
        }
        if (sc->memory[i] != VK_NULL_HANDLE) {
            g.FreeMemory(device, sc->memory[i], allocator);
        }
    }
    free(sc);
}

static VKAPI_ATTR VkResult VKAPI_CALL testwsi_GetSwapchainImagesKHR(VkDevice device,
                                                                   VkSwapchainKHR swapchain,
                                                                   uint32_t *count, VkImage *images)
{
    (void)device;
    test_swapchain *sc = (test_swapchain *)swapchain;
    if (sc == NULL) {
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    if (images == NULL) {
        *count = sc->count;
        return VK_SUCCESS;
    }
    uint32_t n = *count < sc->count ? *count : sc->count;
    for (uint32_t i = 0; i < n; ++i) {
        images[i] = sc->images[i];
    }
    *count = n;
    return n < sc->count ? VK_INCOMPLETE : VK_SUCCESS;
}

static VKAPI_ATTR VkResult VKAPI_CALL testwsi_AcquireNextImageKHR(VkDevice device,
                                                                 VkSwapchainKHR swapchain,
                                                                 uint64_t timeout, VkSemaphore semaphore,
                                                                 VkFence fence, uint32_t *index)
{
    (void)device;
    (void)timeout;
    (void)fence;
    test_swapchain *sc = (test_swapchain *)swapchain;
    if (sc == NULL) {
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    *index = sc->next % sc->count;
    sc->next++;
    if (semaphore != VK_NULL_HANDLE) {
        /* The image is ready at once, so the semaphore the application waits on is signalled with an
         * empty submission - the same shape as a layer that presents without the driver's queue. */
        VkSubmitInfo submit = {0};
        submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        submit.signalSemaphoreCount = 1;
        submit.pSignalSemaphores = &semaphore;
        VkResult r = g.QueueSubmit(g.queue, 1, &submit, VK_NULL_HANDLE);
        if (r != VK_SUCCESS) {
            fprintf(stderr, "testwsi: signal submit failed: %d\n", (int)r);
            return r;
        }
    }
    return VK_SUCCESS;
}

static VKAPI_ATTR VkResult VKAPI_CALL testwsi_QueuePresentKHR(VkQueue queue,
                                                             const VkPresentInfoKHR *info)
{
    (void)queue;
    if (info != NULL && info->pResults != NULL) {
        for (uint32_t i = 0; i < info->swapchainCount; ++i) {
            info->pResults[i] = VK_SUCCESS;
        }
    }
    return VK_SUCCESS;
}

/* --- the layer plumbing ----------------------------------------------------------------------- */

static VKAPI_ATTR VkResult VKAPI_CALL testwsi_CreateDevice(VkPhysicalDevice physical,
                                                           const VkDeviceCreateInfo *create_info,
                                                           const VkAllocationCallbacks *allocator,
                                                           VkDevice *device);

static VKAPI_ATTR VkResult VKAPI_CALL testwsi_CreateInstance(const VkInstanceCreateInfo *create_info,
                                                             const VkAllocationCallbacks *allocator,
                                                             VkInstance *instance)
{
    VkLayerInstanceCreateInfo *link = (VkLayerInstanceCreateInfo *)create_info->pNext;
    while (link != NULL && !(link->sType == VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO &&
                                link->function == VK_LAYER_LINK_INFO)) {
        link = (VkLayerInstanceCreateInfo *)link->pNext;
    }
    if (link == NULL) {
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    PFN_vkGetInstanceProcAddr next_gipa = link->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    PFN_vkCreateInstance next_create =
        (PFN_vkCreateInstance)next_gipa(VK_NULL_HANDLE, "vkCreateInstance");
    link->u.pLayerInfo = link->u.pLayerInfo->pNext;
    VkResult r = next_create(create_info, allocator, instance);
    if (r == VK_SUCCESS) {
        g.gipa = next_gipa;
        g.instance = *instance;
    }
    return r;
}

static VKAPI_ATTR void VKAPI_CALL testwsi_DestroyInstance(VkInstance instance,
                                                          const VkAllocationCallbacks *allocator)
{
    PFN_vkDestroyInstance next = (PFN_vkDestroyInstance)g.gipa(instance, "vkDestroyInstance");
    next(instance, allocator);
    g.instance = VK_NULL_HANDLE;
}

static VKAPI_ATTR VkResult VKAPI_CALL testwsi_CreateDevice(VkPhysicalDevice physical,
                                                           const VkDeviceCreateInfo *create_info,
                                                           const VkAllocationCallbacks *allocator,
                                                           VkDevice *device)
{
    VkLayerDeviceCreateInfo *link = (VkLayerDeviceCreateInfo *)create_info->pNext;
    while (link != NULL && !(link->sType == VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO &&
                                link->function == VK_LAYER_LINK_INFO)) {
        link = (VkLayerDeviceCreateInfo *)link->pNext;
    }
    if (link == NULL) {
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    PFN_vkGetInstanceProcAddr next_gipa = link->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    PFN_vkGetDeviceProcAddr next_gdpa = link->u.pLayerInfo->pfnNextGetDeviceProcAddr;
    PFN_vkCreateDevice next_create = (PFN_vkCreateDevice)next_gipa(g.instance, "vkCreateDevice");
    link->u.pLayerInfo = link->u.pLayerInfo->pNext;
    VkResult r = next_create(physical, create_info, allocator, device);
    if (r != VK_SUCCESS) {
        return r;
    }

    g.gipa = next_gipa;
    g.gdpa = next_gdpa;
    g.device = *device;
    g.CreateImage = (PFN_vkCreateImage)next_gdpa(*device, "vkCreateImage");
    g.DestroyImage = (PFN_vkDestroyImage)next_gdpa(*device, "vkDestroyImage");
    g.GetImageMemoryRequirements =
        (PFN_vkGetImageMemoryRequirements)next_gdpa(*device, "vkGetImageMemoryRequirements");
    g.AllocateMemory = (PFN_vkAllocateMemory)next_gdpa(*device, "vkAllocateMemory");
    g.FreeMemory = (PFN_vkFreeMemory)next_gdpa(*device, "vkFreeMemory");
    g.BindImageMemory = (PFN_vkBindImageMemory)next_gdpa(*device, "vkBindImageMemory");
    g.GetDeviceQueue = (PFN_vkGetDeviceQueue)next_gdpa(*device, "vkGetDeviceQueue");
    g.QueueSubmit = (PFN_vkQueueSubmit)next_gdpa(*device, "vkQueueSubmit");
    g.DestroyDevice = (PFN_vkDestroyDevice)next_gdpa(*device, "vkDestroyDevice");
    g.CreateSwapchainKHR = (PFN_vkCreateSwapchainKHR)next_gdpa(*device, "vkCreateSwapchainKHR");
    g.DestroySwapchainKHR =
        (PFN_vkDestroySwapchainKHR)next_gdpa(*device, "vkDestroySwapchainKHR");
    g.GetSwapchainImagesKHR =
        (PFN_vkGetSwapchainImagesKHR)next_gdpa(*device, "vkGetSwapchainImagesKHR");
    g.AcquireNextImageKHR =
        (PFN_vkAcquireNextImageKHR)next_gdpa(*device, "vkAcquireNextImageKHR");
    g.QueuePresentKHR = (PFN_vkQueuePresentKHR)next_gdpa(*device, "vkQueuePresentKHR");

    PFN_vkGetPhysicalDeviceMemoryProperties get_memory_properties =
        (PFN_vkGetPhysicalDeviceMemoryProperties)next_gipa(g.instance,
                                                           "vkGetPhysicalDeviceMemoryProperties");
    get_memory_properties(physical, &g.memory_properties);
    if (create_info->queueCreateInfoCount > 0) {
        g.GetDeviceQueue(*device, create_info->pQueueCreateInfos[0].queueFamilyIndex, 0, &g.queue);
    }
    return VK_SUCCESS;
}

static VKAPI_ATTR void VKAPI_CALL testwsi_DestroyDevice(VkDevice device,
                                                        const VkAllocationCallbacks *allocator)
{
    g.DestroyDevice(device, allocator);
    g.device = VK_NULL_HANDLE;
}

static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL testwsi_GetDeviceProcAddr(VkDevice device,
                                                                         const char *name)
{
    if (strcmp(name, "vkCreateSwapchainKHR") == 0) return (PFN_vkVoidFunction)testwsi_CreateSwapchainKHR;
    if (strcmp(name, "vkDestroySwapchainKHR") == 0) return (PFN_vkVoidFunction)testwsi_DestroySwapchainKHR;
    if (strcmp(name, "vkGetSwapchainImagesKHR") == 0) return (PFN_vkVoidFunction)testwsi_GetSwapchainImagesKHR;
    if (strcmp(name, "vkAcquireNextImageKHR") == 0) return (PFN_vkVoidFunction)testwsi_AcquireNextImageKHR;
    if (strcmp(name, "vkQueuePresentKHR") == 0) return (PFN_vkVoidFunction)testwsi_QueuePresentKHR;
    if (strcmp(name, "vkDestroyDevice") == 0) return (PFN_vkVoidFunction)testwsi_DestroyDevice;
    return g.gdpa ? g.gdpa(device, name) : NULL;
}

static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL testwsi_GetInstanceProcAddr(VkInstance instance,
                                                                           const char *name)
{
    if (strcmp(name, "vkCreateInstance") == 0) return (PFN_vkVoidFunction)testwsi_CreateInstance;
    if (strcmp(name, "vkGetInstanceProcAddr") == 0) return (PFN_vkVoidFunction)testwsi_GetInstanceProcAddr;
    if (strcmp(name, "vkCreateDevice") == 0) return (PFN_vkVoidFunction)testwsi_CreateDevice;
    if (strcmp(name, "vkDestroyInstance") == 0) return (PFN_vkVoidFunction)testwsi_DestroyInstance;
    if (strcmp(name, "vkGetDeviceProcAddr") == 0) return (PFN_vkVoidFunction)testwsi_GetDeviceProcAddr;
    if (instance == VK_NULL_HANDLE) {
        return g.gipa ? g.gipa(VK_NULL_HANDLE, name) : NULL;
    }
    return g.gipa ? g.gipa(instance, name) : NULL;
}

VKAPI_ATTR VkResult VKAPI_CALL vkNegotiateLoaderLayerInterfaceVersion(
    VkNegotiateLayerInterface *version)
{
    if (version->loaderLayerInterfaceVersion >= 2) {
        version->loaderLayerInterfaceVersion = 2;
    }
    version->pfnGetInstanceProcAddr = testwsi_GetInstanceProcAddr;
    version->pfnGetDeviceProcAddr = testwsi_GetDeviceProcAddr;
    version->pfnGetPhysicalDeviceProcAddr = NULL;
    return VK_SUCCESS;
}
