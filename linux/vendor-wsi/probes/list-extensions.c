/* SPDX-License-Identifier: MIT
 *
 * list-extensions — what the loaded ICD advertises: device, API and driver version, then one extension name
 * per line. No window, no layer, no game: the loader's own view of the driver, so it runs over SSH.
 *
 *   ./list-extensions            every device
 *   ./list-extensions --names    just the extension names of the first device (one per line)
 *
 * Round 114 used it to tell which of the extensions DXVK 3.1.1 enables are the driver's own and which belong
 * to the WSI layer (linux/vendor-wsi/README.md).
 */
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>

int main(int argc, char **argv)
{
    int names_only = argc > 1 && !strcmp(argv[1], "--names");

    void *loader = dlopen("libvulkan.so.1", RTLD_NOW);
    if (!loader) {
        printf("FAIL no libvulkan.so.1\n");
        return 2;
    }
    PFN_vkGetInstanceProcAddr get_proc = (PFN_vkGetInstanceProcAddr)dlsym(loader, "vkGetInstanceProcAddr");
    PFN_vkCreateInstance create_instance = (PFN_vkCreateInstance)get_proc(NULL, "vkCreateInstance");
    if (!get_proc || !create_instance) {
        printf("FAIL the loader has no vkGetInstanceProcAddr/vkCreateInstance\n");
        return 2;
    }

    VkApplicationInfo app = { 0 };
    app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app.apiVersion = VK_API_VERSION_1_3;
    app.pApplicationName = "list-extensions";
    VkInstanceCreateInfo instance_info = { 0 };
    instance_info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    instance_info.pApplicationInfo = &app;
    VkInstance instance = VK_NULL_HANDLE;
    if (create_instance(&instance_info, NULL, &instance) != VK_SUCCESS) {
        printf("FAIL vkCreateInstance\n");
        return 2;
    }

    PFN_vkEnumeratePhysicalDevices enumerate_devices =
        (PFN_vkEnumeratePhysicalDevices)get_proc(instance, "vkEnumeratePhysicalDevices");
    PFN_vkEnumerateDeviceExtensionProperties enumerate_extensions =
        (PFN_vkEnumerateDeviceExtensionProperties)get_proc(instance, "vkEnumerateDeviceExtensionProperties");
    PFN_vkGetPhysicalDeviceProperties get_properties =
        (PFN_vkGetPhysicalDeviceProperties)get_proc(instance, "vkGetPhysicalDeviceProperties");

    uint32_t device_count = 0;
    if (enumerate_devices(instance, &device_count, NULL) != VK_SUCCESS || !device_count) {
        printf("FAIL no Vulkan device\n");
        return 2;
    }
    VkPhysicalDevice *devices = calloc(device_count, sizeof(*devices));
    enumerate_devices(instance, &device_count, devices);

    for (uint32_t d = 0; d < device_count; ++d) {
        VkPhysicalDeviceProperties properties;
        get_properties(devices[d], &properties);
        uint32_t count = 0;
        enumerate_extensions(devices[d], NULL, &count, NULL);
        VkExtensionProperties *extensions = calloc(count ? count : 1, sizeof(*extensions));
        enumerate_extensions(devices[d], NULL, &count, extensions);

        if (!names_only) {
            printf("DEVICE %u name=%s api=%u.%u.%u driver=0x%08x vendor=0x%04x id=0x%04x extensions=%u\n", d,
                   properties.deviceName, VK_VERSION_MAJOR(properties.apiVersion),
                   VK_VERSION_MINOR(properties.apiVersion), VK_VERSION_PATCH(properties.apiVersion),
                   properties.driverVersion, properties.vendorID, properties.deviceID, count);
        }
        for (uint32_t i = 0; i < count; ++i)
            printf("%s%s\n", names_only ? "" : "  ", extensions[i].extensionName);
        free(extensions);
        if (names_only)
            break;
    }

    free(devices);
    return 0;
}
