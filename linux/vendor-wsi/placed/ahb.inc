/* SPDX-License-Identifier: MIT */
struct blob_desc {
    uint32_t width, height, layers, format;
    uint64_t usage;
    uint32_t stride, reserved;
    uint64_t reserved2;
};
struct native_handle_view {
    int version, num_fds, num_ints, data[];
};
static int (*blob_alloc)(const struct blob_desc *, struct AHardwareBuffer **);
static void (*blob_release)(struct AHardwareBuffer *);
static const struct native_handle_view *(*blob_handle)(const struct AHardwareBuffer *);
static pthread_once_t blob_once = PTHREAD_ONCE_INIT;
static void load_blob_api(void) {
    void *bridge = dlopen("libhybris-common.so.1", RTLD_LOCAL | RTLD_NOW);
    if (!bridge)
        return;
    void *(*op)(const char *, int) = dlsym(bridge, "hybris_dlopen");
    void *(*sym)(void *, const char *) = dlsym(bridge, "hybris_dlsym");
    void *lib = op && sym ? op("/system/lib64/libnativewindow.so", RTLD_NOW) : NULL;
    if (!lib)
        return;
    blob_alloc = sym(lib, "AHardwareBuffer_allocate");
    blob_release = sym(lib, "AHardwareBuffer_release");
    blob_handle = sym(lib, "AHardwareBuffer_getNativeHandle");
}
static VkResult open_blob(struct device *d, VkDeviceSize size, struct AHardwareBuffer **blob,
                          VkAndroidHardwareBufferPropertiesANDROID *props) {
    if (!size || size > UINT32_MAX || !blob_alloc || !blob_release || !blob_handle)
        return VK_ERROR_FEATURE_NOT_PRESENT;
    struct blob_desc desc = {size, 1, 1, 0x21, 0x1000000 | 3 | 0x30, 0, 0, 0};
    if (blob_alloc(&desc, blob))
        return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    PFN_vkGetAndroidHardwareBufferPropertiesANDROID query =
        (void *)d->gdpa(d->h, "vkGetAndroidHardwareBufferPropertiesANDROID");
    props->sType = VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_PROPERTIES_ANDROID;
    VkResult r = query ? query(d->h, *blob, props) : VK_ERROR_EXTENSION_NOT_PRESENT;
    if (r != VK_SUCCESS) {
        blob_release(*blob);
        *blob = NULL;
    }
    return r;
}
static VkResult import_blob(struct device *d, const VkMemoryAllocateInfo *ci,
                            const VkAllocationCallbacks *ac, struct memory *m,
                            VkDeviceMemory *out) {
    struct AHardwareBuffer *blob = NULL;
    VkAndroidHardwareBufferPropertiesANDROID props = {0};
    VkResult r = open_blob(d, ci->allocationSize, &blob, &props);
    if (r != VK_SUCCESS)
        return r;
    if (!(props.memoryTypeBits & (1u << ci->memoryTypeIndex)) || props.allocationSize < m->size) {
        r = VK_ERROR_INVALID_EXTERNAL_HANDLE;
        goto done;
    }
    const struct native_handle_view *handle = blob_handle(blob);
    VkImportAndroidHardwareBufferInfoANDROID imp = {
        .sType = VK_STRUCTURE_TYPE_IMPORT_ANDROID_HARDWARE_BUFFER_INFO_ANDROID,
        .buffer = blob,
        .pNext = ci->pNext};
    VkMemoryAllocateInfo info = *ci;
    info.pNext = &imp;
    info.allocationSize = props.allocationSize;
    r = d->AllocateMemory(d->h, &info, ac, out);
    if (r == VK_SUCCESS && m->exportable) {
        void *native = NULL;
        r = d->MapMemory(d->h, *out, 0, VK_WHOLE_SIZE, 0, &native);
        if (r == VK_SUCCESS) {
            FILE *maps = fopen("/proc/self/maps", "r");
            char line[1024];
            unsigned long lo, hi, inode;
            unsigned maj, min;
            while (maps && fgets(line, sizeof(line), maps)) {
                if (sscanf(line, "%lx-%lx %*s %*x %x:%x %lu", &lo, &hi, &maj, &min, &inode) != 5 ||
                    (uintptr_t)native < lo || (uintptr_t)native >= hi)
                    continue;
                for (int k = 0; handle && k < handle->num_fds; k++) {
                    struct stat st;
                    if (!fstat(handle->data[k], &st) && inode && st.st_ino == inode &&
                        st.st_dev == makedev(maj, min) && st.st_size >= 0 &&
                        (uint64_t)st.st_size >= m->size) {
                        m->fd = fcntl(handle->data[k], F_DUPFD_CLOEXEC, 0);
                        break;
                    }
                }
                break;
            }
            if (maps)
                fclose(maps);
            d->UnmapMemory(d->h, *out);
            if (m->fd < 0)
                r = VK_ERROR_INVALID_EXTERNAL_HANDLE;
        }
        if (r != VK_SUCCESS) {
            d->FreeMemory(d->h, *out, ac);
            *out = VK_NULL_HANDLE;
        }
    }
done:
    blob_release(blob);
    if (r != VK_SUCCESS && m->fd >= 0) {
        close(m->fd);
        m->fd = -1;
    }
    return r;
}
