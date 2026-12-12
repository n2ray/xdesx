// Headless: identical fill, compute, copy and CPU comparison for SSBO, BDA allocation and BDA access.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>
#include "address.h"
#include "ssbo.h"

#define CHECK(call) do { VkResult r = (call); if (r != VK_SUCCESS) { \
    fprintf(stderr, "%s: %s (%d)\n", #call, r == VK_ERROR_DEVICE_LOST ? "LOST" : "ERROR", r); \
    exit(r == VK_ERROR_DEVICE_LOST ? 4 : r == VK_TIMEOUT ? 124 : 5); } } while (0)
#define REQUIRE(cond) do { if (!(cond)) { fprintf(stderr, "NOTAPPLIED: %s\n", #cond); exit(2); } } while (0)

enum { BYTES = 1024 * 1024, ROUNDS = 128 };
static VkDevice device;
static VkPhysicalDeviceMemoryProperties memory;
struct buf { VkBuffer buffer; VkDeviceMemory allocation; };

static struct buf allocate(int target, int address, unsigned type)
{
    struct buf b;
    VkBufferCreateInfo info = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = BYTES,
        .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
                 VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT |
                 VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | (address ? VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT : 0)
    };
    CHECK(vkCreateBuffer(device, &info, NULL, &b.buffer));
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(device, b.buffer, &req);
    unsigned host = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    if (!target || type == UINT32_MAX) {
        for (type = 0; type < memory.memoryTypeCount; ++type)
            if ((req.memoryTypeBits & (1u << type)) &&
                (target || (memory.memoryTypes[type].propertyFlags & host) == host)) break;
    }
    printf("%s type=%u allowed=%#x bytes=%llu\n", target ? "target" : "readback", type,
           req.memoryTypeBits, (unsigned long long)req.size);
    REQUIRE(type < memory.memoryTypeCount && (req.memoryTypeBits & (1u << type)));
    VkMemoryAllocateFlagsInfo flags = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO,
                                       .flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT};
    VkMemoryAllocateInfo ai = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .pNext = address ? &flags : NULL, .allocationSize = req.size, .memoryTypeIndex = type};
    CHECK(vkAllocateMemory(device, &ai, NULL, &b.allocation));
    CHECK(vkBindBufferMemory(device, b.buffer, b.allocation, 0));
    return b;
}

static void barrier(VkCommandBuffer cmd, VkPipelineStageFlags src, VkAccessFlags writes,
                    VkPipelineStageFlags dst, VkAccessFlags reads)
{
    VkMemoryBarrier m = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
                         .srcAccessMask = writes, .dstAccessMask = reads};
    vkCmdPipelineBarrier(cmd, src, dst, 0, 1, &m, 0, NULL, 0, NULL);
}

int main(int argc, char **argv)
{
    setbuf(stdout, NULL);
    REQUIRE(argc == 4);
    int placed = !strcmp(argv[1], "placed");
    int deref = !strcmp(argv[2], "address");
    int address = deref || !strcmp(argv[2], "flag");
    unsigned type = !strcmp(argv[3], "auto") ? UINT32_MAX : (unsigned)strtoul(argv[3], NULL, 10);
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
                             .pApplicationName = "xdesx-bda", .apiVersion = VK_API_VERSION_1_2};
    VkInstanceCreateInfo ii = {.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app};
    VkInstance instance;
    CHECK(vkCreateInstance(&ii, NULL, &instance));
    uint32_t n = 0;
    CHECK(vkEnumeratePhysicalDevices(instance, &n, NULL));
    REQUIRE(n > 0);
    VkPhysicalDevice devices[n];
    CHECK(vkEnumeratePhysicalDevices(instance, &n, devices));
    VkPhysicalDevice gpu = devices[0];
    VkPhysicalDeviceDriverProperties driver = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
    VkPhysicalDeviceProperties2 resultProps = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,
                                                .pNext = &driver};
    vkGetPhysicalDeviceProperties2(gpu, &resultProps);
    VkPhysicalDeviceProperties props = resultProps.properties;
    printf("driverID=%u name=%s\n", driver.driverID, driver.driverName);
    const char *vendor = getenv("XDESK_VENDOR_VULKAN");
    if (vendor && !strcmp(vendor, "1"))
        REQUIRE(driver.driverID == VK_DRIVER_ID_QUALCOMM_PROPRIETARY);
    printf("gpu=%s vendor=%#x driver=%#x layer=%s mode=%s\n",
           props.deviceName, props.vendorID, props.driverVersion, argv[1], argv[2]);
    REQUIRE(props.apiVersion >= VK_API_VERSION_1_2);
    vkGetPhysicalDeviceMemoryProperties(gpu, &memory);
    vkGetPhysicalDeviceQueueFamilyProperties(gpu, &n, NULL);
    REQUIRE(n > 0);
    VkQueueFamilyProperties families[n];
    vkGetPhysicalDeviceQueueFamilyProperties(gpu, &n, families);
    uint32_t family = 0;
    while (family < n && !(families[family].queueFlags & VK_QUEUE_COMPUTE_BIT)) ++family;
    REQUIRE(family < n);
    float priority = 1;
    VkDeviceQueueCreateInfo qi = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueFamilyIndex = family, .queueCount = 1, .pQueuePriorities = &priority};
    VkPhysicalDeviceMapMemoryPlacedFeaturesEXT map = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAP_MEMORY_PLACED_FEATURES_EXT};
    VkPhysicalDeviceVulkan12Features f = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES,
        .pNext = placed ? &map : NULL};
    VkPhysicalDeviceFeatures2 query = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &f};
    vkGetPhysicalDeviceFeatures2(gpu, &query);
    REQUIRE(!address || f.bufferDeviceAddress);
    REQUIRE(!placed || map.memoryMapPlaced);
    map.memoryMapRangePlaced = VK_FALSE;
    f = (VkPhysicalDeviceVulkan12Features){.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES,
        .pNext = placed ? &map : NULL, .bufferDeviceAddress = address};
    const char *extensions[] = {VK_EXT_MAP_MEMORY_PLACED_EXTENSION_NAME, VK_KHR_MAP_MEMORY_2_EXTENSION_NAME};
    VkDeviceCreateInfo di = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &f,
        .queueCreateInfoCount = 1, .pQueueCreateInfos = &qi,
        .enabledExtensionCount = placed ? 2 : 0, .ppEnabledExtensionNames = extensions};
    CHECK(vkCreateDevice(gpu, &di, NULL, &device));
    VkQueue queue;
    vkGetDeviceQueue(device, family, 0, &queue);
    struct buf work = allocate(1, address, type);
    puts("target bound");
    struct buf result = allocate(0, 0, 0);
    void *mapped;
    CHECK(vkMapMemory(device, result.allocation, 0, VK_WHOLE_SIZE, 0, &mapped));
    VkDeviceAddress addr = 0;
    if (address) {
        VkBufferDeviceAddressInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, .buffer = work.buffer};
        addr = vkGetBufferDeviceAddress(device, &bi);
        REQUIRE(addr && !(addr & 3));
    }

    VkDescriptorSetLayoutBinding binding = {0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL};
    VkDescriptorSetLayoutCreateInfo li = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                          .bindingCount = 1, .pBindings = &binding};
    VkDescriptorSetLayout setLayout;
    CHECK(vkCreateDescriptorSetLayout(device, &li, NULL, &setLayout));
    VkDescriptorPoolSize size = {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1};
    VkDescriptorPoolCreateInfo poolInfo = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
                                          .maxSets = 1, .poolSizeCount = 1, .pPoolSizes = &size};
    VkDescriptorPool pool;
    CHECK(vkCreateDescriptorPool(device, &poolInfo, NULL, &pool));
    VkDescriptorSetAllocateInfo sai = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
                                       .descriptorPool = pool, .descriptorSetCount = 1, .pSetLayouts = &setLayout};
    VkDescriptorSet set;
    CHECK(vkAllocateDescriptorSets(device, &sai, &set));
    VkDescriptorBufferInfo buf = {work.buffer, 0, BYTES};
    VkWriteDescriptorSet write = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set,
        .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &buf};
    vkUpdateDescriptorSets(device, 1, &write, 0, NULL);
    VkPushConstantRange range = {VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(addr)};
    VkPipelineLayoutCreateInfo layoutInfo = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1, .pSetLayouts = &setLayout, .pushConstantRangeCount = 1, .pPushConstantRanges = &range};
    VkPipelineLayout layout;
    CHECK(vkCreatePipelineLayout(device, &layoutInfo, NULL, &layout));
    VkShaderModuleCreateInfo si = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = deref ? sizeof(address_code) : sizeof(ssbo_code), .pCode = deref ? address_code : ssbo_code};
    VkShaderModule module;
    CHECK(vkCreateShaderModule(device, &si, NULL, &module));
    VkComputePipelineCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, .layout = layout,
        .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT,
                  .module = module, .pName = "main"}};
    VkPipeline pipeline;
    CHECK(vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &ci, NULL, &pipeline));
    VkCommandPoolCreateInfo pi = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = family,
                                  .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT};
    VkCommandPool commands;
    CHECK(vkCreateCommandPool(device, &pi, NULL, &commands));
    VkCommandBufferAllocateInfo cai = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
                                       .commandPool = commands, .commandBufferCount = 1};
    VkCommandBuffer cmd;
    CHECK(vkAllocateCommandBuffers(device, &cai, &cmd));
    VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd};
    VkBufferCopy region = {0, 0, BYTES};
    VkFence fence;
    VkFenceCreateInfo fi = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    CHECK(vkCreateFence(device, &fi, NULL, &fence));
    for (unsigned round = 0; round < ROUNDS; ++round) {
        uint32_t seed = 0x85ebca6bu * (round + 1);
        CHECK(vkBeginCommandBuffer(cmd, &begin));
        vkCmdFillBuffer(cmd, work.buffer, 0, BYTES, seed);
        barrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &set, 0, NULL);
        if (deref) vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(addr), &addr);
        vkCmdDispatch(cmd, BYTES / 4 / 64, 1, 1);
        barrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
        vkCmdCopyBuffer(cmd, work.buffer, result.buffer, 1, &region);
        barrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_HOST_READ_BIT);
        CHECK(vkEndCommandBuffer(cmd));
        CHECK(vkQueueSubmit(queue, 1, &submit, fence));
        CHECK(vkWaitForFences(device, 1, &fence, VK_TRUE, 10000000000ull));
        CHECK(vkResetFences(device, 1, &fence));
        for (unsigned i = 0; i < BYTES / 4; ++i) {
            uint32_t got = ((uint32_t *)mapped)[i], want = (seed ^ (i * 2654435761u)) + 37u;
            if (got != want) {
                printf("MISMATCH round=%u word=%u got=%x expected=%x\n", round, i, got, want);
                return 3;
            }
        }
    }
    vkDestroyFence(device, fence, NULL);
    vkDestroyCommandPool(device, commands, NULL);
    vkDestroyPipeline(device, pipeline, NULL);
    vkDestroyShaderModule(device, module, NULL);
    vkDestroyPipelineLayout(device, layout, NULL);
    vkDestroyDescriptorPool(device, pool, NULL);
    vkDestroyDescriptorSetLayout(device, setLayout, NULL);
    vkUnmapMemory(device, result.allocation);
    vkDestroyBuffer(device, result.buffer, NULL);
    vkDestroyBuffer(device, work.buffer, NULL);
    vkFreeMemory(device, result.allocation, NULL);
    vkFreeMemory(device, work.allocation, NULL);
    vkDestroyDevice(device, NULL);
    vkDestroyInstance(instance, NULL);
    printf("VERIFIED rounds=%u bytes=%u\n", ROUNDS, BYTES);
    return 0;
}
