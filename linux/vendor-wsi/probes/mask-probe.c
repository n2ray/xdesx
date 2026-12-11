/* SPDX-License-Identifier: MIT
 *
 * mask-probe — does a device get created when the extensions a mask hides are still in the feature chain?
 *
 * Round 115. Masking extension names in vkEnumerateDeviceExtensionProperties was not enough (round 114):
 * with eight names hidden, DXVK asked for extension features it had queried as supported and device creation
 * failed with VK_ERROR_FEATURE_NOT_PRESENT, so "mask the extension and see whether the loss goes away" could
 * not be measured at all. This probe is that measurement without the game: a client that does what DXVK does
 * - query vkGetPhysicalDeviceFeatures2 with every 3.1-only feature struct chained, then create a device
 * asking for whatever came back as supported, with every advertised extension enabled - and prints what
 * happened. Run it with and without the mask layer (XDESX_EXTMASK) and with and without the vendor WSI layer:
 *
 *   ./mask-probe                                  the plain driver
 *   XDESX_EXTMASK=<names> ./mask-probe            through the mask layer
 *
 * It wants no window and no game, so it runs over SSH in a vendor-enabled session.
 */
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>

#define CHECK(x)                                                                                                     \
    do {                                                                                                             \
        VkResult r_ = (x);                                                                                           \
        if (r_ != VK_SUCCESS) {                                                                                      \
            printf("FAIL %s -> %d\n", #x, (int)r_);                                                                  \
            return 2;                                                                                                \
        }                                                                                                            \
    } while (0)

/* Every feature struct DXVK 3.1.1 enables on this driver and DXVK 2.6.2 never knew; the mask hides names,
 * this probe asks for their features. */
typedef struct {
    const char *name;
    VkBaseOutStructure *chain; /* the struct itself, cast */
    VkBool32 *values[3];
} feature_entry;

int main(int argc, char **argv)
{
    (void)argc;
    (void)argv;

    void *loader = dlopen("libvulkan.so.1", RTLD_NOW);
    if (!loader) {
        printf("FAIL no libvulkan.so.1\n");
        return 2;
    }
    PFN_vkGetInstanceProcAddr get_proc = (PFN_vkGetInstanceProcAddr)dlsym(loader, "vkGetInstanceProcAddr");
    if (!get_proc) {
        printf("FAIL no vkGetInstanceProcAddr\n");
        return 2;
    }

    VkApplicationInfo app = { 0 };
    app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app.apiVersion = VK_API_VERSION_1_3;
    app.pApplicationName = "mask-probe";
    VkInstanceCreateInfo instance_info = { 0 };
    instance_info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    instance_info.pApplicationInfo = &app;
    VkInstance instance = VK_NULL_HANDLE;
    PFN_vkCreateInstance create_instance = (PFN_vkCreateInstance)get_proc(NULL, "vkCreateInstance");
    CHECK(create_instance(&instance_info, NULL, &instance));

    PFN_vkEnumeratePhysicalDevices enumerate_devices =
        (PFN_vkEnumeratePhysicalDevices)get_proc(instance, "vkEnumeratePhysicalDevices");
    PFN_vkGetPhysicalDeviceProperties get_properties =
        (PFN_vkGetPhysicalDeviceProperties)get_proc(instance, "vkGetPhysicalDeviceProperties");
    PFN_vkGetPhysicalDeviceFeatures2 get_features2 =
        (PFN_vkGetPhysicalDeviceFeatures2)get_proc(instance, "vkGetPhysicalDeviceFeatures2");
    PFN_vkGetPhysicalDeviceProperties2 get_properties2 =
        (PFN_vkGetPhysicalDeviceProperties2)get_proc(instance, "vkGetPhysicalDeviceProperties2");
    PFN_vkEnumerateDeviceExtensionProperties enumerate_extensions =
        (PFN_vkEnumerateDeviceExtensionProperties)get_proc(instance, "vkEnumerateDeviceExtensionProperties");
    PFN_vkCreateDevice create_device = (PFN_vkCreateDevice)get_proc(instance, "vkCreateDevice");

    uint32_t device_count = 0;
    CHECK(enumerate_devices(instance, &device_count, NULL));
    if (!device_count) {
        printf("FAIL no Vulkan device\n");
        return 2;
    }
    VkPhysicalDevice *devices = calloc(device_count, sizeof(*devices));
    CHECK(enumerate_devices(instance, &device_count, devices));
    VkPhysicalDevice physical_device = devices[0];

    VkPhysicalDeviceProperties properties;
    get_properties(physical_device, &properties);
    printf("device %s api=%u.%u.%u\n", properties.deviceName, VK_VERSION_MAJOR(properties.apiVersion),
           VK_VERSION_MINOR(properties.apiVersion), VK_VERSION_PATCH(properties.apiVersion));

    uint32_t extension_count = 0;
    CHECK(enumerate_extensions(physical_device, NULL, &extension_count, NULL));
    VkExtensionProperties *extensions = calloc(extension_count ? extension_count : 1, sizeof(*extensions));
    CHECK(enumerate_extensions(physical_device, NULL, &extension_count, extensions));
    printf("extensions advertised %u\n", extension_count);

    static const char *const masked_names[] = {
        "VK_KHR_shader_float_controls2",
        "VK_KHR_shader_subgroup_uniform_control_flow",
        "VK_EXT_border_color_swizzle",
        "VK_EXT_present_timing",
        "VK_KHR_present_id2",
        "VK_KHR_present_wait2",
        "VK_KHR_swapchain_maintenance1",
        "VK_EXT_swapchain_maintenance1",
        "VK_EXT_sample_locations",
    };
    for (size_t i = 0; i < sizeof(masked_names) / sizeof(*masked_names); ++i) {
        int found = 0;
        for (uint32_t e = 0; e < extension_count; ++e)
            if (!strcmp(extensions[e].extensionName, masked_names[i])) {
                found = 1;
                break;
            }
        printf("  %-45s %s\n", masked_names[i], found ? "advertised" : "hidden");
    }

    VkPhysicalDeviceShaderFloatControls2Features float_controls2 = {
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT_CONTROLS_2_FEATURES, NULL, 0
    };
    VkPhysicalDeviceShaderSubgroupUniformControlFlowFeaturesKHR subgroup_control_flow = {
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_SUBGROUP_UNIFORM_CONTROL_FLOW_FEATURES_KHR, NULL, 0
    };
    VkPhysicalDeviceBorderColorSwizzleFeaturesEXT border_color_swizzle = {
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BORDER_COLOR_SWIZZLE_FEATURES_EXT, NULL, 0, 0
    };
    VkPhysicalDevicePresentTimingFeaturesEXT present_timing = {
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_TIMING_FEATURES_EXT, NULL, 0, 0, 0
    };
    VkPhysicalDevicePresentId2FeaturesKHR present_id2 = {
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_ID_2_FEATURES_KHR, NULL, 0
    };
    VkPhysicalDevicePresentWait2FeaturesKHR present_wait2 = {
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_WAIT_2_FEATURES_KHR, NULL, 0
    };
    VkPhysicalDeviceSwapchainMaintenance1FeaturesKHR swapchain_maintenance1 = {
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SWAPCHAIN_MAINTENANCE_1_FEATURES_KHR, NULL, 0
    };

    /* Chained the way DXVK chains them: all of them, whether or not the extension is advertised. */
    VkPhysicalDeviceFeatures2 features = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, NULL, { 0 } };
    features.pNext = &swapchain_maintenance1;
    swapchain_maintenance1.pNext = &present_wait2;
    present_wait2.pNext = &present_id2;
    present_id2.pNext = &present_timing;
    present_timing.pNext = &border_color_swizzle;
    border_color_swizzle.pNext = &subgroup_control_flow;
    subgroup_control_flow.pNext = &float_controls2;

    const feature_entry entries[] = {
        { "shaderFloatControls2", (VkBaseOutStructure *)&float_controls2, { &float_controls2.shaderFloatControls2 } },
        { "shaderSubgroupUniformControlFlow", (VkBaseOutStructure *)&subgroup_control_flow,
          { &subgroup_control_flow.shaderSubgroupUniformControlFlow } },
        { "borderColorSwizzle", (VkBaseOutStructure *)&border_color_swizzle,
          { &border_color_swizzle.borderColorSwizzle, &border_color_swizzle.borderColorSwizzleFromImage } },
        { "presentTiming", (VkBaseOutStructure *)&present_timing,
          { &present_timing.presentTiming, &present_timing.presentAtAbsoluteTime,
            &present_timing.presentAtRelativeTime } },
        { "presentId2", (VkBaseOutStructure *)&present_id2, { &present_id2.presentId2 } },
        { "presentWait2", (VkBaseOutStructure *)&present_wait2, { &present_wait2.presentWait2 } },
        { "swapchainMaintenance1", (VkBaseOutStructure *)&swapchain_maintenance1,
          { &swapchain_maintenance1.swapchainMaintenance1 } },
    };

    get_features2(physical_device, &features);
    for (size_t i = 0; i < sizeof(entries) / sizeof(*entries); ++i) {
        printf("  %-32s", entries[i].name);
        for (int v = 0; v < 3 && entries[i].values[v]; ++v)
            printf(" %d", (int)*entries[i].values[v]);
        printf("\n");
    }

    /* DXVK asks for what it just read; nothing else is forced. */
    VkDeviceQueueCreateInfo queue_info = { 0 };
    queue_info.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    queue_info.queueFamilyIndex = 0;
    queue_info.queueCount = 1;
    const float priority = 1.0f;
    queue_info.pQueuePriorities = &priority;

    const char **enabled_names = calloc(extension_count ? extension_count : 1, sizeof(*enabled_names));
    for (uint32_t e = 0; e < extension_count; ++e)
        enabled_names[e] = extensions[e].extensionName;

    VkDeviceCreateInfo device_info = { 0 };
    device_info.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    device_info.pNext = &features;
    device_info.queueCreateInfoCount = 1;
    device_info.pQueueCreateInfos = &queue_info;
    device_info.enabledExtensionCount = extension_count;
    device_info.ppEnabledExtensionNames = enabled_names;

    VkDevice device = VK_NULL_HANDLE;
    VkResult result = create_device(physical_device, &device_info, NULL, &device);

    VkPhysicalDeviceSampleLocationsPropertiesEXT sample_locations = {
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SAMPLE_LOCATIONS_PROPERTIES_EXT, NULL, 0, { 0, 0 }, { 0.0f, 0.0f }, 0, 0
    };
    VkPhysicalDeviceProperties2 properties2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &sample_locations, { 0 } };
    get_properties2(physical_device, &properties2);

    printf("sampleLocationSampleCounts 0x%x\n", sample_locations.sampleLocationSampleCounts);
    printf("vkCreateDevice %s\n", result == VK_SUCCESS ? "VK_SUCCESS"
                                : result == VK_ERROR_FEATURE_NOT_PRESENT ? "VK_ERROR_FEATURE_NOT_PRESENT"
                                                                        : "other error");
    printf("RESULT %s extensions=%u\n", result == VK_SUCCESS ? "PASS" : "FAIL", extension_count);

    if (device != VK_NULL_HANDLE) {
        PFN_vkDestroyDevice destroy_device = (PFN_vkDestroyDevice)get_proc(instance, "vkDestroyDevice");
        destroy_device(device, NULL);
    }
    free(enabled_names);
    free(extensions);
    free(devices);
    return result == VK_SUCCESS ? 0 : 1;
}
