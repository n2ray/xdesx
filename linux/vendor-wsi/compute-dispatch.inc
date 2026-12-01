// Loaded only for compute modules on a driver with a reproduced compiler error.
using compute_fix_fn = int (*)(const uint32_t *, size_t, uint32_t **, size_t *);

static compute_fix_fn load_compute_fix()
{
   Dl_info self{};
   if (!dladdr(reinterpret_cast<const void *>(&load_compute_fix), &self) || !self.dli_fname)
      return nullptr;
   const char *slash = strrchr(self.dli_fname, '/');
   if (!slash) return nullptr;
   char path[PATH_MAX];
   int size = snprintf(path, sizeof(path), "%.*s/libxdesx-compute-fix.so",
                       static_cast<int>(slash - self.dli_fname), self.dli_fname);
   if (size < 0 || static_cast<size_t>(size) >= sizeof(path)) return nullptr;
   void *handle = dlopen(path, RTLD_NOW | RTLD_LOCAL);
   return handle ? reinterpret_cast<compute_fix_fn>(dlsym(handle, "xdesx_fix_compute")) : nullptr;
}

static bool has_compute_entry(const VkShaderModuleCreateInfo &info)
{
   if (!info.pCode || info.codeSize < 4096 * sizeof(uint32_t) || info.codeSize % 4 ||
       info.codeSize > 4 * 1024 * 1024 || info.pCode[0] != 0x07230203) return false;
   size_t words = info.codeSize / sizeof(uint32_t);
   for (size_t i = 5; i < words;) {
      const uint32_t instruction = info.pCode[i], count = instruction >> 16;
      if (!count || count > words - i) return false;
      const uint32_t op = instruction & 0xffff;
      if (op == 15 && count >= 4) return info.pCode[i + 1] == 5; // OpEntryPoint GLCompute
      if (op == 54) break; // OpFunction, past the entry points
      i += count;
   }
   return false;
}

VWL_VKAPI_CALL(VkResult)
wsi_layer_vkCreateShaderModule(VkDevice device, const VkShaderModuleCreateInfo *info,
                               const VkAllocationCallbacks *allocator, VkShaderModule *module) VWL_API_POST
{
   auto &data = layer::device_private_data::get(device);
   auto next = reinterpret_cast<PFN_vkCreateShaderModule>(
      data.disp.get_user_enabled_entrypoint(device, "vkCreateShaderModule"));
   if (!next) return VK_ERROR_INITIALIZATION_FAILED;
   if (!data.xdesx_compute_quirk || !info || info->pNext || info->flags || !has_compute_entry(*info))
      return next(device, info, allocator, module);
   static const compute_fix_fn fix = load_compute_fix();
   uint32_t *code = nullptr;
   size_t count = 0;
   if (!fix || !fix(info->pCode, info->codeSize / 4, &code, &count))
      return next(device, info, allocator, module);
   VkShaderModuleCreateInfo normalized = *info;
   normalized.pCode = code;
   normalized.codeSize = count * sizeof(*code);
   VkResult result = next(device, &normalized, allocator, module);
   free(code);
   if (result == VK_SUCCESS && getenv("XDESX_GPU_DIAGNOSTICS"))
      fprintf(stderr, "xdesx: normalized multi-return compute module (%zu -> %zu words)\n", info->codeSize / 4, count);
   return result;
}
