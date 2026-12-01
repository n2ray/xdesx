// Confirm a Vulkan producer and a GLX consumer can recycle one RGBA image.
// Exit on the first unsupported operation or stale pixel. Run with a timeout.
#include <GL/gl.h>
#include <GL/glx.h>
#include <GL/mesa_glinterop.h>
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <vulkan/vulkan.h>

#define CHECK(x)                                                                                             \
    do {                                                                                                     \
        if (!(x)) {                                                                                          \
            fprintf(stderr, "failed at line %d: %s\n", __LINE__, #x);                                        \
            return 1;                                                                                        \
        }                                                                                                    \
    } while (0)
#define VK(x)                                                                                                \
    do {                                                                                                     \
        VkResult result = (x);                                                                               \
        if (result != VK_SUCCESS) {                                                                          \
            fprintf(stderr, "%s returned %d at line %d\n", #x, result, __LINE__);                            \
            return 1;                                                                                        \
        }                                                                                                    \
    } while (0)
#define GLPROC(type, name)                                                                                   \
    type name = (type)glXGetProcAddressARB((const GLubyte *)#name);                                          \
    CHECK(name)
#define TYPE(x) .sType = VK_STRUCTURE_TYPE_##x
static const VkExternalMemoryHandleTypeFlagBits memory_type = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT;
static const VkExternalSemaphoreHandleTypeFlagBits semaphore_type =
    VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT;

/* Exercise the native one-shot handoff independently of opaque GL semaphore
 * support. The second queue belongs to a separate logical device. */
static int native_roundtrip(VkPhysicalDevice physical, uint32_t family, const VkDeviceCreateInfo *info,
                            VkDevice producer) {
    VkDevice consumer;
    VK(vkCreateDevice(physical, info, NULL, &consumer));
    VkDevice devices[] = {producer, consumer};
    VkQueue queues[2];
    VkSemaphore done[2], ready[2];
    VkFence fences[2];
    PFN_vkGetSemaphoreFdKHR export_fd[2];
    PFN_vkImportSemaphoreFdKHR import_fd[2];
    VkExportSemaphoreCreateInfo external = {TYPE(EXPORT_SEMAPHORE_CREATE_INFO),
                                            .handleTypes = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT};
    for (unsigned i = 0; i < 2; ++i) {
        vkGetDeviceQueue(devices[i], family, 0, &queues[i]);
        export_fd[i] = (PFN_vkGetSemaphoreFdKHR)vkGetDeviceProcAddr(devices[i], "vkGetSemaphoreFdKHR");
        import_fd[i] = (PFN_vkImportSemaphoreFdKHR)vkGetDeviceProcAddr(devices[i], "vkImportSemaphoreFdKHR");
        CHECK(export_fd[i] && import_fd[i]);
        VK(vkCreateSemaphore(devices[i],
                             &(VkSemaphoreCreateInfo){TYPE(SEMAPHORE_CREATE_INFO), .pNext = &external}, NULL,
                             &done[i]));
        VK(vkCreateSemaphore(devices[i], &(VkSemaphoreCreateInfo){TYPE(SEMAPHORE_CREATE_INFO)}, NULL,
                             &ready[i]));
        VK(vkCreateFence(devices[i], &(VkFenceCreateInfo){TYPE(FENCE_CREATE_INFO)}, NULL, &fences[i]));
    }
    int fd = -1;
    VkPipelineStageFlags stage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    for (unsigned n = 0; n < 64; ++n) {
        unsigned i = n % 2;
        if (n >= 2) {
            VK(vkWaitForFences(devices[i], 1, &fences[i], VK_TRUE, 2000000000));
            VK(vkResetFences(devices[i], 1, &fences[i]));
        }
        if (n)
            VK(import_fd[i](devices[i], &(VkImportSemaphoreFdInfoKHR){
                                            TYPE(IMPORT_SEMAPHORE_FD_INFO_KHR), .semaphore = ready[i],
                                            .flags = VK_SEMAPHORE_IMPORT_TEMPORARY_BIT,
                                            .handleType = external.handleTypes, .fd = fd}));
        VK(vkQueueSubmit(queues[i], 1,
                         &(VkSubmitInfo){TYPE(SUBMIT_INFO), .waitSemaphoreCount = n ? 1 : 0,
                                         .pWaitSemaphores = &ready[i], .pWaitDstStageMask = &stage,
                                         .signalSemaphoreCount = 1, .pSignalSemaphores = &done[i]},
                         fences[i]));
        VK(export_fd[i](devices[i],
                        &(VkSemaphoreGetFdInfoKHR){TYPE(SEMAPHORE_GET_FD_INFO_KHR), .semaphore = done[i],
                                                   .handleType = external.handleTypes},
                        &fd));
    }
    if (fd >= 0)
        close(fd);
    for (unsigned i = 0; i < 2; ++i) {
        VK(vkWaitForFences(devices[i], 1, &fences[i], VK_TRUE, 2000000000));
        vkDestroyFence(devices[i], fences[i], NULL);
        vkDestroySemaphore(devices[i], ready[i], NULL);
        vkDestroySemaphore(devices[i], done[i], NULL);
    }
    vkDestroyDevice(consumer, NULL);
    puts("32 native sync-file round trips completed across two Vulkan devices");
    return 0;
}

int main(void) {
    Display *display = XOpenDisplay(NULL);
    CHECK(display);
    int attributes[] = {GLX_RGBA, None};
    XVisualInfo *visual = glXChooseVisual(display, DefaultScreen(display), attributes);
    CHECK(visual);
    Pixmap pix = XCreatePixmap(display, RootWindow(display, visual->screen), 64, 64, visual->depth);
    GLXPixmap drawable = glXCreateGLXPixmap(display, visual, pix);
    GLXContext context = glXCreateContext(display, visual, NULL, True);
    CHECK(context && glXMakeCurrent(display, drawable, context));
    printf("GL renderer: %s\n", glGetString(GL_RENDERER));
    GLPROC(PFNGLCREATEMEMORYOBJECTSEXTPROC, glCreateMemoryObjectsEXT);
    GLPROC(PFNGLMEMORYOBJECTPARAMETERIVEXTPROC, glMemoryObjectParameterivEXT);
    GLPROC(PFNGLIMPORTMEMORYFDEXTPROC, glImportMemoryFdEXT);
    GLPROC(PFNGLTEXSTORAGEMEM2DEXTPROC, glTexStorageMem2DEXT);
    GLPROC(PFNGLGENSEMAPHORESEXTPROC, glGenSemaphoresEXT);
    GLPROC(PFNGLIMPORTSEMAPHOREFDEXTPROC, glImportSemaphoreFdEXT);
    GLPROC(PFNGLWAITSEMAPHOREEXTPROC, glWaitSemaphoreEXT);
    GLPROC(PFNGLSIGNALSEMAPHOREEXTPROC, glSignalSemaphoreEXT);

    VkApplicationInfo app = {TYPE(APPLICATION_INFO), .apiVersion = VK_API_VERSION_1_1};
    VkInstance instance;
    VK(vkCreateInstance(&(VkInstanceCreateInfo){TYPE(INSTANCE_CREATE_INFO), .pApplicationInfo = &app}, NULL,
                        &instance));
    uint32_t count = 1;
    VkPhysicalDevice physical;
    VK(vkEnumeratePhysicalDevices(instance, &count, &physical));
    CHECK(count == 1);
    vkGetPhysicalDeviceQueueFamilyProperties(physical, &count, NULL);
    VkQueueFamilyProperties *families = calloc(count, sizeof(*families));
    CHECK(families);
    vkGetPhysicalDeviceQueueFamilyProperties(physical, &count, families);
    uint32_t family = 0;
    while (family < count && !(families[family].queueFlags & VK_QUEUE_GRAPHICS_BIT))
        ++family;
    free(families);
    CHECK(family < count);
    const char *extensions[] = {"VK_KHR_external_memory_fd", "VK_KHR_external_semaphore_fd"};
    float priority = 1;
    VkDeviceQueueCreateInfo qinfo = {TYPE(DEVICE_QUEUE_CREATE_INFO), .queueFamilyIndex = family,
                                     .queueCount = 1, .pQueuePriorities = &priority};
    VkDevice device;
    VkDeviceCreateInfo device_info = {TYPE(DEVICE_CREATE_INFO), .queueCreateInfoCount = 1,
                                      .pQueueCreateInfos = &qinfo, .enabledExtensionCount = 2,
                                      .ppEnabledExtensionNames = extensions};
    VK(vkCreateDevice(physical, &device_info, NULL, &device));
    CHECK(native_roundtrip(physical, family, &device_info, device) == 0);
    VkQueue queue;
    vkGetDeviceQueue(device, family, 0, &queue);
    VkExternalMemoryImageCreateInfo external = {TYPE(EXTERNAL_MEMORY_IMAGE_CREATE_INFO),
                                                .handleTypes = memory_type};
    VkImage image;
    VK(vkCreateImage(
        device,
        &(VkImageCreateInfo){TYPE(IMAGE_CREATE_INFO), .pNext = &external, .imageType = VK_IMAGE_TYPE_2D,
                             .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = {64, 64, 1}, .mipLevels = 1,
                             .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
                             .tiling = VK_IMAGE_TILING_OPTIMAL,
                             .usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                                      VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT},
        NULL, &image));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(device, image, &req);
    CHECK(req.memoryTypeBits);
    VkMemoryDedicatedAllocateInfo dedicated = {TYPE(MEMORY_DEDICATED_ALLOCATE_INFO), .image = image};
    VkExportMemoryAllocateInfo export = {TYPE(EXPORT_MEMORY_ALLOCATE_INFO), .pNext = &dedicated,
                                         .handleTypes = memory_type};
    VkDeviceMemory memory;
    VK(vkAllocateMemory(device,
                        &(VkMemoryAllocateInfo){TYPE(MEMORY_ALLOCATE_INFO), .pNext = &export,
                                                .allocationSize = req.size,
                                                .memoryTypeIndex = __builtin_ctz(req.memoryTypeBits)},
                        NULL, &memory));
    VK(vkBindImageMemory(device, image, memory, 0));
    PFN_vkGetMemoryFdKHR get_mem = (PFN_vkGetMemoryFdKHR)vkGetDeviceProcAddr(device, "vkGetMemoryFdKHR");
    PFN_vkGetSemaphoreFdKHR get_sem =
        (PFN_vkGetSemaphoreFdKHR)vkGetDeviceProcAddr(device, "vkGetSemaphoreFdKHR");
    CHECK(get_mem && get_sem);
    int fd = -1;
    VK(get_mem(
        device,
        &(VkMemoryGetFdInfoKHR){TYPE(MEMORY_GET_FD_INFO_KHR), .memory = memory, .handleType = memory_type},
        &fd));
    GLuint object, texture, gl_sem[2];
    GLint yes = GL_TRUE;
    glCreateMemoryObjectsEXT(1, &object);
    glMemoryObjectParameterivEXT(object, GL_DEDICATED_MEMORY_OBJECT_EXT, &yes);
    glImportMemoryFdEXT(object, req.size, GL_HANDLE_TYPE_OPAQUE_FD_EXT, fd);
    CHECK(glGetError() == GL_NO_ERROR);
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexStorageMem2DEXT(GL_TEXTURE_2D, 1, GL_RGBA8, 64, 64, object, 0);
    CHECK(glGetError() == GL_NO_ERROR);

    PFNMESAGLINTEROPGLXFLUSHOBJECTSPROC flush_objects =
        (PFNMESAGLINTEROPGLXFLUSHOBJECTSPROC)glXGetProcAddressARB(
            (const GLubyte *)"glXGLInteropFlushObjectsMESA");
    CHECK(flush_objects);
    struct mesa_glinterop_export_in item = {
        .version = 2, .target = GL_TEXTURE_2D, .obj = texture, .access = MESA_GLINTEROP_ACCESS_READ_WRITE};
    int release_fd = -1;
    struct mesa_glinterop_flush_out released = {.version = 1, .fence_fd = &release_fd};
    unsigned char sample[4] = {1, 2, 3, 255};
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, sample);
    CHECK(glGetError() == GL_NO_ERROR);
    int flush_status = flush_objects(display, context, 1, &item, &released);
    printf("GLX release fence status=%d fd=%d version=%u\n", flush_status, release_fd, item.version);
    if (flush_status == MESA_GLINTEROP_SUCCESS && release_fd >= 0) {
        VkSemaphore release;
        VkFence finished;
        VK(vkCreateSemaphore(device, &(VkSemaphoreCreateInfo){TYPE(SEMAPHORE_CREATE_INFO)}, NULL, &release));
        VK(vkCreateFence(device, &(VkFenceCreateInfo){TYPE(FENCE_CREATE_INFO)}, NULL, &finished));
        PFN_vkImportSemaphoreFdKHR import =
            (PFN_vkImportSemaphoreFdKHR)vkGetDeviceProcAddr(device, "vkImportSemaphoreFdKHR");
        CHECK(import);
        VK(import(device,
                  &(VkImportSemaphoreFdInfoKHR){TYPE(IMPORT_SEMAPHORE_FD_INFO_KHR), .semaphore = release,
                                                .flags = VK_SEMAPHORE_IMPORT_TEMPORARY_BIT,
                                                .handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT,
                                                .fd = release_fd}));
        VkPipelineStageFlags stage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
        VK(vkQueueSubmit(queue, 1,
                         &(VkSubmitInfo){TYPE(SUBMIT_INFO), .waitSemaphoreCount = 1,
                                         .pWaitSemaphores = &release, .pWaitDstStageMask = &stage},
                         finished));
        VK(vkWaitForFences(device, 1, &finished, VK_TRUE, 2000000000));
        puts("Vulkan waited for the GLX texture release");
        vkDestroySemaphore(device, release, NULL);
        vkDestroyFence(device, finished, NULL);
    }
    glGenSemaphoresEXT(2, gl_sem);
    VkExternalSemaphoreProperties props = {TYPE(EXTERNAL_SEMAPHORE_PROPERTIES)};
    vkGetPhysicalDeviceExternalSemaphoreProperties(
        physical,
        &(VkPhysicalDeviceExternalSemaphoreInfo){TYPE(PHYSICAL_DEVICE_EXTERNAL_SEMAPHORE_INFO),
                                                 .handleType = semaphore_type},
        &props);
    printf("opaque semaphore features=%x compatible=%x\n", props.externalSemaphoreFeatures,
           props.compatibleHandleTypes);
    int opaque_supported = (props.externalSemaphoreFeatures & 3) == 3;
    vkGetPhysicalDeviceExternalSemaphoreProperties(
        physical,
        &(VkPhysicalDeviceExternalSemaphoreInfo){TYPE(PHYSICAL_DEVICE_EXTERNAL_SEMAPHORE_INFO),
                                                 .handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT},
        &props);
    printf("sync fd semaphore features=%x compatible=%x\n", props.externalSemaphoreFeatures,
           props.compatibleHandleTypes);
    void *glx = dlopen("libGLX_mesa.so.0", RTLD_NOW | RTLD_NOLOAD);
    Bool (*wait_native)(Display *, GLXContext, int) =
        glx ? (Bool (*)(Display *, GLXContext, int))dlsym(glx, "xdesx_glx_wait_sync_file") : NULL;
    int (*release_native)(Display *, GLXContext) =
        glx ? (int (*)(Display *, GLXContext))dlsym(glx, "xdesx_glx_release_sync_file") : NULL;
    if (!opaque_supported && (!wait_native || !release_native)) {
        puts("missing GLX native fence acquire hook");
        return 77;
    }
    VkSemaphore sem[2];
    VkExternalSemaphoreHandleTypeFlagBits handle =
        opaque_supported ? semaphore_type : VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT;
    PFN_vkImportSemaphoreFdKHR import =
        (PFN_vkImportSemaphoreFdKHR)vkGetDeviceProcAddr(device, "vkImportSemaphoreFdKHR");
    CHECK(import);
    VkExportSemaphoreCreateInfo es = {TYPE(EXPORT_SEMAPHORE_CREATE_INFO), .handleTypes = handle};
    for (unsigned i = 0; i < 2; ++i) {
        VK(vkCreateSemaphore(device, &(VkSemaphoreCreateInfo){TYPE(SEMAPHORE_CREATE_INFO), .pNext = &es},
                             NULL, &sem[i]));
        if (opaque_supported) {
            VK(get_sem(device,
                       &(VkSemaphoreGetFdInfoKHR){TYPE(SEMAPHORE_GET_FD_INFO_KHR), .semaphore = sem[i],
                                                  .handleType = handle},
                       &fd));
            glImportSemaphoreFdEXT(gl_sem[i], GL_HANDLE_TYPE_OPAQUE_FD_EXT, fd);
            CHECK(glGetError() == GL_NO_ERROR);
        }
    }
    VkCommandPool pool;
    VK(vkCreateCommandPool(
        device,
        &(VkCommandPoolCreateInfo){TYPE(COMMAND_POOL_CREATE_INFO), .queueFamilyIndex = family,
                                   .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT},
        NULL, &pool));
    VkCommandBuffer cmd;
    VK(vkAllocateCommandBuffers(device,
                                &(VkCommandBufferAllocateInfo){TYPE(COMMAND_BUFFER_ALLOCATE_INFO),
                                                               .commandPool = pool, .commandBufferCount = 1,
                                                               .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY},
                                &cmd));
    VkFence fence;
    VK(vkCreateFence(device, &(VkFenceCreateInfo){TYPE(FENCE_CREATE_INFO)}, NULL, &fence));
    unsigned char pixels[64 * 64 * 4];
    GLPROC(PFNGLGENBUFFERSPROC, glGenBuffers);
    GLPROC(PFNGLBINDBUFFERPROC, glBindBuffer);
    GLPROC(PFNGLBUFFERDATAPROC, glBufferData);
    GLPROC(PFNGLGETBUFFERSUBDATAPROC, glGetBufferSubData);
    GLuint pack;
    glGenBuffers(1, &pack);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, pack);
    glBufferData(GL_PIXEL_PACK_BUFFER, sizeof(pixels), NULL, GL_STREAM_READ);
    unsigned release_count = 0;
    for (unsigned frame = 0; frame < 32; ++frame) {
        VK(vkBeginCommandBuffer(cmd, &(VkCommandBufferBeginInfo){TYPE(COMMAND_BUFFER_BEGIN_INFO)}));
        VkImageMemoryBarrier barrier = {
            TYPE(IMAGE_MEMORY_BARRIER),
            .image = image,
            .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
            .oldLayout = frame ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_UNDEFINED,
            .newLayout = VK_IMAGE_LAYOUT_GENERAL,
            .srcQueueFamilyIndex = frame ? VK_QUEUE_FAMILY_EXTERNAL : VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = frame ? family : VK_QUEUE_FAMILY_IGNORED,
            .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT};
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                             NULL, 0, NULL, 1, &barrier);
        unsigned char red = frame * 7 + 1;
        VkClearColorValue color = {.float32 = {red / 255.f, 0, 1, 1}};
        vkCmdClearColorImage(cmd, image, VK_IMAGE_LAYOUT_GENERAL, &color, 1, &barrier.subresourceRange);
        barrier.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
        barrier.srcQueueFamilyIndex = family;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_EXTERNAL;
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = 0;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0,
                             NULL, 0, NULL, 1, &barrier);
        VK(vkEndCommandBuffer(cmd));
        VkPipelineStageFlags stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
        VK(vkQueueSubmit(queue, 1,
                         &(VkSubmitInfo){TYPE(SUBMIT_INFO), .waitSemaphoreCount = frame ? 1 : 0,
                                         .pWaitSemaphores = &sem[1], .pWaitDstStageMask = &stage,
                                         .commandBufferCount = 1, .pCommandBuffers = &cmd,
                                         .signalSemaphoreCount = 1, .pSignalSemaphores = &sem[0]},
                         fence));
        GLenum layout = GL_LAYOUT_GENERAL_EXT;
        if (opaque_supported)
            glWaitSemaphoreEXT(gl_sem[0], 0, NULL, 1, &texture, &layout);
        else {
            VK(get_sem(device,
                       &(VkSemaphoreGetFdInfoKHR){TYPE(SEMAPHORE_GET_FD_INFO_KHR), .semaphore = sem[0],
                                                  .handleType = handle},
                       &fd));
            CHECK(wait_native(display, context, fd));
            if (fd >= 0)
                close(fd);
        }
        glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        CHECK(glGetError() == GL_NO_ERROR);
        if (opaque_supported)
            glSignalSemaphoreEXT(gl_sem[1], 0, NULL, 1, &texture, &layout);
        else {
            release_fd = release_native(display, context);
            CHECK(release_fd >= 0);
            ++release_count;
            VK(import(device,
                      &(VkImportSemaphoreFdInfoKHR){TYPE(IMPORT_SEMAPHORE_FD_INFO_KHR), .semaphore = sem[1],
                                                    .flags = VK_SEMAPHORE_IMPORT_TEMPORARY_BIT,
                                                    .handleType = handle, .fd = release_fd}));
        }
        glFlush();
        glGetBufferSubData(GL_PIXEL_PACK_BUFFER, 0, sizeof(pixels), pixels);
        for (unsigned j = 0; j < sizeof(pixels); j += 4)
            if (pixels[j] != red || pixels[j + 1] != 0 || pixels[j + 2] != 255 || pixels[j + 3] != 255) {
                fprintf(stderr, "stale or invalid pixel: frame=%u offset=%u red=%u expected=%u\n", frame, j,
                        pixels[j], red);
                return 2;
            }
        CHECK(glGetError() == GL_NO_ERROR);
        VK(vkWaitForFences(device, 1, &fence, VK_TRUE, 2000000000));
        VK(vkResetFences(device, 1, &fence));
        VK(vkResetCommandBuffer(cmd, 0));
    }
    printf("32 generations verified; %u native GL release fds\n", release_count);
    return 0;
}
