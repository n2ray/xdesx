/* SPDX-License-Identifier: MIT
 *
 * sample-locations-probe — does the vendor driver survive the one thing DXVK 3.x does that DXVK 2.6.2
 * never did and that a game with MSAA hits on its first frames: 4x MSAA in dynamic rendering with a
 * centered `vkCmdSetSampleLocationsEXT` grid.
 *
 * Round 114: Townscaper loses the device (VK_ERROR_DEVICE_LOST ~20 s in, while its first frames render)
 * with Proton's DXVK 3.1.1 and runs with the game-local DXVK 2.6.2. Between those two DXVK versions the
 * extensions that this driver advertises and 3.1 newly enables are VK_EXT_sample_locations,
 * VK_KHR_dynamic_rendering_local_read (needs maintenance10, which the driver does not have, so unused),
 * VK_KHR_shader_float_controls2, VK_KHR_shader_subgroup_uniform_control_flow, VK_EXT_border_color_swizzle
 * and the present-path ones. No DXVK knob covers any of them. This probe isolates the first: it needs no
 * window, no Wine and no Steam, so it runs over SSH.
 *
 * Build (guest has libvulkan.so.1):
 *   cc -std=gnu11 -O2 -I <vulkan headers> sample-locations-probe.c -lvulkan -o sample-locations-probe
 *
 *   ./sample-locations-probe                         4x MSAA + centered sample locations, 256x256, 300 frames
 *   ./sample-locations-probe --no-sample-locations    the same work without the extension (control)
 *   ./sample-locations-probe --depth                 attach a depth target that declares
 *                                                    VK_IMAGE_CREATE_SAMPLE_LOCATIONS_COMPATIBLE_DEPTH_BIT_EXT
 *   ./sample-locations-probe --frames N --samples N --size WxH
 *
 * Prints one line per failure and PASS/FAIL/HANG/LOST at the end; exit status 0 on PASS, 1 otherwise.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>

/* glslangValidator -V --target-env vulkan1.1 tri.vert -o tri.vert.spv (see probes/README.md) */
static const uint32_t kVertexSpirv[] = {
    0x07230203, 0x00010300, 0x0008000b, 0x00000028, 0x00000000, 0x00020011, 0x00000001, 0x0006000b,
    0x00000001, 0x4c534c47, 0x6474732e, 0x3035342e, 0x00000000, 0x0003000e, 0x00000000, 0x00000001,
    0x0007000f, 0x00000000, 0x00000004, 0x6e69616d, 0x00000000, 0x00000018, 0x0000001c, 0x00030003,
    0x00000002, 0x000001c2, 0x00040005, 0x00000004, 0x6e69616d, 0x00000000, 0x00030005, 0x0000000c,
    0x00000070, 0x00060005, 0x00000016, 0x505f6c67, 0x65567265, 0x78657472, 0x00000000, 0x00060006,
    0x00000016, 0x00000000, 0x505f6c67, 0x7469736f, 0x006e6f69, 0x00070006, 0x00000016, 0x00000001,
    0x505f6c67, 0x746e696f, 0x657a6953, 0x00000000, 0x00070006, 0x00000016, 0x00000002, 0x435f6c67,
    0x4470696c, 0x61747369, 0x0065636e, 0x00070006, 0x00000016, 0x00000003, 0x435f6c67, 0x446c6c75,
    0x61747369, 0x0065636e, 0x00030005, 0x00000018, 0x00000000, 0x00060005, 0x0000001c, 0x565f6c67,
    0x65747265, 0x646e4978, 0x00007865, 0x00030047, 0x00000016, 0x00000002, 0x00050048, 0x00000016,
    0x00000000, 0x0000000b, 0x00000000, 0x00050048, 0x00000016, 0x00000001, 0x0000000b, 0x00000001,
    0x00050048, 0x00000016, 0x00000002, 0x0000000b, 0x00000003, 0x00050048, 0x00000016, 0x00000003,
    0x0000000b, 0x00000004, 0x00040047, 0x0000001c, 0x0000000b, 0x0000002a, 0x00020013, 0x00000002,
    0x00030021, 0x00000003, 0x00000002, 0x00030016, 0x00000006, 0x00000020, 0x00040017, 0x00000007,
    0x00000006, 0x00000002, 0x00040015, 0x00000008, 0x00000020, 0x00000000, 0x0004002b, 0x00000008,
    0x00000009, 0x00000003, 0x0004001c, 0x0000000a, 0x00000007, 0x00000009, 0x00040020, 0x0000000b,
    0x00000007, 0x0000000a, 0x0004002b, 0x00000006, 0x0000000d, 0xbf800000, 0x0005002c, 0x00000007,
    0x0000000e, 0x0000000d, 0x0000000d, 0x0004002b, 0x00000006, 0x0000000f, 0x40400000, 0x0005002c,
    0x00000007, 0x00000010, 0x0000000f, 0x0000000d, 0x0005002c, 0x00000007, 0x00000011, 0x0000000d,
    0x0000000f, 0x0006002c, 0x0000000a, 0x00000012, 0x0000000e, 0x00000010, 0x00000011, 0x00040017,
    0x00000013, 0x00000006, 0x00000004, 0x0004002b, 0x00000008, 0x00000014, 0x00000001, 0x0004001c,
    0x00000015, 0x00000006, 0x00000014, 0x0006001e, 0x00000016, 0x00000013, 0x00000006, 0x00000015,
    0x00000015, 0x00040020, 0x00000017, 0x00000003, 0x00000016, 0x0004003b, 0x00000017, 0x00000018,
    0x00000003, 0x00040015, 0x00000019, 0x00000020, 0x00000001, 0x0004002b, 0x00000019, 0x0000001a,
    0x00000000, 0x00040020, 0x0000001b, 0x00000001, 0x00000019, 0x0004003b, 0x0000001b, 0x0000001c,
    0x00000001, 0x00040020, 0x0000001e, 0x00000007, 0x00000007, 0x0004002b, 0x00000006, 0x00000021,
    0x00000000, 0x0004002b, 0x00000006, 0x00000022, 0x3f800000, 0x00040020, 0x00000026, 0x00000003,
    0x00000013, 0x00050036, 0x00000002, 0x00000004, 0x00000000, 0x00000003, 0x000200f8, 0x00000005,
    0x0004003b, 0x0000000b, 0x0000000c, 0x00000007, 0x0003003e, 0x0000000c, 0x00000012, 0x0004003d,
    0x00000019, 0x0000001d, 0x0000001c, 0x00050041, 0x0000001e, 0x0000001f, 0x0000000c, 0x0000001d,
    0x0004003d, 0x00000007, 0x00000020, 0x0000001f, 0x00050051, 0x00000006, 0x00000023, 0x00000020,
    0x00000000, 0x00050051, 0x00000006, 0x00000024, 0x00000020, 0x00000001, 0x00070050, 0x00000013,
    0x00000025, 0x00000023, 0x00000024, 0x00000021, 0x00000022, 0x00050041, 0x00000026, 0x00000027,
    0x00000018, 0x0000001a, 0x0003003e, 0x00000027, 0x00000025, 0x000100fd, 0x00010038,
};

static const uint32_t kFragmentSpirv[] = {
    0x07230203, 0x00010300, 0x0008000b, 0x0000000d, 0x00000000, 0x00020011, 0x00000001, 0x0006000b,
    0x00000001, 0x4c534c47, 0x6474732e, 0x3035342e, 0x00000000, 0x0003000e, 0x00000000, 0x00000001,
    0x0006000f, 0x00000004, 0x00000004, 0x6e69616d, 0x00000000, 0x00000009, 0x00030010, 0x00000004,
    0x00000007, 0x00030003, 0x00000002, 0x000001c2, 0x00040005, 0x00000004, 0x6e69616d, 0x00000000,
    0x00040005, 0x00000009, 0x6f6c6f63, 0x00000072, 0x00040047, 0x00000009, 0x0000001e, 0x00000000,
    0x00020013, 0x00000002, 0x00030021, 0x00000003, 0x00000002, 0x00030016, 0x00000006, 0x00000020,
    0x00040017, 0x00000007, 0x00000006, 0x00000004, 0x00040020, 0x00000008, 0x00000003, 0x00000007,
    0x0004003b, 0x00000008, 0x00000009, 0x00000003, 0x0004002b, 0x00000006, 0x0000000a, 0x3f800000,
    0x0004002b, 0x00000006, 0x0000000b, 0x00000000, 0x0007002c, 0x00000007, 0x0000000c, 0x0000000a,
    0x0000000b, 0x0000000a, 0x0000000a, 0x00050036, 0x00000002, 0x00000004, 0x00000000, 0x00000003,
    0x000200f8, 0x00000005, 0x0003003e, 0x00000009, 0x0000000c, 0x000100fd, 0x00010038,
};

#define CHECK(expr)                                                                                \
    do {                                                                                           \
        VkResult r_ = (expr);                                                                      \
        if (r_ != VK_SUCCESS) {                                                                    \
            printf("FAIL %s -> %d (%s:%d)\n", #expr, (int)r_, __FILE__, __LINE__);                 \
            return 1;                                                                              \
        }                                                                                          \
    } while (0)

struct probe {
    VkInstance instance;
    VkPhysicalDevice physical;
    VkDevice device;
    VkQueue queue;
    uint32_t family;
    VkCommandPool pool;
    VkCommandBuffer cmd;
    VkFence fence;
    VkImage color, depth;
    VkDeviceMemory color_mem, depth_mem;
    VkImageView color_view, depth_view;
    VkPipeline pipeline;
    VkPipelineLayout layout;
};

static uint32_t find_memory(struct probe *p, uint32_t bits, VkMemoryPropertyFlags want)
{
    VkPhysicalDeviceMemoryProperties mp;
    vkGetPhysicalDeviceMemoryProperties(p->physical, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; ++i)
        if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want)
            return i;
    return UINT32_MAX;
}

static void free_image(struct probe *p, VkImage *image, VkDeviceMemory *mem, VkImageView *view)
{
    if (*view)
        vkDestroyImageView(p->device, *view, NULL);
    if (*image)
        vkDestroyImage(p->device, *image, NULL);
    if (*mem)
        vkFreeMemory(p->device, *mem, NULL);
    *view = VK_NULL_HANDLE;
    *image = VK_NULL_HANDLE;
    *mem = VK_NULL_HANDLE;
}

int main(int argc, char **argv)
{
    int use_sample_locations = 1, use_depth = 0;
    int frames = 300, samples = 4;
    uint32_t width = 256, height = 256;

    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--no-sample-locations"))
            use_sample_locations = 0;
        else if (!strcmp(argv[i], "--depth"))
            use_depth = 1;
        else if (!strcmp(argv[i], "--frames") && i + 1 < argc)
            frames = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--samples") && i + 1 < argc)
            samples = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--size") && i + 1 < argc)
            sscanf(argv[++i], "%ux%u", &width, &height);
        else {
            printf("usage: %s [--no-sample-locations] [--depth] [--frames N] [--samples N] [--size WxH]\n",
                   argv[0]);
            return 2;
        }
    }
    if (samples != 2 && samples != 4 && samples != 8) {
        printf("unsupported --samples %d\n", samples);
        return 2;
    }

    struct probe p;
    memset(&p, 0, sizeof(p));

    VkApplicationInfo app = { VK_STRUCTURE_TYPE_APPLICATION_INFO };
    app.apiVersion = VK_API_VERSION_1_3;
    app.pApplicationName = "sample-locations-probe";
    VkInstanceCreateInfo ici = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO };
    ici.pApplicationInfo = &app;
    CHECK(vkCreateInstance(&ici, NULL, &p.instance));

    uint32_t device_count = 0;
    CHECK(vkEnumeratePhysicalDevices(p.instance, &device_count, NULL));
    if (!device_count) {
        printf("FAIL no Vulkan device\n");
        return 1;
    }
    VkPhysicalDevice devices[8];
    if (device_count > 8)
        device_count = 8;
    CHECK(vkEnumeratePhysicalDevices(p.instance, &device_count, devices));
    p.physical = devices[0];

    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(p.physical, &props);
    printf("device        %s (api %u.%u.%u, driver 0x%08x)\n", props.deviceName,
           VK_VERSION_MAJOR(props.apiVersion), VK_VERSION_MINOR(props.apiVersion),
           VK_VERSION_PATCH(props.apiVersion), props.driverVersion);

    uint32_t ext_count = 0;
    vkEnumerateDeviceExtensionProperties(p.physical, NULL, &ext_count, NULL);
    VkExtensionProperties *exts = calloc(ext_count ? ext_count : 1, sizeof(*exts));
    vkEnumerateDeviceExtensionProperties(p.physical, NULL, &ext_count, exts);
    int has_sample_locations = 0;
    for (uint32_t i = 0; i < ext_count; ++i)
        if (!strcmp(exts[i].extensionName, VK_EXT_SAMPLE_LOCATIONS_EXTENSION_NAME))
            has_sample_locations = 1;
    free(exts);
    printf("VK_EXT_sample_locations %s\n", has_sample_locations ? "advertised" : "NOT advertised");
    if (use_sample_locations && !has_sample_locations) {
        printf("FAIL the driver does not advertise VK_EXT_sample_locations\n");
        return 1;
    }

    /* VK_EXT_sample_locations has properties and a pipeline-stage state, no feature struct of its
     * own: enabling the extension is what asks the driver for it. */
    VkPhysicalDeviceSampleLocationsPropertiesEXT sample_props = {
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SAMPLE_LOCATIONS_PROPERTIES_EXT
    };
    VkPhysicalDeviceDynamicRenderingFeatures dynamic_rendering = { 0 };
    dynamic_rendering.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES;
    VkPhysicalDeviceProperties2 props2 = { 0 };
    props2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
    props2.pNext = &sample_props;
    vkGetPhysicalDeviceProperties2(p.physical, &props2);
    VkPhysicalDeviceFeatures2 features2 = { 0 };
    features2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
    features2.pNext = &dynamic_rendering;
    vkGetPhysicalDeviceFeatures2(p.physical, &features2);
    printf("dynamicRendering %d, variableSampleLocations %d, sampleLocationSampleCounts 0x%x\n",
           dynamic_rendering.dynamicRendering, sample_props.variableSampleLocations,
           sample_props.sampleLocationSampleCounts);
    if (!dynamic_rendering.dynamicRendering) {
        printf("FAIL no dynamicRendering\n");
        return 1;
    }
    dynamic_rendering.dynamicRendering = VK_TRUE;
    if (use_sample_locations &&
        !(sample_props.sampleLocationSampleCounts & (uint32_t)samples)) {
        printf("FAIL sample locations not usable for %dx MSAA\n", samples);
        return 1;
    }

    const char *enabled[] = { VK_EXT_SAMPLE_LOCATIONS_EXTENSION_NAME };
    float priority = 1.0f;
    VkDeviceQueueCreateInfo queue_info = { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO };
    VkDeviceCreateInfo device_info = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO };
    device_info.pNext = &dynamic_rendering;
    device_info.queueCreateInfoCount = 1;
    device_info.pQueueCreateInfos = &queue_info;
    if (use_sample_locations) {
        device_info.enabledExtensionCount = 1;
        device_info.ppEnabledExtensionNames = enabled;
    }

    /* A graphics queue family that can also present nothing: just the first one with GRAPHICS. */
    uint32_t family_count = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(p.physical, &family_count, NULL);
    VkQueueFamilyProperties *families = calloc(family_count ? family_count : 1, sizeof(*families));
    vkGetPhysicalDeviceQueueFamilyProperties(p.physical, &family_count, families);
    p.family = UINT32_MAX;
    for (uint32_t i = 0; i < family_count; ++i)
        if (families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) {
            p.family = i;
            break;
        }
    free(families);
    if (p.family == UINT32_MAX) {
        printf("FAIL no graphics queue\n");
        return 1;
    }
    queue_info.queueFamilyIndex = p.family;
    queue_info.queueCount = 1;
    queue_info.pQueuePriorities = &priority;
    CHECK(vkCreateDevice(p.physical, &device_info, NULL, &p.device));
    vkGetDeviceQueue(p.device, p.family, 0, &p.queue);

    /* Extension commands are not loader exports: vkCmdSetSampleLocationsEXT comes from the ICD through
     * vkGetDeviceProcAddr. */
    PFN_vkCmdSetSampleLocationsEXT cmd_set_sample_locations =
        (PFN_vkCmdSetSampleLocationsEXT)vkGetDeviceProcAddr(p.device, "vkCmdSetSampleLocationsEXT");
    if (use_sample_locations && !cmd_set_sample_locations) {
        printf("FAIL the driver has no vkCmdSetSampleLocationsEXT entry point\n");
        return 1;
    }

    VkCommandPoolCreateInfo pool_info = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
    pool_info.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pool_info.queueFamilyIndex = p.family;
    CHECK(vkCreateCommandPool(p.device, &pool_info, NULL, &p.pool));
    VkCommandBufferAllocateInfo alloc = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
    alloc.commandPool = p.pool;
    alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    alloc.commandBufferCount = 1;
    CHECK(vkAllocateCommandBuffers(p.device, &alloc, &p.cmd));
    VkFenceCreateInfo fence_info = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    CHECK(vkCreateFence(p.device, &fence_info, NULL, &p.fence));

    /* Colour target: the shape a game's MSAA render target has. */
    VkImageCreateInfo image_info = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
    image_info.imageType = VK_IMAGE_TYPE_2D;
    image_info.format = VK_FORMAT_R8G8B8A8_UNORM;
    image_info.extent.width = width;
    image_info.extent.height = height;
    image_info.extent.depth = 1;
    image_info.mipLevels = 1;
    image_info.arrayLayers = 1;
    image_info.samples = (VkSampleCountFlagBits)samples;
    image_info.tiling = VK_IMAGE_TILING_OPTIMAL;
    image_info.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    image_info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    CHECK(vkCreateImage(p.device, &image_info, NULL, &p.color));
    VkMemoryRequirements requirements;
    vkGetImageMemoryRequirements(p.device, p.color, &requirements);
    VkMemoryAllocateInfo memory_info = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
    memory_info.allocationSize = requirements.size;
    memory_info.memoryTypeIndex = find_memory(&p, requirements.memoryTypeBits, 0);
    if (memory_info.memoryTypeIndex == UINT32_MAX) {
        printf("FAIL no memory type for colour\n");
        return 1;
    }
    CHECK(vkAllocateMemory(p.device, &memory_info, NULL, &p.color_mem));
    CHECK(vkBindImageMemory(p.device, p.color, p.color_mem, 0));

    VkImageViewCreateInfo view_info = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
    view_info.image = p.color;
    view_info.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view_info.format = image_info.format;
    view_info.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    view_info.subresourceRange.levelCount = 1;
    view_info.subresourceRange.layerCount = 1;
    CHECK(vkCreateImageView(p.device, &view_info, NULL, &p.color_view));

    VkFormat depth_format = VK_FORMAT_D32_SFLOAT;
    if (use_depth) {
        image_info.format = depth_format;
        image_info.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
        image_info.flags = VK_IMAGE_CREATE_SAMPLE_LOCATIONS_COMPATIBLE_DEPTH_BIT_EXT;
        CHECK(vkCreateImage(p.device, &image_info, NULL, &p.depth));
        vkGetImageMemoryRequirements(p.device, p.depth, &requirements);
        memory_info.allocationSize = requirements.size;
        memory_info.memoryTypeIndex = find_memory(&p, requirements.memoryTypeBits, 0);
        if (memory_info.memoryTypeIndex == UINT32_MAX) {
            printf("FAIL no memory type for depth\n");
            return 1;
        }
        CHECK(vkAllocateMemory(p.device, &memory_info, NULL, &p.depth_mem));
        CHECK(vkBindImageMemory(p.device, p.depth, p.depth_mem, 0));
        view_info.image = p.depth;
        view_info.format = depth_format;
        view_info.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
        CHECK(vkCreateImageView(p.device, &view_info, NULL, &p.depth_view));
    }

    VkShaderModuleCreateInfo module_info = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
    VkShaderModule vertex, fragment;
    module_info.codeSize = sizeof(kVertexSpirv);
    module_info.pCode = kVertexSpirv;
    CHECK(vkCreateShaderModule(p.device, &module_info, NULL, &vertex));
    module_info.codeSize = sizeof(kFragmentSpirv);
    module_info.pCode = kFragmentSpirv;
    CHECK(vkCreateShaderModule(p.device, &module_info, NULL, &fragment));

    VkPipelineLayoutCreateInfo layout_info = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    CHECK(vkCreatePipelineLayout(p.device, &layout_info, NULL, &p.layout));

    VkPipelineShaderStageCreateInfo stages[2] = {
        { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO },
        { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO },
    };
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vertex;
    stages[0].pName = "main";
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = fragment;
    stages[1].pName = "main";

    VkPipelineVertexInputStateCreateInfo vertex_input = {
        VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO
    };
    VkPipelineInputAssemblyStateCreateInfo input_assembly = {
        VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO
    };
    input_assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkViewport viewport = { 0.0f, 0.0f, (float)width, (float)height, 0.0f, 1.0f };
    VkRect2D scissor = { { 0, 0 }, { width, height } };
    VkPipelineViewportStateCreateInfo viewport_state = {
        VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO
    };
    viewport_state.viewportCount = 1;
    viewport_state.pViewports = &viewport;
    viewport_state.scissorCount = 1;
    viewport_state.pScissors = &scissor;
    VkPipelineRasterizationStateCreateInfo raster = {
        VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO
    };
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.cullMode = VK_CULL_MODE_NONE;
    raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    raster.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo multisample = {
        VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO
    };
    multisample.rasterizationSamples = (VkSampleCountFlagBits)samples;
    VkPipelineColorBlendAttachmentState blend_attachment;
    memset(&blend_attachment, 0, sizeof(blend_attachment));
    blend_attachment.colorWriteMask = 0xf;
    VkPipelineColorBlendStateCreateInfo blend = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
    blend.attachmentCount = 1;
    blend.pAttachments = &blend_attachment;

    VkFormat color_format = VK_FORMAT_R8G8B8A8_UNORM;
    VkPipelineRenderingCreateInfo rendering = { VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO };
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachmentFormats = &color_format;
    rendering.depthAttachmentFormat = use_depth ? depth_format : VK_FORMAT_UNDEFINED;

    /* The centered grid DXVK asks for when a game's MSAA pipeline must not actually multisample. */
    VkSampleLocationEXT center = { 0.5f, 0.5f };
    VkSampleLocationsInfoEXT locations = { VK_STRUCTURE_TYPE_SAMPLE_LOCATIONS_INFO_EXT };
    locations.sampleLocationsPerPixel = (VkSampleCountFlagBits)samples;
    locations.sampleLocationGridSize = (VkExtent2D){ 1, 1 };
    locations.sampleLocationsCount = 1;
    locations.pSampleLocations = &center;

    VkPipelineSampleLocationsStateCreateInfoEXT pipeline_locations = { 0 };
    pipeline_locations.sType = VK_STRUCTURE_TYPE_PIPELINE_SAMPLE_LOCATIONS_STATE_CREATE_INFO_EXT;
    pipeline_locations.sampleLocationsEnable = use_sample_locations ? VK_TRUE : VK_FALSE;
    pipeline_locations.sampleLocationsInfo = locations;

    VkGraphicsPipelineCreateInfo pipeline_info = { 0 };
    pipeline_info.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    pipeline_info.pNext = use_sample_locations ? (const void *)&pipeline_locations : (const void *)&rendering;
    if (use_sample_locations)
        pipeline_locations.pNext = (void *)&rendering;
    pipeline_info.stageCount = 2;
    pipeline_info.pStages = stages;
    pipeline_info.pVertexInputState = &vertex_input;
    pipeline_info.pInputAssemblyState = &input_assembly;
    pipeline_info.pViewportState = &viewport_state;
    pipeline_info.pRasterizationState = &raster;
    pipeline_info.pMultisampleState = &multisample;
    pipeline_info.pColorBlendState = &blend;
    pipeline_info.layout = p.layout;
    CHECK(vkCreateGraphicsPipelines(p.device, VK_NULL_HANDLE, 1, &pipeline_info, NULL, &p.pipeline));

    VkClearValue clears[2];
    memset(clears, 0, sizeof(clears));
    clears[0].color.float32[0] = 0.0f;
    clears[0].color.float32[3] = 1.0f;
    clears[1].depthStencil.depth = 1.0f;

    int failures = 0;
    for (int frame = 0; frame < frames; ++frame) {
        CHECK(vkResetCommandBuffer(p.cmd, 0));
        VkCommandBufferBeginInfo begin = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        CHECK(vkBeginCommandBuffer(p.cmd, &begin));

        VkImageMemoryBarrier to_attachment = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
        to_attachment.srcAccessMask = 0;
        to_attachment.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        to_attachment.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        to_attachment.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        to_attachment.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        to_attachment.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        to_attachment.image = p.color;
        to_attachment.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        to_attachment.subresourceRange.levelCount = 1;
        to_attachment.subresourceRange.layerCount = 1;
        vkCmdPipelineBarrier(p.cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                             VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, NULL, 0, NULL, 1,
                             &to_attachment);
        if (use_depth) {
            VkImageMemoryBarrier depth_barrier = to_attachment;
            depth_barrier.dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
            depth_barrier.newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
            depth_barrier.image = p.depth;
            depth_barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
            vkCmdPipelineBarrier(p.cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                 VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT, 0, 0, NULL, 0, NULL, 1,
                                 &depth_barrier);
        }

        if (use_sample_locations)
            cmd_set_sample_locations(p.cmd, &locations);

        VkRenderingAttachmentInfo color_attachment = {
            VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO
        };
        color_attachment.imageView = p.color_view;
        color_attachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        color_attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        color_attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        color_attachment.clearValue = clears[0];
        VkRenderingAttachmentInfo depth_attachment = { VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO };
        depth_attachment.imageView = p.depth_view;
        depth_attachment.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        depth_attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        depth_attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        depth_attachment.clearValue = clears[1];

        VkRenderingInfo render = { VK_STRUCTURE_TYPE_RENDERING_INFO };
        render.renderArea = (VkRect2D){ { 0, 0 }, { width, height } };
        render.layerCount = 1;
        render.colorAttachmentCount = 1;
        render.pColorAttachments = &color_attachment;
        if (use_depth)
            render.pDepthAttachment = &depth_attachment;
        vkCmdBeginRendering(p.cmd, &render);
        vkCmdBindPipeline(p.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p.pipeline);
        vkCmdDraw(p.cmd, 3, 1, 0, 0);
        vkCmdEndRendering(p.cmd);
        CHECK(vkEndCommandBuffer(p.cmd));

        VkSubmitInfo submit = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &p.cmd;
        VkResult submitted = vkQueueSubmit(p.queue, 1, &submit, p.fence);
        if (submitted != VK_SUCCESS) {
            printf("frame %d: vkQueueSubmit -> %d\n", frame, (int)submitted);
            ++failures;
            break;
        }
        VkResult waited = vkWaitForFences(p.device, 1, &p.fence, VK_TRUE, 5000000000ull);
        if (waited == VK_TIMEOUT) {
            printf("frame %d: HANG (fence not signalled within 5 s)\n", frame);
            printf("HANG after %d frames\n", frame);
            return 1;
        }
        if (waited != VK_SUCCESS) {
            printf("frame %d: vkWaitForFences -> %d\n", frame, (int)waited);
            ++failures;
            break;
        }
        CHECK(vkResetFences(p.device, 1, &p.fence));
        if (!(frame % 50))
            printf("frame %d ok\n", frame);
    }

    free_image(&p, &p.color, &p.color_mem, &p.color_view);
    free_image(&p, &p.depth, &p.depth_mem, &p.depth_view);
    vkDestroyPipeline(p.device, p.pipeline, NULL);
    vkDestroyPipelineLayout(p.device, p.layout, NULL);
    vkDestroyShaderModule(p.device, vertex, NULL);
    vkDestroyShaderModule(p.device, fragment, NULL);
    vkDestroyFence(p.device, p.fence, NULL);
    vkDestroyCommandPool(p.device, p.pool, NULL);
    vkDestroyDevice(p.device, NULL);
    vkDestroyInstance(p.instance, NULL);

    if (failures) {
        printf("FAIL %d frame(s) failed (%s, %dx MSAA, sample locations %s)\n", failures,
               use_depth ? "with depth" : "colour only", samples, use_sample_locations ? "on" : "off");
        return 1;
    }
    printf("PASS %d frames, %dx MSAA, sample locations %s%s\n", frames, samples,
           use_sample_locations ? "on" : "off", use_depth ? ", with depth" : "");
    return 0;
}
