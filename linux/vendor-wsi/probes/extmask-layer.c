/* SPDX-License-Identifier: MIT
 *
 * extmask — makes named Vulkan device extensions look absent to the client, for diagnostics only.
 *
 * Round 114: Townscaper under the Qualcomm vendor driver loses the device (VK_ERROR_DEVICE_LOST ~20 s in)
 * with the DXVK that DroidDeck-Proton 11-14.2 ships (3.1.1) and runs with DXVK 2.6.2 in the game's own
 * directory. The two differ in which driver extensions they use, and no DXVK knob covers most of them, so the
 * only way to ask "is extension X the one this driver breaks?" is to make X look absent.
 *
 * Round 115: not advertising the name is not enough. A client chains the feature or property struct of every
 * extension it knows, whether or not it enabled the extension, and asks for those features as TRUE because
 * the driver reports them. Masking eight names in round 114 therefore ended in
 * "Failed to create Vulkan device: VK_ERROR_FEATURE_NOT_PRESENT" (the WSI layer's
 * validate_requested_layer_features, i.e. our own layer, refusing a feature of an extension that is no longer
 * enabled) and the game never created a device. So an extension is hidden the way the spec means it: the name
 * disappears from vkEnumerateDeviceExtensionProperties, and its feature and property structs are unlinked from
 * the pNext chains of vkGetPhysicalDeviceFeatures2, vkGetPhysicalDeviceProperties2 and vkCreateDevice, so the
 * driver never sees them and the client reads them as unsupported.
 *
 * It is a probe, not a fix: the mask that turns the game ALIVE names the extension the vendor WSI layer has to
 * stop advertising for everyone. A fix inside that layer has to do the same three things this file does
 * (linux/vendor-wsi/README.md, round 115) - and five of the eight names cannot be hidden by a layer in front of
 * it at all, because this stack's own WSI layer implements those five and reports their features itself.
 *
 * Loader dispatch conventions: loader-layer interface v2, as in probes/../../placed/qualcomm.patch (DroidDeck's
 * placed layer) — proven inside Steam's pressure-vessel container, which is where the game runs.
 *
 * XDESX_EXTMASK="VK_EXT_sample_locations,VK_KHR_present_wait2" — comma or space separated, read once.
 *
 * Build (no cmake, no Vulkan loader needed):
 *   gcc -std=gnu11 -O2 -fPIC -fvisibility=hidden -shared -I <vulkan headers> \
 *       extmask-layer.c -ldl -lpthread -o libVkLayer_xdesx_extmask.so
 */
#define _GNU_SOURCE
#define VK_NO_PROTOTYPES
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vk_layer.h>
#include <vulkan/vulkan.h>

#define LAYER_NAME "VK_LAYER_XDESX_extmask"
#define MAX_MASK 16
#define MAX_TYPES (2 * MAX_MASK)

static char mask[MAX_MASK][VK_MAX_EXTENSION_NAME_SIZE];
static int mask_count = -1; /* -1 until read */
static uint32_t types[MAX_TYPES];
static int type_count;

/* The structs that carry a device extension's capabilities. Everything a client can request from an
 * extension it believes in travels through one of these two chains; the names are the layer's only
 * knowledge of a specific extension. */
struct capability {
    const char *extension;
    uint32_t features;   /* sType of the extension's feature struct, 0 if it has none */
    uint32_t properties; /* sType of the extension's device-property struct, 0 if it has none */
};

static const struct capability capabilities[] = {
    { "VK_KHR_shader_float_controls2", VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT_CONTROLS_2_FEATURES, 0 },
    { "VK_KHR_shader_subgroup_uniform_control_flow",
      VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_SUBGROUP_UNIFORM_CONTROL_FLOW_FEATURES_KHR, 0 },
    { "VK_EXT_border_color_swizzle", VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BORDER_COLOR_SWIZZLE_FEATURES_EXT, 0 },
    { "VK_EXT_present_timing", VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_TIMING_FEATURES_EXT, 0 },
    { "VK_KHR_present_id2", VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_ID_2_FEATURES_KHR, 0 },
    { "VK_KHR_present_wait2", VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_WAIT_2_FEATURES_KHR, 0 },
    /* One extension, two names, one struct. */
    { "VK_KHR_swapchain_maintenance1", VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SWAPCHAIN_MAINTENANCE_1_FEATURES_KHR, 0 },
    { "VK_EXT_swapchain_maintenance1", VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SWAPCHAIN_MAINTENANCE_1_FEATURES_EXT, 0 },
    /* Properties only: no feature struct, the sample-location grid is queried per device. */
    { "VK_EXT_sample_locations", 0, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SAMPLE_LOCATIONS_PROPERTIES_EXT },
};

struct instance {
    VkInstance h;
    void *key;
    PFN_vkGetInstanceProcAddr gipa;
    struct instance *next;
};

struct device {
    VkDevice h;
    void *key;
    PFN_vkGetDeviceProcAddr gdpa;
    struct device *next;
};

static struct instance *instances;
static struct device *devices;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;

/* A VkInstance/VkPhysicalDevice/VkDevice handle's first word is the loader's dispatch pointer; the layer
 * identifies an object by it (the same convention DroidDeck's placed layer uses, and the reason a physical
 * device finds its instance through the same lookup). */
static void *key(const void *h)
{
    void *k = NULL;
    if (h)
        memcpy(&k, h, sizeof(k));
    return k;
}

static struct instance *get_instance(const void *h)
{
    void *k = key(h);
    struct instance *r = NULL;
    pthread_mutex_lock(&lock);
    for (struct instance *i = instances; i; i = i->next)
        if (i->key == k) {
            r = i;
            break;
        }
    pthread_mutex_unlock(&lock);
    return r;
}

static struct device *get_device(VkDevice h)
{
    void *k = key(h);
    struct device *r = NULL;
    pthread_mutex_lock(&lock);
    for (struct device *d = devices; d; d = d->next)
        if (d->key == k) {
            r = d;
            break;
        }
    pthread_mutex_unlock(&lock);
    return r;
}

static PFN_vkVoidFunction iproc(struct instance *i, const char *n) { return i->gipa(i->h, n); }

static int is_masked(const char *name)
{
    for (int i = 0; i < mask_count; ++i)
        if (!strcmp(mask[i], name))
            return 1;
    return 0;
}

/* Read XDESX_EXTMASK once per process and turn the names into the set of struct types to unlink. */
static void load_mask(void)
{
    const char *v = getenv("XDESX_EXTMASK");
    mask_count = 0;
    type_count = 0;
    if (v) {
        while (*v && mask_count < MAX_MASK) {
            const char *end = v;
            while (*end && *end != ',' && *end != ' ' && *end != '\n')
                ++end;
            size_t len = (size_t)(end - v);
            if (len > 0 && len < VK_MAX_EXTENSION_NAME_SIZE) {
                memcpy(mask[mask_count], v, len);
                mask[mask_count][len] = '\0';
                ++mask_count;
            }
            while (*end == ',' || *end == ' ' || *end == '\n')
                ++end;
            v = end;
        }
    }

    for (int i = 0; i < mask_count; ++i) {
        for (size_t c = 0; c < sizeof(capabilities) / sizeof(*capabilities); ++c) {
            if (strcmp(mask[i], capabilities[c].extension))
                continue;
            if (capabilities[c].features)
                types[type_count++] = capabilities[c].features;
            if (capabilities[c].properties)
                types[type_count++] = capabilities[c].properties;
        }
    }

    if (mask_count > 0)
        fprintf(stderr, "xdesx-extmask: hiding %d extension(s), unlinking %d struct type(s)\n", mask_count,
                type_count);
}

static int hides_type(uint32_t sType)
{
    for (int i = 0; i < type_count; ++i)
        if (types[i] == sType)
            return 1;
    return 0;
}

/* Unlink every struct of a hidden extension from a caller's pNext chain, so neither the next layer nor the
 * driver sees a capability of an extension the client was never told about. The nodes stay untouched for the
 * client to read - as unsupported, which is what it is. */
static void strip_masked(VkBaseOutStructure **chain)
{
    while (*chain) {
        if (hides_type((*chain)->sType))
            *chain = (*chain)->pNext;
        else
            chain = &(*chain)->pNext;
    }
}

static VkResult VKAPI_CALL l_EnumerateDeviceExtensionProperties(VkPhysicalDevice p, const char *layer,
                                                               uint32_t *count, VkExtensionProperties *out)
{
    if (mask_count < 0)
        load_mask();

    struct instance *i = get_instance(p);
    if (!i)
        return VK_ERROR_INITIALIZATION_FAILED;

    PFN_vkEnumerateDeviceExtensionProperties f = (void *)iproc(i, "vkEnumerateDeviceExtensionProperties");
    if (!f)
        return VK_ERROR_INITIALIZATION_FAILED;

    /* Another layer asking (or the loader asking about this layer): never hide anything from it. */
    if (layer && strcmp(layer, LAYER_NAME))
        return f(p, layer, count, out);
    if (mask_count == 0) {
        if (!layer)
            return f(p, NULL, count, out);
        *count = 0;
        return VK_SUCCESS;
    }

    uint32_t n = 0;
    VkResult r = f(p, NULL, &n, NULL);
    if (r != VK_SUCCESS)
        return r;
    VkExtensionProperties *all = calloc((size_t)n + 1u, sizeof(*all));
    if (!all)
        return VK_ERROR_OUT_OF_HOST_MEMORY;
    r = f(p, NULL, &n, all);
    if (r != VK_SUCCESS) {
        free(all);
        return r;
    }

    uint32_t kept = 0;
    for (uint32_t j = 0; j < n; ++j)
        if (!is_masked(all[j].extensionName))
            ++kept;

    if (!out) {
        *count = kept;
        free(all);
        return VK_SUCCESS;
    }

    const uint32_t capacity = *count;
    uint32_t copied = 0;
    for (uint32_t j = 0; j < n && copied < capacity; ++j)
        if (!is_masked(all[j].extensionName))
            out[copied++] = all[j];
    *count = copied;
    free(all);
    return copied < kept ? VK_INCOMPLETE : VK_SUCCESS;
}

static void VKAPI_CALL l_GetPhysicalDeviceFeatures2(VkPhysicalDevice p, VkPhysicalDeviceFeatures2 *features)
{
    if (mask_count < 0)
        load_mask();
    struct instance *i = get_instance(p);
    if (!i || !features)
        return;
    PFN_vkGetPhysicalDeviceFeatures2 f = (void *)iproc(i, "vkGetPhysicalDeviceFeatures2");
    if (!f)
        f = (void *)iproc(i, "vkGetPhysicalDeviceFeatures2KHR");
    if (!f)
        return;
    if (type_count)
        strip_masked((VkBaseOutStructure **)&features->pNext);
    f(p, features);
}

static void VKAPI_CALL l_GetPhysicalDeviceProperties2(VkPhysicalDevice p, VkPhysicalDeviceProperties2 *properties)
{
    if (mask_count < 0)
        load_mask();
    struct instance *i = get_instance(p);
    if (!i || !properties)
        return;
    PFN_vkGetPhysicalDeviceProperties2 f = (void *)iproc(i, "vkGetPhysicalDeviceProperties2");
    if (!f)
        f = (void *)iproc(i, "vkGetPhysicalDeviceProperties2KHR");
    if (!f)
        return;
    if (type_count)
        strip_masked((VkBaseOutStructure **)&properties->pNext);
    f(p, properties);
}

static VkResult VKAPI_CALL l_CreateInstance(const VkInstanceCreateInfo *ci, const VkAllocationCallbacks *ac,
                                            VkInstance *out)
{
    VkLayerInstanceCreateInfo *link = (void *)ci->pNext;
    while (link && (link->sType != VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO ||
                    link->function != VK_LAYER_LINK_INFO))
        link = (void *)link->pNext;
    if (!link || !link->u.pLayerInfo)
        return VK_ERROR_INITIALIZATION_FAILED;

    struct instance *i = calloc(1, sizeof(*i));
    if (!i)
        return VK_ERROR_OUT_OF_HOST_MEMORY;
    i->gipa = link->u.pLayerInfo->pfnNextGetInstanceProcAddr;

    PFN_vkCreateInstance f = (void *)i->gipa(VK_NULL_HANDLE, "vkCreateInstance");
    if (!f) {
        free(i);
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    link->u.pLayerInfo = link->u.pLayerInfo->pNext;
    VkResult r = f(ci, ac, out);
    if (r != VK_SUCCESS) {
        free(i);
        return r;
    }
    i->h = *out;
    i->key = key(*out);
    pthread_mutex_lock(&lock);
    i->next = instances;
    instances = i;
    pthread_mutex_unlock(&lock);

    if (mask_count < 0)
        load_mask();
    return r;
}

static void VKAPI_CALL l_DestroyInstance(VkInstance h, const VkAllocationCallbacks *ac)
{
    struct instance *i = NULL;
    pthread_mutex_lock(&lock);
    for (struct instance **s = &instances; *s; s = &(*s)->next)
        if ((*s)->h == h) {
            i = *s;
            *s = i->next;
            break;
        }
    pthread_mutex_unlock(&lock);
    if (!i)
        return;
    PFN_vkDestroyInstance f = (void *)iproc(i, "vkDestroyInstance");
    if (f)
        f(h, ac);
    free(i);
}

static VkResult VKAPI_CALL l_CreateDevice(VkPhysicalDevice p, const VkDeviceCreateInfo *ci,
                                          const VkAllocationCallbacks *ac, VkDevice *out)
{
    struct instance *i = get_instance(p);
    if (!i)
        return VK_ERROR_INITIALIZATION_FAILED;

    VkLayerDeviceCreateInfo *link = (void *)ci->pNext;
    while (link && (link->sType != VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO ||
                    link->function != VK_LAYER_LINK_INFO))
        link = (void *)link->pNext;
    if (!link || !link->u.pLayerInfo)
        return VK_ERROR_INITIALIZATION_FAILED;

    PFN_vkCreateDevice f = (void *)link->u.pLayerInfo->pfnNextGetInstanceProcAddr(i->h, "vkCreateDevice");
    if (!f)
        return VK_ERROR_INITIALIZATION_FAILED;

    struct device *d = calloc(1, sizeof(*d));
    if (!d)
        return VK_ERROR_OUT_OF_HOST_MEMORY;
    d->gdpa = link->u.pLayerInfo->pfnNextGetDeviceProcAddr;

    link->u.pLayerInfo = link->u.pLayerInfo->pNext;

    /* The features the client asks for at device creation travel in the same chain as the loader's link
     * info, so unlink the hidden ones from a copy - the client's struct stays as it made it. */
    VkDeviceCreateInfo local = *ci;
    if (type_count)
        strip_masked((VkBaseOutStructure **)&local.pNext);

    VkResult r = f(p, &local, ac, out);
    if (r != VK_SUCCESS) {
        free(d);
        return r;
    }
    d->h = *out;
    d->key = key(*out);
    pthread_mutex_lock(&lock);
    d->next = devices;
    devices = d;
    pthread_mutex_unlock(&lock);
    return r;
}

static void VKAPI_CALL l_DestroyDevice(VkDevice h, const VkAllocationCallbacks *ac)
{
    struct device *d = NULL;
    pthread_mutex_lock(&lock);
    for (struct device **s = &devices; *s; s = &(*s)->next)
        if ((*s)->h == h) {
            d = *s;
            *s = d->next;
            break;
        }
    pthread_mutex_unlock(&lock);
    if (!d)
        return;
    PFN_vkDestroyDevice f = (void *)(d->gdpa ? d->gdpa(h, "vkDestroyDevice") : NULL);
    if (f)
        f(h, ac);
    free(d);
}

static PFN_vkVoidFunction VKAPI_CALL l_GetDeviceProcAddr(VkDevice, const char *);
static PFN_vkVoidFunction VKAPI_CALL l_GetInstanceProcAddr(VkInstance, const char *);

static PFN_vkVoidFunction instance_hook(const char *n)
{
#define HOOK(x)                                                                                    \
    if (!strcmp(n, "vk" #x))                                                                       \
        return (PFN_vkVoidFunction)l_##x;
    HOOK(CreateInstance)
    HOOK(DestroyInstance)
    HOOK(CreateDevice)
    HOOK(GetInstanceProcAddr)
    HOOK(GetDeviceProcAddr)
    HOOK(EnumerateDeviceExtensionProperties)
    HOOK(GetPhysicalDeviceFeatures2)
    HOOK(GetPhysicalDeviceProperties2)
#undef HOOK
    /* The KHR spellings of the two 1.1 calls; a client on api 1.0 or a layer that only knows them. */
    if (!strcmp(n, "vkGetPhysicalDeviceFeatures2KHR"))
        return (PFN_vkVoidFunction)l_GetPhysicalDeviceFeatures2;
    if (!strcmp(n, "vkGetPhysicalDeviceProperties2KHR"))
        return (PFN_vkVoidFunction)l_GetPhysicalDeviceProperties2;
    return NULL;
}

static PFN_vkVoidFunction VKAPI_CALL l_GetDeviceProcAddr(VkDevice h, const char *n)
{
    if (!n)
        return NULL;
    if (!strcmp(n, "vkGetDeviceProcAddr"))
        return (PFN_vkVoidFunction)l_GetDeviceProcAddr;
    struct device *d = get_device(h);
    if (!d || !d->gdpa)
        return NULL;
    PFN_vkVoidFunction next = d->gdpa(h, n);
    if (!strcmp(n, "vkDestroyDevice"))
        return (PFN_vkVoidFunction)l_DestroyDevice;
    return next;
}

static PFN_vkVoidFunction VKAPI_CALL l_GetInstanceProcAddr(VkInstance h, const char *n)
{
    if (!n)
        return NULL;
    PFN_vkVoidFunction hook = instance_hook(n);
    if (!h)
        return (!strcmp(n, "vkCreateInstance") || !strcmp(n, "vkGetInstanceProcAddr") ||
                !strcmp(n, "vkGetDeviceProcAddr") || !strcmp(n, "vkCreateDevice"))
                   ? hook
                   : NULL;
    struct instance *i = get_instance(h);
    if (!i)
        return NULL;
    PFN_vkVoidFunction next = i->gipa(h, n);
    return hook ? hook : next;
}

static PFN_vkVoidFunction VKAPI_CALL l_GetPhysicalDeviceProcAddr(VkInstance h, const char *n)
{
    struct instance *i = get_instance(h);
    if (!i || !n)
        return NULL;
    PFN_vkVoidFunction hook = instance_hook(n);
    if (hook)
        return hook;
    return i->gipa(h, n);
}

__attribute__((visibility("default"))) VkResult VKAPI_CALL
vkNegotiateLoaderLayerInterfaceVersion(VkNegotiateLayerInterface *v)
{
    if (!v || v->sType != LAYER_NEGOTIATE_INTERFACE_STRUCT || v->loaderLayerInterfaceVersion < 2)
        return VK_ERROR_INITIALIZATION_FAILED;
    v->loaderLayerInterfaceVersion = 2;
    v->pfnGetInstanceProcAddr = l_GetInstanceProcAddr;
    v->pfnGetDeviceProcAddr = l_GetDeviceProcAddr;
    v->pfnGetPhysicalDeviceProcAddr = l_GetPhysicalDeviceProcAddr;
    return VK_SUCCESS;
}
