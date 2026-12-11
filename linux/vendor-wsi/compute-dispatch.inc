#include "bitfield-lower.inc"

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
   std::vector<uint32_t> lowered;
   VkShaderModuleCreateInfo without_insert;
   if (data.xdesx_compute_quirk && info && lower_bitfield_insert(info->pCode, info->codeSize / 4, lowered)) {
      without_insert = *info;
      without_insert.pCode = lowered.data();
      without_insert.codeSize = lowered.size() * sizeof(uint32_t);
      info = &without_insert;
   }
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
   if (result == VK_SUCCESS && getenv("XDESK_GPU_DIAGNOSTICS"))
      fprintf(stderr, "xdesx: normalized multi-return compute module (%zu -> %zu words)\n", info->codeSize / 4, count);
   return result;
}

// With maintenance5 the module is chained to the stage instead (DXVK does that). The chain is
// the application's, so the code pointer is swapped for the call and put back.
struct stage_code_swap
{
   struct entry { VkShaderModuleCreateInfo *info; const uint32_t *code; size_t size; std::vector<uint32_t> lowered; };
   std::vector<entry> entries;
   void add(const VkPipelineShaderStageCreateInfo &stage)
   {
      for (auto *link = static_cast<const VkBaseInStructure *>(stage.pNext); link; link = link->pNext) {
         if (link->sType != VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO) continue;
         auto *info = const_cast<VkShaderModuleCreateInfo *>(reinterpret_cast<const VkShaderModuleCreateInfo *>(link));
         std::vector<uint32_t> lowered;
         if (lower_bitfield_insert(info->pCode, info->codeSize / 4, lowered))
            entries.push_back({info, info->pCode, info->codeSize, std::move(lowered)});
      }
   }
   void apply()
   {
      for (entry &e : entries) {
         e.info->pCode = e.lowered.data();
         e.info->codeSize = e.lowered.size() * sizeof(uint32_t);
      }
      if (!entries.empty() && getenv("XDESK_GPU_DIAGNOSTICS"))
         fprintf(stderr, "xdesx: rewrote OpBitFieldInsert in %zu shader stage(s)\n", entries.size());
   }
   ~stage_code_swap()
   {
      for (entry &e : entries) {
         e.info->pCode = e.code;
         e.info->codeSize = e.size;
      }
   }
};

VWL_VKAPI_CALL(VkResult)
wsi_layer_vkCreateGraphicsPipelines(VkDevice device, VkPipelineCache cache, uint32_t count,
                                    const VkGraphicsPipelineCreateInfo *infos,
                                    const VkAllocationCallbacks *allocator, VkPipeline *pipelines) VWL_API_POST
{
   auto &data = layer::device_private_data::get(device);
   auto next = reinterpret_cast<PFN_vkCreateGraphicsPipelines>(
      data.disp.get_user_enabled_entrypoint(device, "vkCreateGraphicsPipelines"));
   if (!next) return VK_ERROR_INITIALIZATION_FAILED;
   stage_code_swap swap;
   for (uint32_t i = 0; infos && i < count; i++)
      for (uint32_t s = 0; infos[i].pStages && s < infos[i].stageCount; s++) swap.add(infos[i].pStages[s]);
   swap.apply();
   return next(device, cache, count, infos, allocator, pipelines);
}

VWL_VKAPI_CALL(VkResult)
wsi_layer_vkCreateComputePipelines(VkDevice device, VkPipelineCache cache, uint32_t count,
                                   const VkComputePipelineCreateInfo *infos,
                                   const VkAllocationCallbacks *allocator, VkPipeline *pipelines) VWL_API_POST
{
   auto &data = layer::device_private_data::get(device);
   auto next = reinterpret_cast<PFN_vkCreateComputePipelines>(
      data.disp.get_user_enabled_entrypoint(device, "vkCreateComputePipelines"));
   if (!next) return VK_ERROR_INITIALIZATION_FAILED;
   stage_code_swap swap;
   for (uint32_t i = 0; infos && i < count; i++) swap.add(infos[i].stage);
   swap.apply();
   return next(device, cache, count, infos, allocator, pipelines);
}
