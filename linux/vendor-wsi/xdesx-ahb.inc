// SPDX-License-Identifier: MIT
// Included inside wsi::x11. This adapter is opt-in for the xdesx experiment.
struct buffer_descriptor
{
   uint32_t width, height, layers, format;
   uint64_t usage;
   uint32_t stride, reserved;
   uint64_t reserved_long;
};

struct android_buffers
{
   int (*allocate)(const buffer_descriptor *, AHardwareBuffer **) = nullptr;
   void (*release)(AHardwareBuffer *) = nullptr;
   void (*describe)(const AHardwareBuffer *, buffer_descriptor *) = nullptr;
   int (*send_handle)(const AHardwareBuffer *, int) = nullptr;
};

static android_buffers load_buffers()
{
   android_buffers api{};
   void *bridge = dlopen("libhybris-common.so.1", RTLD_NOW | RTLD_LOCAL);
   if (!bridge)
      return api;
   auto open_android = reinterpret_cast<void *(*)(const char *, int)>(dlsym(bridge, "hybris_dlopen"));
   auto symbol = reinterpret_cast<void *(*)(void *, const char *)>(dlsym(bridge, "hybris_dlsym"));
   if (!open_android || !symbol)
      return api;
   void *lib = open_android("/system/lib64/libnativewindow.so", RTLD_NOW);
   if (!lib)
      return api;
   api.allocate = reinterpret_cast<decltype(api.allocate)>(symbol(lib, "AHardwareBuffer_allocate"));
   api.release = reinterpret_cast<decltype(api.release)>(symbol(lib, "AHardwareBuffer_release"));
   api.describe = reinterpret_cast<decltype(api.describe)>(symbol(lib, "AHardwareBuffer_describe"));
   api.send_handle = reinterpret_cast<decltype(api.send_handle)>(symbol(lib, "AHardwareBuffer_sendHandleToUnixSocket"));
   return api;
}

class ahb_image_extension : public image_create_info_extension
{
   VkExternalMemoryImageCreateInfo memory_type{};

public:
   VkResult extend_image_create_info(VkImageCreateInfo *image) override
   {
      memory_type.sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO;
      memory_type.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID;
      memory_type.pNext = image->pNext;
      image->pNext = &memory_type;
      image->tiling = VK_IMAGE_TILING_OPTIMAL;
      return VK_SUCCESS;
   }
};

static VkResult attach_android_buffer(layer::device_private_data &dev, VkImage image, x11_image_data &data,
                                      xcb_window_t window, uint32_t width, uint32_t height, int depth,
                                      VkFormat format, VkImageUsageFlags usage, bool wait_fence)
{
   static const android_buffers api = load_buffers();
   fprintf(stderr, "xdesx-ahb: attach %ux%u depth=%d usage=%u api=%d\n", width, height, depth, usage,
           int(api.allocate && api.release && api.describe && api.send_handle));
   if (width > UINT16_MAX || height > UINT16_MAX)
      return VK_ERROR_FORMAT_NOT_SUPPORTED;
   if (!api.allocate || !api.release || !api.describe || !api.send_handle || (depth != 24 && depth != 32))
      return VK_ERROR_FORMAT_NOT_SUPPORTED;
   auto properties = reinterpret_cast<PFN_vkGetAndroidHardwareBufferPropertiesANDROID>(
      dev.disp.GetDeviceProcAddr(dev.device, "vkGetAndroidHardwareBufferPropertiesANDROID").value_or(nullptr));
   if (!properties)
      return VK_ERROR_EXTENSION_NOT_PRESENT;
   // HAL_PIXEL_FORMAT_BGRA_8888 is available on the validated Qualcomm allocator.
   constexpr uint32_t hal_rgba8 = 1, hal_bgra8 = 5;
   if (format != VK_FORMAT_R8G8B8A8_UNORM && format != VK_FORMAT_B8G8R8A8_UNORM)
      return VK_ERROR_FORMAT_NOT_SUPPORTED;
   const bool bgra = format == VK_FORMAT_B8G8R8A8_UNORM;
   buffer_descriptor desc{ width, height, 1, bgra ? hal_bgra8 : hal_rgba8, 0x100u | 0x200u, 0, 0, 0 };
   AHardwareBuffer *buffer = nullptr;
   if (api.allocate(&desc, &buffer) != 0)
      return VK_ERROR_OUT_OF_DEVICE_MEMORY;
   std::unique_ptr<AHardwareBuffer, decltype(api.release)> hold(buffer, api.release);
   api.describe(buffer, &desc);
   VkAndroidHardwareBufferFormatPropertiesANDROID imported_format{};
   imported_format.sType = VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_FORMAT_PROPERTIES_ANDROID;
   VkAndroidHardwareBufferPropertiesANDROID props{};
   props.pNext = &imported_format;
   props.sType = VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_PROPERTIES_ANDROID;
   VkResult result = properties(dev.device, buffer, &props);
   if (result != VK_SUCCESS)
      return result;
   if (imported_format.format != format || !props.memoryTypeBits)
      return VK_ERROR_FORMAT_NOT_SUPPORTED;
   // Not offered in the surface's capabilities, so that applications keep to plain render targets. Wine asks
   // for it all the same when it scales a program to another display mode with a compute shader.
   if ((usage & VK_IMAGE_USAGE_STORAGE_BIT) && !(imported_format.formatFeatures & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT))
      return VK_ERROR_FORMAT_NOT_SUPPORTED;
   VkMemoryDedicatedAllocateInfo dedicated{};
   dedicated.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO;
   dedicated.image = image;
   VkImportAndroidHardwareBufferInfoANDROID import{};
   import.sType = VK_STRUCTURE_TYPE_IMPORT_ANDROID_HARDWARE_BUFFER_INFO_ANDROID;
   import.pNext = &dedicated;
   import.buffer = buffer;
   VkMemoryAllocateInfo alloc{};
   alloc.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
   alloc.pNext = &import;
   alloc.allocationSize = props.allocationSize;
   alloc.memoryTypeIndex = __builtin_ctz(props.memoryTypeBits);
   result = dev.disp.AllocateMemory(dev.device, &alloc, nullptr, &data.ahb_memory);
   if (result != VK_SUCCESS)
      return result;
   result = dev.disp.BindImageMemory(dev.device, image, data.ahb_memory, 0);
   if (result != VK_SUCCESS)
      return result;

   int sockets[2];
   if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets))
      return VK_ERROR_INITIALIZATION_FAILED;
   int sent = api.send_handle(buffer, sockets[0]);
   close(sockets[0]);
   if (sent)
   {
      close(sockets[1]);
      return VK_ERROR_INITIALIZATION_FAILED;
   }
   auto pixmap = xcb_generate_id(data.connection);
   // XCB owns sockets[1] after the request. xdesx checks its peer UID and the AHB metadata.
   auto request = xcb_dri3_pixmap_from_buffers_checked(data.connection, pixmap, window, 1, static_cast<uint16_t>(width),
                                                       static_cast<uint16_t>(height), desc.stride * 4, 0, 0, 0, 0, 0, 0,
                                                       0, static_cast<uint8_t>(depth), 32, bgra ? 0x58443335ULL : 0x58443333ULL, &sockets[1]);
   auto *error = xcb_request_check(data.connection, request);
   if (error)
   {
      free(error);
      return VK_ERROR_SURFACE_LOST_KHR;
   }
   data.pixmap = pixmap;
   if (wait_fence)
   {
      // Present's wait fence: the X server copies this AHardwareBuffer rather than scanning it out, so it
      // can be told when the GPU has finished instead of this client waiting for it. The swapchain's
      // presentation thread waits for the render fence right after the present has gone out and triggers
      // this one (swapchain::send_present), so the frame reaches the server before the GPU is done and
      // its copy starts the moment it is. Created triggered: ResetFence refuses a fence that never fired,
      // and every present resets it before handing it over.
      data.wait_fence = xcb_generate_id(data.connection);
      xcb_discard_reply(data.connection,
                        xcb_sync_create_fence_checked(data.connection, window, data.wait_fence, 1).sequence);
   }
   fprintf(stderr, "xdesx-ahb: imported swapchain pixmap %ux%u\n", width, height);
   return VK_SUCCESS;
}
