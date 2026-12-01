#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <linux/dma-buf.h>
#include <map>
#include <memory>
#include <mutex>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>
#include <vulkan/vulkan.h>
struct Gpu {
    VkPhysicalDeviceMemoryProperties memoryTypes{};
    VkInstance instance{};
    VkDevice device{};
    PFN_vkGetMemoryFdKHR getfd{};
    unsigned family = 0;
    bool ok = false;
    Gpu() {
        VkApplicationInfo a{VK_STRUCTURE_TYPE_APPLICATION_INFO};
        a.apiVersion = VK_API_VERSION_1_2;
        VkInstanceCreateInfo ci{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        ci.pApplicationInfo = &a;
        if (vkCreateInstance(&ci, nullptr, &instance))
            return;
        uint32_t n = 1;
        VkPhysicalDevice p;
        if (vkEnumeratePhysicalDevices(instance, &n, &p) != VK_SUCCESS || !n)
            return;
        VkPhysicalDeviceDriverProperties driver{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
        VkPhysicalDeviceProperties2 properties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &driver};
        vkGetPhysicalDeviceProperties2(p, &properties);
        if (properties.properties.apiVersion < VK_API_VERSION_1_2 ||
            driver.driverID != VK_DRIVER_ID_QUALCOMM_PROPRIETARY)
            return;
        vkGetPhysicalDeviceMemoryProperties(p, &memoryTypes);
        VkFormatProperties formats{};
        vkGetPhysicalDeviceFormatProperties(p, VK_FORMAT_R8G8B8A8_UNORM, &formats);
        constexpr auto required = VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
        if ((formats.linearTilingFeatures & required) != required)
            return;
        vkGetPhysicalDeviceQueueFamilyProperties(p, &n, nullptr);
        std::vector<VkQueueFamilyProperties> f(n);
        vkGetPhysicalDeviceQueueFamilyProperties(p, &n, f.data());
        unsigned i = 0;
        while (i < n && !(f[i].queueFlags & VK_QUEUE_COMPUTE_BIT))
            ++i;
        if (i == n)
            return;
        family = i;
        float pr = 1;
        VkDeviceQueueCreateInfo q{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        q.queueFamilyIndex = i;
        q.queueCount = 1;
        q.pQueuePriorities = &pr;
        VkDeviceCreateInfo dc{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        dc.pQueueCreateInfos = &q;
        dc.queueCreateInfoCount = 1;
        const char *ext = "VK_KHR_external_memory_fd";
        dc.ppEnabledExtensionNames = &ext;
        dc.enabledExtensionCount = 1;
        if (vkCreateDevice(p, &dc, nullptr, &device))
            return;
        getfd = (PFN_vkGetMemoryFdKHR)vkGetDeviceProcAddr(device, "vkGetMemoryFdKHR");
        ok = getfd;
    }
};
static Gpu &gpu() {
    static Gpu *g = new Gpu;
    return *g;
}
// A GL import and its VA aliases retain the same allocation. The last reader
// exports a fence before the producer can recycle it.
struct Slot {
    VkDevice device{};
    VkImage image{};
    VkImageView view{};
    bool initialized = false;
    VkDeviceMemory mem{};
    int fd = -1;
    unsigned w = 0, h = 0, stride = 0;
    size_t bytes = 0;
    std::mutex lock;
    std::condition_variable cv;
    unsigned readers = 0;
    bool writing = false, valid = true;
    std::vector<int> fences;
    ~Slot() {
        for (int f : fences)
            close(f);
        if (fd >= 0)
            close(fd);
        if (view)
            vkDestroyImageView(device, view, nullptr);
        if (image)
            vkDestroyImage(device, image, nullptr);
        if (mem)
            vkFreeMemory(device, mem, nullptr);
    }
};
using Ref = std::shared_ptr<Slot>;
using Key = std::pair<dev_t, ino_t>;
static std::mutex maplock;
static std::map<Key, std::weak_ptr<Slot>> slots;
static Key key(int fd) {
    struct stat s{};
    if (fstat(fd, &s))
        return {};
    return {s.st_dev, s.st_ino};
}
extern "C" void *xdesx_video_allocate(unsigned w, unsigned h, int *fd, unsigned *stride,
                                      unsigned long *bytes) {
    auto &g = gpu();
    if (!g.ok || !w || !h || w > 8192 || h > 8192)
        return nullptr;
    auto s = std::make_shared<Slot>();
    s->device = g.device;
    s->w = w;
    s->h = h;
    VkExternalMemoryImageCreateInfo ext{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO};
    ext.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT;
    VkImageCreateInfo ic{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ic.pNext = &ext;
    ic.imageType = VK_IMAGE_TYPE_2D;
    ic.format = VK_FORMAT_R8G8B8A8_UNORM;
    ic.extent = {w, h, 1};
    ic.mipLevels = ic.arrayLayers = 1;
    ic.samples = VK_SAMPLE_COUNT_1_BIT;
    ic.tiling = VK_IMAGE_TILING_LINEAR;
    ic.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
               VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_STORAGE_BIT;
    if (vkCreateImage(g.device, &ic, nullptr, &s->image))
        return nullptr;
    VkMemoryRequirements req{};
    vkGetImageMemoryRequirements(g.device, s->image, &req);
    if (!req.memoryTypeBits)
        return nullptr;
    VkMemoryDedicatedAllocateInfo dedicated{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
    dedicated.image = s->image;
    VkExportMemoryAllocateInfo exp{VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO};
    exp.handleTypes = ext.handleTypes;
    exp.pNext = &dedicated;
    VkMemoryAllocateInfo mi{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    mi.pNext = &exp;
    mi.allocationSize = req.size;
    mi.memoryTypeIndex = __builtin_ctz(req.memoryTypeBits);
    if (vkAllocateMemory(g.device, &mi, nullptr, &s->mem) || vkBindImageMemory(g.device, s->image, s->mem, 0))
        return nullptr;
    VkMemoryGetFdInfoKHR fi{VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR};
    fi.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT;
    fi.memory = s->mem;
    if (g.getfd(g.device, &fi, &s->fd))
        return nullptr;
    VkImageSubresource sub{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0};
    VkSubresourceLayout l{};
    vkGetImageSubresourceLayout(g.device, s->image, &sub, &l);
    if (l.offset || l.rowPitch < w * 4 || l.rowPitch > 65535 || l.rowPitch * h > req.size ||
        req.size > UINT32_MAX)
        return nullptr;
    dma_buf_export_sync_file probe{};
    probe.flags = DMA_BUF_SYNC_READ;
    if (ioctl(s->fd, DMA_BUF_IOCTL_EXPORT_SYNC_FILE, &probe))
        return nullptr;
    if (probe.fd >= 0)
        close(probe.fd);
    s->stride = *stride = l.rowPitch;
    s->bytes = *bytes = req.size;
    *fd = s->fd;
    std::lock_guard<std::mutex> guard(maplock);
    for (auto it = slots.begin(); it != slots.end();) {
        if (it->second.expired())
            it = slots.erase(it);
        else
            ++it;
    }
    slots[key(s->fd)] = s;
    return new Ref(s);
}
extern "C" void *xdesx_video_find(int fd, unsigned w, unsigned h, unsigned stride) {
    std::lock_guard<std::mutex> guard(maplock);
    auto it = slots.find(key(fd));
    if (it == slots.end())
        return nullptr;
    auto s = it->second.lock();
    if (!s || s->w != w || s->h != h || s->stride != stride)
        return nullptr;
    return new Ref(s);
}
extern "C" void xdesx_video_release(void *ptr) { delete (Ref *)ptr; }
extern "C" bool xdesx_video_acquire_access(void *ptr, bool writer) {
    auto s = *((Ref *)ptr);
    std::unique_lock<std::mutex> guard(s->lock);
    if (!s->cv.wait_for(guard, std::chrono::milliseconds(400),
                        [&] { return !s->writing && (!writer || !s->readers); })) {
        fprintf(stderr, "xdesx-video busy writer=%d readers=%u\n", writer, s->readers);
        return false;
    }
    if (!s->valid)
        return false;
    if (!writer) {
        s->readers++;
        return true;
    }
    s->writing = true;
    while (!s->fences.empty()) {
        struct pollfd p{s->fences.back(), POLLIN, 0};
        int ret;
        do {
            ret = poll(&p, 1, 400);
        } while (ret < 0 && errno == EINTR);
        if (ret != 1 || p.revents != POLLIN) {
            s->writing = false;
            s->cv.notify_all();
            return false;
        }
        close(p.fd);
        s->fences.pop_back();
    }
    return true;
}
extern "C" void xdesx_video_release_access(void *ptr, bool writer, int fd) {
    auto s = *((Ref *)ptr);
    std::lock_guard<std::mutex> guard(s->lock);
    if (writer) {
        s->writing = false;
        if (fd == -2)
            s->valid = false;
    } else {
        if (fd == -2)
            s->valid = false;
        if (fd >= 0) {
            for (auto it = s->fences.begin(); it != s->fences.end();) {
                struct pollfd p{*it, POLLIN, 0};
                if (poll(&p, 1, 0) == 1 && p.revents == POLLIN) {
                    close(*it);
                    it = s->fences.erase(it);
                } else
                    ++it;
            }
            s->fences.push_back(fd);
        }
        --s->readers;
    }
    s->cv.notify_all();
}
extern "C" int xdesx_video_duplicate_fd(void *ptr, unsigned long *bytes) {
    auto s = *((Ref *)ptr);
    *bytes = s->bytes;
    return fcntl(s->fd, F_DUPFD_CLOEXEC, 0);
}

#include "nv12-shader.h"
struct Input {
    VkBuffer buf{};
    VkDeviceMemory mem{};
    int fd = -1;
    unsigned width{}, height{}, uv{}, bytes{};
    VkDevice dev{};
    void *mapped{};
    std::mutex access;
    ~Input() {
        if (mapped) vkUnmapMemory(dev, mem);
        if (fd >= 0)
            close(fd);
        if (buf)
            vkDestroyBuffer(dev, buf, nullptr);
        if (mem)
            vkFreeMemory(dev, mem, nullptr);
    }
};
using In = std::shared_ptr<Input>;
static std::map<Key, std::weak_ptr<Input>> inputs;

// Mesa checks the source extent and transfers one complete NV12 plane.
// Only allocations owned by this producer have a coherent Vulkan mapping.
extern "C" bool xdesx_video_write_plane(int fd, uint64_t offset, unsigned pitch,
                                       const void *src, unsigned stride, size_t width, unsigned rows) {
    In in;
    {
        std::lock_guard<std::mutex> guard(maplock);
        auto it = inputs.find(key(fd));
        if (it != inputs.end()) in = it->second.lock();
    }
    if (!in || !in->mapped || !src || width != in->width || pitch != width || stride < width ||
        !((offset == 0 && rows == in->height) || (offset == in->uv && rows == in->height/2)))
        return false;
    std::lock_guard<std::mutex> guard(in->access);
    static const bool reported = [] {
        if (getenv("XDESX_VIDEO_STATS")) fprintf(stderr, "xdesx-video coherent NV12 write active\n");
        return true;
    }();
    (void)reported;
    auto dst = static_cast<unsigned char *>(in->mapped) + offset;
    auto source = static_cast<const unsigned char *>(src);
    if (stride == width) memcpy(dst, source, width * rows);
    else for (unsigned y = 0; y < rows; ++y) memcpy(dst + y*pitch, source + size_t(y)*stride, width);
    return true;
}
extern "C" void *xdesx_video_allocate_nv12(unsigned w, unsigned h, int *fd, unsigned *offset,
                                           unsigned *size) {
    auto &g = gpu();
    if (!g.ok || w % 64 || h % 16 || w > 8192 || h > 8192 || !w || !h)
        return nullptr;
    auto x = std::make_shared<Input>();
    x->dev = g.device;
    x->width = w;
    x->height = h;
    x->uv = (w * h + 4095) & ~4095u;
    x->bytes = (x->uv + w * h / 2 + 4095) & ~4095u;
    VkExternalMemoryBufferCreateInfo ext{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO};
    ext.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT;
    VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    info.pNext = &ext;
    info.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    info.size = x->bytes;
    if (vkCreateBuffer(x->dev, &info, nullptr, &x->buf))
        return nullptr;
    VkMemoryRequirements req{};
    vkGetBufferMemoryRequirements(x->dev, x->buf, &req);
    if (!req.memoryTypeBits)
        return nullptr;
    VkMemoryDedicatedAllocateInfo dedicated{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
    dedicated.buffer = x->buf;
    VkExportMemoryAllocateInfo exp{VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO};
    exp.handleTypes = ext.handleTypes;
    exp.pNext = &dedicated;
    VkMemoryAllocateInfo a{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    a.pNext = &exp;
    a.allocationSize = req.size;
    // The decoder bridge writes NV12 from the host, then the shader reads it.
    constexpr auto required = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    a.memoryTypeIndex = UINT32_MAX;
    for (uint32_t i=0; i<g.memoryTypes.memoryTypeCount; ++i) {
        if ((req.memoryTypeBits & (1u << i)) &&
            (g.memoryTypes.memoryTypes[i].propertyFlags & required) == required) {
            a.memoryTypeIndex=i;
            break;
        }
    }
    if (a.memoryTypeIndex == UINT32_MAX) return nullptr;
    if (vkAllocateMemory(x->dev, &a, nullptr, &x->mem) || vkBindBufferMemory(x->dev, x->buf, x->mem, 0))
        return nullptr;
    VkMemoryGetFdInfoKHR fi{VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR};
    fi.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT;
    fi.memory = x->mem;
    if (g.getfd(x->dev, &fi, &x->fd))
        return nullptr;
    dma_buf_export_sync_file probe{};
    probe.flags = DMA_BUF_SYNC_READ;
    if (ioctl(x->fd, DMA_BUF_IOCTL_EXPORT_SYNC_FILE, &probe))
        return nullptr;
    if (probe.fd >= 0)
        close(probe.fd);
    void *mapped = nullptr;
    if (vkMapMemory(x->dev, x->mem, 0, VK_WHOLE_SIZE, 0, &mapped) == VK_SUCCESS) {
        x->mapped = mapped;
        std::lock_guard<std::mutex> guard(maplock);
        for (auto it = inputs.begin(); it != inputs.end();)
            if (it->second.expired()) it = inputs.erase(it); else ++it;
        auto id = key(x->fd);
        if (id.second) inputs[id] = x;
    }
    *fd = x->fd;
    *offset = x->uv;
    *size = x->bytes;
    return new In(x);
}
extern "C" void xdesx_video_release_nv12(void *p) { delete (In *)p; }
struct Compute {
    VkDevice d{};
    VkQueue queue{};
    VkDescriptorSetLayout desc{};
    VkPipelineLayout layout{};
    VkPipeline pipeline{};
    VkDescriptorPool pool{};
    VkDescriptorSet set{};
    VkCommandPool cmdpool{};
    VkCommandBuffer cmd{};
    VkFence done{};
    bool ready = false;
    std::mutex lock;
    Compute() {
        auto &g = gpu();
        if (!g.ok)
            return;
        d = g.device;
        vkGetDeviceQueue(d, g.family, 0, &queue);
        VkDescriptorSetLayoutBinding bindings[2] = {
            {0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
            {1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr}};
        VkDescriptorSetLayoutCreateInfo di{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        di.bindingCount = 2;
        di.pBindings = bindings;
        if (vkCreateDescriptorSetLayout(d, &di, nullptr, &desc))
            return;
        VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT, 0, 16};
        VkPipelineLayoutCreateInfo li{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        li.setLayoutCount = li.pushConstantRangeCount = 1;
        li.pSetLayouts = &desc;
        li.pPushConstantRanges = &range;
        if (vkCreatePipelineLayout(d, &li, nullptr, &layout))
            return;
        VkShaderModuleCreateInfo si{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        si.codeSize = sizeof(shader);
        si.pCode = shader;
        VkShaderModule sh{};
        if (vkCreateShaderModule(d, &si, nullptr, &sh))
            return;
        VkComputePipelineCreateInfo pc{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        pc.layout = layout;
        pc.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
        pc.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        pc.stage.module = sh;
        pc.stage.pName = "main";
        auto ret = vkCreateComputePipelines(d, VK_NULL_HANDLE, 1, &pc, nullptr, &pipeline);
        vkDestroyShaderModule(d, sh, nullptr);
        if (ret)
            return;
        VkDescriptorPoolSize sizes[2] = {{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1},
                                         {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1}};
        VkDescriptorPoolCreateInfo pi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        pi.maxSets = 1;
        pi.poolSizeCount = 2;
        pi.pPoolSizes = sizes;
        if (vkCreateDescriptorPool(d, &pi, nullptr, &pool))
            return;
        VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        alloc.descriptorPool = pool;
        alloc.descriptorSetCount = 1;
        alloc.pSetLayouts = &desc;
        if (vkAllocateDescriptorSets(d, &alloc, &set))
            return;
        VkCommandPoolCreateInfo pi2{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pi2.queueFamilyIndex = g.family;
        pi2.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        if (vkCreateCommandPool(d, &pi2, nullptr, &cmdpool))
            return;
        VkCommandBufferAllocateInfo ci{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ci.commandPool = cmdpool;
        ci.commandBufferCount = 1;
        if (vkAllocateCommandBuffers(d, &ci, &cmd))
            return;
        VkFenceCreateInfo fc{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        ready = vkCreateFence(d, &fc, nullptr, &done) == VK_SUCCESS;
    }
};
extern "C" int xdesx_video_convert_nv12(void *source, void *dest) {
    static Compute work;
    auto &k = work;
    if (!source || !dest || !k.ready)
        return -1;
    std::lock_guard<std::mutex> guard(k.lock);
    auto in = *(In *)source;
    std::lock_guard<std::mutex> input_guard(in->access);
    auto s = *(Ref *)dest;
    if (in->width != s->w || in->height != s->h)
        return -1;
    auto q = gpu().family;
    VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    if (!s->view) {
        VkImageViewCreateInfo v{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        v.image = s->image;
        v.viewType = VK_IMAGE_VIEW_TYPE_2D;
        v.format = VK_FORMAT_R8G8B8A8_UNORM;
        v.subresourceRange = range;
        if (vkCreateImageView(k.d, &v, nullptr, &s->view))
            return -1;
    }
    VkDescriptorBufferInfo bi{in->buf, 0, in->bytes};
    VkDescriptorImageInfo ii{VK_NULL_HANDLE, s->view, VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet sets[2]{};
    for (int i = 0; i < 2; ++i) {
        sets[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        sets[i].dstSet = k.set;
        sets[i].dstBinding = i;
        sets[i].descriptorCount = 1;
    }
    sets[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    sets[0].pBufferInfo = &bi;
    sets[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    sets[1].pImageInfo = &ii;
    vkUpdateDescriptorSets(k.d, 2, sets, 0, nullptr);
    if (vkResetCommandBuffer(k.cmd, 0) || vkResetFences(k.d, 1, &k.done))
        return -1;
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    if (vkBeginCommandBuffer(k.cmd, &begin))
        return -1;
    VkBufferMemoryBarrier bb{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
    bb.buffer = in->buf;
    bb.size = VK_WHOLE_SIZE;
    bb.srcQueueFamilyIndex = VK_QUEUE_FAMILY_EXTERNAL;
    bb.dstQueueFamilyIndex = q;
    bb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    VkImageMemoryBarrier ib{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    ib.image = s->image;
    ib.subresourceRange = range;
    ib.srcQueueFamilyIndex = s->initialized ? VK_QUEUE_FAMILY_EXTERNAL : VK_QUEUE_FAMILY_IGNORED;
    ib.dstQueueFamilyIndex = s->initialized ? q : VK_QUEUE_FAMILY_IGNORED;
    ib.oldLayout = s->initialized ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_UNDEFINED;
    ib.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    ib.dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    vkCmdPipelineBarrier(k.cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0,
                         0, nullptr, 1, &bb, 1, &ib);
    vkCmdBindPipeline(k.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, k.pipeline);
    vkCmdBindDescriptorSets(k.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, k.layout, 0, 1, &k.set, 0, nullptr);
    unsigned params[4] = {s->w, s->h, s->w, in->uv};
    vkCmdPushConstants(k.cmd, k.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, 16, params);
    vkCmdDispatch(k.cmd, (s->w + 15) / 16, (s->h + 15) / 16, 1);
    bb.srcQueueFamilyIndex = q;
    bb.dstQueueFamilyIndex = VK_QUEUE_FAMILY_EXTERNAL;
    bb.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
    bb.dstAccessMask = 0;
    ib.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
    ib.srcQueueFamilyIndex = q;
    ib.dstQueueFamilyIndex = VK_QUEUE_FAMILY_EXTERNAL;
    ib.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    ib.dstAccessMask = 0;
    vkCmdPipelineBarrier(k.cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0,
                         0, nullptr, 1, &bb, 1, &ib);
    if (vkEndCommandBuffer(k.cmd))
        return -1;
    VkSubmitInfo sub{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    sub.commandBufferCount = 1;
    sub.pCommandBuffers = &k.cmd;
    if (vkQueueSubmit(k.queue, 1, &sub, k.done) != VK_SUCCESS) return -2;
    if (vkWaitForFences(k.d, 1, &k.done, VK_TRUE, UINT64_MAX) != VK_SUCCESS) return -2;
    s->initialized = true;
    return 0;
}
