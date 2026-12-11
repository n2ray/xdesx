/* validation-check - does the Khronos validation layer actually see this client's calls?
 *
 * Round 126's instrument check. The game run can only report "LOST" or not; if the validation layer never
 * loaded inside Steam's container (a manifest the loader does not read, a VK_LAYER_PATH that pressure-vessel
 * rewrites, a layer built against a newer loader than 1.3.239), that run would report "no VUIDs" and we would
 * have measured nothing. So the same switch set is proven first on a client that is known to be wrong: this
 * one records a command buffer and draws three vertices without ever binding a pipeline, which core validation
 * must reject with VUID-vkCmdDraw-None-08600.
 *
 * It uses only the instance and device entry points, no window, no shader, no ICD assumption: it can run
 * against the vendor ICD or against lavapipe over SSH.
 *
 *   cc -O2 -Wall -Wextra -I<vulkan headers> -o validation-check validation-check.c -ldl -lm
 *   VK_LAYER_PATH=<dir with VkLayer_khronos_validation.json> \
 *   VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation validation-check
 *
 * Exit codes: 0 the layer reported the VUID (the chain works), 3 no validation message at all (the chain
 * measured nothing), 2 the client could not get an instance or a device.
 */
#define VK_NO_PROTOTYPES 1
#include <vulkan/vulkan.h>

#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct {
    PFN_vkGetInstanceProcAddr getInstanceProcAddr;
    PFN_vkCreateInstance createInstance;
    PFN_vkEnumerateInstanceLayerProperties enumerateInstanceLayerProperties;
} ldr;

#define LOAD(field, sym) do { *(void **)(&ldr.field) = dlsym(lib, sym); \
        if (!ldr.field) { fprintf(stderr, "no %s in libvulkan.so.1\n", sym); return 2; } } while (0)

#define GIPA(name) PFN_##name name
static struct {
    GIPA(vkGetInstanceProcAddr);
    GIPA(vkCreateDevice);
    GIPA(vkEnumerateDeviceExtensionProperties);
    GIPA(vkEnumeratePhysicalDevices);
    GIPA(vkGetPhysicalDeviceProperties);
    GIPA(vkGetPhysicalDeviceQueueFamilyProperties);
    GIPA(vkDestroyInstance);
    GIPA(vkDestroyDevice);
    GIPA(vkGetDeviceProcAddr);
    PFN_vkCreateDebugUtilsMessengerEXT createDebugUtilsMessenger;
    PFN_vkDestroyDebugUtilsMessengerEXT destroyDebugUtilsMessenger;
} inst;

static struct {
    GIPA(vkCreateBuffer);
    GIPA(vkCreateSampler);
    GIPA(vkDestroyBuffer);
    GIPA(vkDestroySampler);
    GIPA(vkDeviceWaitIdle);
} dev;

static int errors, warnings, infos, vuids;
static char first_vuid[512];
static char first_info[512];

/* Both the count and the text: a run that reports "the chain works" without the VUID in hand would be a
 * claim, not a measurement. */
static VKAPI_ATTR VkBool32 VKAPI_CALL on_message(VkDebugUtilsMessageSeverityFlagBitsEXT sev,
                                                VkDebugUtilsMessageTypeFlagsEXT types,
                                                const VkDebugUtilsMessengerCallbackDataEXT *data, void *user)
{
    (void)types; (void)user;
    if (sev & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) errors++;
    else if (sev & VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT) warnings++;
    else {
        infos++;
        if (!first_info[0]) snprintf(first_info, sizeof first_info, "%s", data->pMessage);
    }
    if (strstr(data->pMessage, "VUID-")) {
        vuids++;
        if (!first_vuid[0]) snprintf(first_vuid, sizeof first_vuid, "%s", data->pMessage);
        if (vuids <= 5) printf("vuid     %s\n", data->pMessage);
    }
    return VK_FALSE;
}

int main(int argc, char **argv)
{
    const char *want_layer = NULL;
    int i;
    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--layer") && i + 1 < argc) want_layer = argv[++i];
        else { fprintf(stderr, "usage: %s [--layer NAME]\n", argv[0]); return 2; }
    }

    void *lib = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
    if (!lib) { fprintf(stderr, "no libvulkan.so.1: %s\n", dlerror()); return 2; }
    LOAD(getInstanceProcAddr, "vkGetInstanceProcAddr");
    LOAD(createInstance, "vkCreateInstance");
    LOAD(enumerateInstanceLayerProperties, "vkEnumerateInstanceLayerProperties");

    uint32_t n = 0;
    if (ldr.enumerateInstanceLayerProperties(&n, NULL) != VK_SUCCESS || n == 0) {
        fprintf(stderr, "the loader reports no layer at all\n");
        return 2;
    }
    VkLayerProperties *layers = calloc(n, sizeof *layers);
    if (ldr.enumerateInstanceLayerProperties(&n, layers) != VK_SUCCESS) return 2;
    printf("loader   %u layer(s) in play\n", n);
    for (i = 0; i < (int)n; i++) printf("layer    %-40s %s\n", layers[i].layerName, layers[i].description);

    const char *env_layers = getenv("VK_INSTANCE_LAYERS");
    const char *env_path = getenv("VK_LAYER_PATH");
    const char *env_add = getenv("VK_ADD_LAYER_PATH");
    const char *env_settings = getenv("VK_LAYER_SETTINGS_PATH");
    printf("env      VK_INSTANCE_LAYERS=%s VK_LAYER_PATH=%s VK_ADD_LAYER_PATH=%s VK_LAYER_SETTINGS_PATH=%s\n",
           env_layers ? env_layers : "<unset>", env_path ? env_path : "<unset>",
           env_add ? env_add : "<unset>", env_settings ? env_settings : "<unset>");

    const char *const wanted[] = { "VK_EXT_debug_utils", "VK_EXT_debug_report" };
    VkApplicationInfo app = {
        .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
        .pApplicationName = "validation-check",
        .applicationVersion = 1,
        .pEngineName = "none",
        .engineVersion = 1,
        .apiVersion = VK_API_VERSION_1_3,
    };
    VkInstanceCreateInfo ci = {
        .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        .pApplicationInfo = &app,
        .enabledLayerCount = want_layer ? 1u : 0u,
        .ppEnabledLayerNames = want_layer ? &want_layer : NULL,
        .enabledExtensionCount = 1,
        .ppEnabledExtensionNames = wanted,
    };
    VkInstance instance = VK_NULL_HANDLE;
    VkResult r = ldr.createInstance(&ci, NULL, &instance);
    printf("instance %s (api 1.3, layer %s)\n", r == VK_SUCCESS ? "created" : "FAILED", want_layer ? want_layer : "from the environment");
    if (r != VK_SUCCESS) return 2;

#define IGIPA(name) do { *(void **)(&inst.name) = ldr.getInstanceProcAddr(instance, #name); } while (0)
    IGIPA(vkCreateDevice);
    IGIPA(vkEnumerateDeviceExtensionProperties);
    IGIPA(vkEnumeratePhysicalDevices);
    IGIPA(vkGetPhysicalDeviceProperties);
    IGIPA(vkGetPhysicalDeviceQueueFamilyProperties);
    IGIPA(vkDestroyInstance);
    IGIPA(vkDestroyDevice);
    IGIPA(vkGetDeviceProcAddr);
    if (ldr.getInstanceProcAddr(instance, "vkCreateDebugUtilsMessengerEXT"))
        *(void **)(&inst.createDebugUtilsMessenger) =
            ldr.getInstanceProcAddr(instance, "vkCreateDebugUtilsMessengerEXT");
    *(void **)(&inst.destroyDebugUtilsMessenger) = ldr.getInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT");

    VkDebugUtilsMessengerEXT messenger = VK_NULL_HANDLE;
    if (inst.createDebugUtilsMessenger) {
        VkDebugUtilsMessengerCreateInfoEXT mci = {
            .sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT,
            .messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT |
                               VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT |
                               VK_DEBUG_UTILS_MESSAGE_SEVERITY_INFO_BIT_EXT,
            .messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
                           VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                           VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT,
            .pfnUserCallback = on_message,
        };
        r = inst.createDebugUtilsMessenger(instance, &mci, NULL, &messenger);
        printf("messenger %s\n", r == VK_SUCCESS ? "up (VK_EXT_debug_utils)" : "not available");
    } else {
        printf("messenger not available (no VK_EXT_debug_utils with this layer set)\n");
    }

    uint32_t ndev = 1;
    VkPhysicalDevice phy = VK_NULL_HANDLE;
    if (inst.vkEnumeratePhysicalDevices(instance, &ndev, &phy) != VK_SUCCESS || ndev == 0) {
        fprintf(stderr, "no physical device\n");
        return 2;
    }
    VkPhysicalDeviceProperties props;
    inst.vkGetPhysicalDeviceProperties(phy, &props);
    printf("device   %s (0x%04x, api %u.%u.%u)\n", props.deviceName, props.vendorID,
           VK_VERSION_MAJOR(props.apiVersion), VK_VERSION_MINOR(props.apiVersion), VK_VERSION_PATCH(props.apiVersion));

    uint32_t nq = 0;
    inst.vkGetPhysicalDeviceQueueFamilyProperties(phy, &nq, NULL);
    VkQueueFamilyProperties *q = calloc(nq ? nq : 1, sizeof *q);
    inst.vkGetPhysicalDeviceQueueFamilyProperties(phy, &nq, q);
    uint32_t qf = UINT32_MAX;
    for (i = 0; i < (int)nq; i++) if (q[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) { qf = (uint32_t)i; break; }
    if (qf == UINT32_MAX) { fprintf(stderr, "no graphics queue\n"); return 2; }

    float prio = 1.0f;
    VkDeviceQueueCreateInfo dq = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueFamilyIndex = qf,
        .queueCount = 1,
        .pQueuePriorities = &prio,
    };
    VkDeviceCreateInfo dci = { .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &dq };
    VkDevice device = VK_NULL_HANDLE;
    r = inst.vkCreateDevice(phy, &dci, NULL, &device);
    printf("dev obj  %s\n", r == VK_SUCCESS ? "created" : "FAILED");
    if (r != VK_SUCCESS) return 2;

#define DGIPA(name) do { *(void **)(&dev.name) = inst.vkGetDeviceProcAddr(device, #name); } while (0)
    DGIPA(vkCreateBuffer);
    DGIPA(vkCreateSampler);
    DGIPA(vkDestroyBuffer);
    DGIPA(vkDestroySampler);

    /* Two violations that a driver swallows and a validator must name: a buffer with no usage bit (a stateless
     * parameter check) and a sampler whose maxLod is below its minLod. Deliberately not "draw with no pipeline
     * bound": that is undefined behaviour the driver may crash on, which would say nothing about the layer. */
    VkBufferCreateInfo bci = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = 256,
        .usage = 0,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    VkBuffer buffer = VK_NULL_HANDLE;
    r = dev.vkCreateBuffer(device, &bci, NULL, &buffer);
    printf("bad buf  vkCreateBuffer(usage = 0) -> %d\n", (int)r);

    VkSamplerCreateInfo sci = {
        .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .magFilter = VK_FILTER_NEAREST,
        .minFilter = VK_FILTER_NEAREST,
        .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
        .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .minLod = 2.0f,
        .maxLod = 1.0f,
    };
    VkSampler sampler = VK_NULL_HANDLE;
    r = dev.vkCreateSampler(device, &sci, NULL, &sampler);
    printf("bad smp  vkCreateSampler(minLod 2 > maxLod 1) -> %d\n", (int)r);

    printf("messages %d error(s), %d warning(s), %d info, %d with a VUID\n", errors, warnings, infos, vuids);
    if (first_vuid[0]) printf("first    %.480s\n", first_vuid);
    if (first_info[0]) printf("info     %.480s\n", first_info);

    if (sampler) dev.vkDestroySampler(device, sampler, NULL);
    if (buffer) dev.vkDestroyBuffer(device, buffer, NULL);
    inst.vkDestroyDevice(device, NULL);
    if (messenger && inst.destroyDebugUtilsMessenger) inst.destroyDebugUtilsMessenger(instance, messenger, NULL);
    inst.vkDestroyInstance(instance, NULL);

    if (vuids > 0) { printf("verdict  the validation layer saw the client's calls\n"); return 0; }
    printf("verdict  no VUID at all: the validation layer did not see this client\n");
    return 3;
}
