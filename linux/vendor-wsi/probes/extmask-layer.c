/* SPDX-License-Identifier: MIT
 *
 * extmask-layer — hides named Vulkan device extensions from the client, for diagnostics only.
 *
 * Round 114: Townscaper under the Qualcomm vendor driver loses the device (VK_ERROR_DEVICE_LOST ~20 s in)
 * with the DXVK that DroidDeck-Proton 11-14.2 ships (3.1.1) and runs with DXVK 2.6.2 in the game's own
 * directory. The two differ in which driver extensions they use, and no DXVK knob covers most of them, so the
 * only way to ask "is extension X the one this driver breaks?" is to stop advertising X. This layer does exactly
 * that and nothing else: it removes the names in XDESX_EXTMASK (comma or space separated) from
 * vkEnumerateDeviceExtensionProperties. Every other call is forwarded untouched.
 *
 * It is a probe, not a fix: a client only enables an extension it was told about, so masking the name is
 * enough to keep DXVK off that path, and the mask that turns the game ALIVE names the extension the layer has
 * to stop advertising for everyone (linux/vendor-wsi/vendor-extension-mask.patch).
 *
 * Loader dispatch conventions: loader-layer interface v2, as in
 * probes/../../placed/qualcomm.patch (DroidDeck's placed layer) — proven inside Steam's pressure-vessel
 * container, which is where the game runs.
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

static char mask[MAX_MASK][VK_MAX_EXTENSION_NAME_SIZE];
static int mask_count = -1; /* -1 until read */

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

/* XDESX_EXTMASK="VK_EXT_sample_locations,VK_KHR_dynamic_rendering_local_read" — read once per process. */
static void load_mask(void)
{
    const char *v = getenv("XDESX_EXTMASK");
    mask_count = 0;
    if (!v)
        return;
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

static int is_masked(const char *name)
{
    for (int i = 0; i < mask_count; ++i)
        if (!strcmp(mask[i], name))
            return 1;
    return 0;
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
    VkResult r = f(p, ci, ac, out);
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
#undef HOOK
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
    if (!strcmp(n, "vkEnumerateDeviceExtensionProperties"))
        return (PFN_vkVoidFunction)l_EnumerateDeviceExtensionProperties;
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
