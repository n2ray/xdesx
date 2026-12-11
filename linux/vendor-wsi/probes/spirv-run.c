/* SPDX-License-Identifier: MIT
 *
 * spirv-run — run dumped shader modules through real Vulkan pipelines on whatever ICD is loaded, and say
 * whether the device survived them.
 *
 * Round 121: with DXVK 3.0 in the game directory the Adreno driver loses the device after the title
 * screen is painted; with 2.6.2 it does not, and the two versions of the same 58 D3D shaders are in
 * ~/cbt/r120/dump/spv-2.6.2 and spv-3.0. A dumped module is not a triangle: it expects descriptor sets
 * at the sets and bindings it decorates, a push-constant block, and (for a fragment shader) varyings at
 * the locations it reads. So this probe reflects what it is handed — descriptor set layouts from the
 * module's own DescriptorSet/Binding decorations, a push-constant range from its push-constant variable,
 * vertex attributes from its Input locations — and binds the data a game would have (64 KiB buffers of
 * small finite floats, a 64x64 texture, a full sampler heap).
 *
 * Two shapes:
 *
 *   spirv-run --spv fs.spv --spv stub.vert.spv --size 2560x1600 --frames 60
 *       one module against its companion stub, in a device of its own.
 *
 *   spirv-run --batch list.txt --threads 8 --frames 60
 *       a whole set in ONE device, the way a game uses it: every pipeline is created on the driver's
 *       compiler threads in parallel (DXVK compiles on eight), then every pipeline is drawn. A loss
 *       that needs the set, not a single module, shows up here and nowhere else.
 *
 * <list> has one line per pipeline: vertex.spv|fragment.spv|label
 *
 * Prints one line per pipeline and a final PASS/FAIL/LOST; exit 0 = PASS, 3 = device lost,
 * 2 = a pipeline or draw was rejected, 1 = could not set up.
 */
#define _GNU_SOURCE
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <vulkan/vulkan.h>

#include "heap-selftest.h"

#define MAX_PAIR 128
#define MAX_BINDING 64
#define MAX_ATTR 16
#define BUFFER_SIZE (64u * 1024u)

/* A pair that needs no files: a full-screen triangle and a constant colour, so --selftest can prove on any
   host that the device, the descriptor reflection, the pipeline and the verdict all work. Written by
   probes/shader-set.py's `stubs` step, which is where these two modules come from. */
static const uint32_t kSelfTestVertex[] = {
   0x07230203u, 0x00010300u, 0x0008000bu, 0x0000002bu, 0x00000000u, 0x00020011u,
   0x00000001u, 0x0006000bu, 0x00000001u, 0x4c534c47u, 0x6474732eu, 0x3035342eu,
   0x00000000u, 0x0003000eu, 0x00000000u, 0x00000001u, 0x0007000fu, 0x00000000u,
   0x00000004u, 0x6e69616du, 0x00000000u, 0x0000000cu, 0x0000001du, 0x00030003u,
   0x00000002u, 0x000001c2u, 0x00040005u, 0x00000004u, 0x6e69616du, 0x00000000u,
   0x00030005u, 0x00000009u, 0x00000070u, 0x00060005u, 0x0000000cu, 0x565f6c67u,
   0x65747265u, 0x646e4978u, 0x00007865u, 0x00060005u, 0x0000001bu, 0x505f6c67u,
   0x65567265u, 0x78657472u, 0x00000000u, 0x00060006u, 0x0000001bu, 0x00000000u,
   0x505f6c67u, 0x7469736fu, 0x006e6f69u, 0x00070006u, 0x0000001bu, 0x00000001u,
   0x505f6c67u, 0x746e696fu, 0x657a6953u, 0x00000000u, 0x00070006u, 0x0000001bu,
   0x00000002u, 0x435f6c67u, 0x4470696cu, 0x61747369u, 0x0065636eu, 0x00070006u,
   0x0000001bu, 0x00000003u, 0x435f6c67u, 0x446c6c75u, 0x61747369u, 0x0065636eu,
   0x00030005u, 0x0000001du, 0x00000000u, 0x00040047u, 0x0000000cu, 0x0000000bu,
   0x0000002au, 0x00030047u, 0x0000001bu, 0x00000002u, 0x00050048u, 0x0000001bu,
   0x00000000u, 0x0000000bu, 0x00000000u, 0x00050048u, 0x0000001bu, 0x00000001u,
   0x0000000bu, 0x00000001u, 0x00050048u, 0x0000001bu, 0x00000002u, 0x0000000bu,
   0x00000003u, 0x00050048u, 0x0000001bu, 0x00000003u, 0x0000000bu, 0x00000004u,
   0x00020013u, 0x00000002u, 0x00030021u, 0x00000003u, 0x00000002u, 0x00030016u,
   0x00000006u, 0x00000020u, 0x00040017u, 0x00000007u, 0x00000006u, 0x00000002u,
   0x00040020u, 0x00000008u, 0x00000007u, 0x00000007u, 0x00040015u, 0x0000000au,
   0x00000020u, 0x00000001u, 0x00040020u, 0x0000000bu, 0x00000001u, 0x0000000au,
   0x0004003bu, 0x0000000bu, 0x0000000cu, 0x00000001u, 0x0004002bu, 0x0000000au,
   0x0000000eu, 0x00000001u, 0x0004002bu, 0x0000000au, 0x00000010u, 0x00000002u,
   0x00040017u, 0x00000017u, 0x00000006u, 0x00000004u, 0x00040015u, 0x00000018u,
   0x00000020u, 0x00000000u, 0x0004002bu, 0x00000018u, 0x00000019u, 0x00000001u,
   0x0004001cu, 0x0000001au, 0x00000006u, 0x00000019u, 0x0006001eu, 0x0000001bu,
   0x00000017u, 0x00000006u, 0x0000001au, 0x0000001au, 0x00040020u, 0x0000001cu,
   0x00000003u, 0x0000001bu, 0x0004003bu, 0x0000001cu, 0x0000001du, 0x00000003u,
   0x0004002bu, 0x0000000au, 0x0000001eu, 0x00000000u, 0x0004002bu, 0x00000006u,
   0x00000020u, 0x40000000u, 0x0004002bu, 0x00000006u, 0x00000022u, 0x3f800000u,
   0x0004002bu, 0x00000006u, 0x00000025u, 0x3f000000u, 0x00040020u, 0x00000029u,
   0x00000003u, 0x00000017u, 0x00050036u, 0x00000002u, 0x00000004u, 0x00000000u,
   0x00000003u, 0x000200f8u, 0x00000005u, 0x0004003bu, 0x00000008u, 0x00000009u,
   0x00000007u, 0x0004003du, 0x0000000au, 0x0000000du, 0x0000000cu, 0x000500c4u,
   0x0000000au, 0x0000000fu, 0x0000000du, 0x0000000eu, 0x000500c7u, 0x0000000au,
   0x00000011u, 0x0000000fu, 0x00000010u, 0x0004006fu, 0x00000006u, 0x00000012u,
   0x00000011u, 0x0004003du, 0x0000000au, 0x00000013u, 0x0000000cu, 0x000500c7u,
   0x0000000au, 0x00000014u, 0x00000013u, 0x00000010u, 0x0004006fu, 0x00000006u,
   0x00000015u, 0x00000014u, 0x00050050u, 0x00000007u, 0x00000016u, 0x00000012u,
   0x00000015u, 0x0003003eu, 0x00000009u, 0x00000016u, 0x0004003du, 0x00000007u,
   0x0000001fu, 0x00000009u, 0x0005008eu, 0x00000007u, 0x00000021u, 0x0000001fu,
   0x00000020u, 0x00050050u, 0x00000007u, 0x00000023u, 0x00000022u, 0x00000022u,
   0x00050083u, 0x00000007u, 0x00000024u, 0x00000021u, 0x00000023u, 0x00050051u,
   0x00000006u, 0x00000026u, 0x00000024u, 0x00000000u, 0x00050051u, 0x00000006u,
   0x00000027u, 0x00000024u, 0x00000001u, 0x00070050u, 0x00000017u, 0x00000028u,
   0x00000026u, 0x00000027u, 0x00000025u, 0x00000022u, 0x00050041u, 0x00000029u,
   0x0000002au, 0x0000001du, 0x0000001eu, 0x0003003eu, 0x0000002au, 0x00000028u,
   0x000100fdu, 0x00010038u,
};
static const uint32_t kSelfTestFragment[] = {
   0x07230203u, 0x00010300u, 0x0008000bu, 0x0000000fu, 0x00000000u, 0x00020011u,
   0x00000001u, 0x0006000bu, 0x00000001u, 0x4c534c47u, 0x6474732eu, 0x3035342eu,
   0x00000000u, 0x0003000eu, 0x00000000u, 0x00000001u, 0x0006000fu, 0x00000004u,
   0x00000004u, 0x6e69616du, 0x00000000u, 0x00000009u, 0x00030010u, 0x00000004u,
   0x00000007u, 0x00030003u, 0x00000002u, 0x000001c2u, 0x00040005u, 0x00000004u,
   0x6e69616du, 0x00000000u, 0x00040005u, 0x00000009u, 0x6f6c6f63u, 0x00000072u,
   0x00040047u, 0x00000009u, 0x0000001eu, 0x00000000u, 0x00020013u, 0x00000002u,
   0x00030021u, 0x00000003u, 0x00000002u, 0x00030016u, 0x00000006u, 0x00000020u,
   0x00040017u, 0x00000007u, 0x00000006u, 0x00000004u, 0x00040020u, 0x00000008u,
   0x00000003u, 0x00000007u, 0x0004003bu, 0x00000008u, 0x00000009u, 0x00000003u,
   0x0004002bu, 0x00000006u, 0x0000000au, 0x3e800000u, 0x0004002bu, 0x00000006u,
   0x0000000bu, 0x3f000000u, 0x0004002bu, 0x00000006u, 0x0000000cu, 0x3f400000u,
   0x0004002bu, 0x00000006u, 0x0000000du, 0x3f800000u, 0x0007002cu, 0x00000007u,
   0x0000000eu, 0x0000000au, 0x0000000bu, 0x0000000cu, 0x0000000du, 0x00050036u,
   0x00000002u, 0x00000004u, 0x00000000u, 0x00000003u, 0x000200f8u, 0x00000005u,
   0x0003003eu, 0x00000009u, 0x0000000eu, 0x000100fdu, 0x00010038u,
};
/* SPIR-V opcodes and decoration numbers this probe understands */
enum {
   kOpTypeInt = 21, kOpTypeFloat = 22, kOpTypeVector = 23, kOpTypeImage = 25, kOpTypeSampler = 26,
   kOpTypeArray = 28, kOpTypeRuntimeArray = 29, kOpTypeStruct = 30, kOpTypePointer = 32, kOpConstant = 43,
   kOpFunction = 54, kOpVariable = 59, kOpDecorate = 71, kOpMemberDecorate = 72
};
enum { kDecoLocation = 30, kDecoBinding = 33, kDecoDescriptorSet = 34 };
enum { kStorageUniformConstant = 0, kStorageInput = 1, kStorageUniform = 2, kStoragePushConstant = 9,
       kStorageStorageBuffer = 12 };

typedef struct {
   uint32_t set, binding, count;
   VkDescriptorType type;
} binding_t;

typedef struct {
   uint32_t location, components;
} attribute_t;

typedef struct {
   const char *path;
   uint32_t *code;
   size_t words;
   VkShaderStageFlagBits stage;
   binding_t bindings[MAX_BINDING];
   int binding_count;
   attribute_t attributes[MAX_ATTR];
   int attribute_count;
   uint32_t push_size;
} module_t;

typedef struct {
   const char *label;
   module_t vert, frag;
   VkShaderModule vertex_module, fragment_module;
   VkPipelineLayout layout;
   VkDescriptorPool pool;
   VkDescriptorSet sets[8];
   VkDescriptorSetLayout own_layout[8];
   VkDescriptorSetLayoutBinding all[MAX_BINDING];
   uint32_t all_set[MAX_BINDING];
   int all_count;
   int image_set;             /* set whose image descriptors the pool churn rewrites per draw */
   uint32_t set_count;
   VkBuffer buffers[MAX_BINDING], vertex_buffers[MAX_ATTR];
   VkDeviceMemory buffer_memory[MAX_BINDING], vertex_memory[MAX_ATTR];
   VkVertexInputBindingDescription vertex_bind[MAX_ATTR];
   VkVertexInputAttributeDescription vertex_attr[MAX_ATTR];
   uint32_t vertex_count;
   uint32_t push_size;
   int sampler_set, sampler_binding, sampler_count;  /* the runtime sampler array, -1 if none */
   VkPipeline pipeline;
   VkResult compiled;
   volatile int done;
} pair_t;

/* ---- SPIR-V reading ----------------------------------------------------------------------------- */

static uint32_t *read_module(const char *path, size_t *words)
{
   FILE *f = fopen(path, "rb");
   if (!f) return NULL;
   if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
   long size = ftell(f);
   if (size <= 20 || size % 4) { fclose(f); return NULL; }
   rewind(f);
   uint32_t *code = malloc((size_t)size);
   if (!code) { fclose(f); return NULL; }
   size_t got = fread(code, 1, (size_t)size, f);
   fclose(f);
   if (got != (size_t)size || code[0] != 0x07230203) { free(code); return NULL; }
   *words = (size_t)size / 4;
   return code;
}

/* Ids are small in these modules: one table per question, indexed by id, keeps the reader to one pass. */
#define MAX_ID 8192
static uint32_t g_heap = 64;                /* descriptors a runtime sampler array is laid out with */
typedef struct { uint32_t kind, a, b; } type_t;
static type_t g_type[MAX_ID];
static uint32_t g_set[MAX_ID], g_binding[MAX_ID], g_location[MAX_ID];
static uint32_t g_pointee[MAX_ID], g_constant[MAX_ID];

static void reflect(module_t *m)
{
   memset(g_type, 0, sizeof(g_type));
   memset(g_set, 0xff, sizeof(g_set));
   memset(g_binding, 0xff, sizeof(g_binding));
   memset(g_location, 0xff, sizeof(g_location));
   memset(g_pointee, 0, sizeof(g_pointee));
   memset(g_constant, 0, sizeof(g_constant));

   const uint32_t *code = m->code;
   uint32_t var_id[256], var_pointer[256], var_storage[256];
   uint32_t var_points = 0;

   for (size_t i = 5; i < m->words;) {
      const uint32_t head = code[i], count = head >> 16, op = head & 0xffff;
      const uint32_t *w = code + i;
      if (!count || count > m->words - i) return;
      if (op == kOpFunction) break;             /* every type, decoration and variable comes before */
      switch (op) {
      case 15:                                  /* OpEntryPoint: execution model, then the name */
         if (count >= 4) m->stage = w[1] == 0 ? VK_SHADER_STAGE_VERTEX_BIT
                                             : w[1] == 4 ? VK_SHADER_STAGE_FRAGMENT_BIT
                                                         : (VkShaderStageFlagBits)0;
         break;
      case kOpTypeInt:
      case kOpTypeFloat:
         if (w[1] < MAX_ID) { g_type[w[1]].kind = op; g_type[w[1]].a = w[2]; }
         break;
      case kOpTypeVector:
         if (w[1] < MAX_ID) { g_type[w[1]].kind = op; g_type[w[1]].a = w[2]; g_type[w[1]].b = w[3]; }
         break;
      case kOpTypeImage:
      case kOpTypeSampler:
      case kOpTypeStruct:
         if (w[1] < MAX_ID) g_type[w[1]].kind = op;
         break;
      case kOpTypeArray:
      case kOpTypeRuntimeArray:
         if (w[1] < MAX_ID) { g_type[w[1]].kind = op; g_type[w[1]].a = w[2]; }
         break;
      case kOpTypePointer:
         if (w[1] < MAX_ID) { g_type[w[1]].kind = op; g_pointee[w[1]] = w[3]; }
         break;
      case kOpConstant:
         if (count >= 4 && w[2] < MAX_ID) g_constant[w[2]] = w[3];
         break;
      case kOpDecorate:
         if (count >= 4 && w[1] < MAX_ID) {
            if (w[2] == kDecoDescriptorSet) g_set[w[1]] = w[3];
            if (w[2] == kDecoBinding) g_binding[w[1]] = w[3];
            if (w[2] == kDecoLocation) g_location[w[1]] = w[3];
         }
         break;
      case kOpVariable:
         if (var_points < 256) {
            var_id[var_points] = w[2];
            var_pointer[var_points] = w[1];
            var_storage[var_points] = w[3];
            var_points++;
         }
         break;
      default:
         break;
      }
      i += count;
   }

   for (uint32_t v = 0; v < var_points; v++) {
      const uint32_t id = var_id[v], pointer = var_pointer[v], storage = var_storage[v];
      if (!pointer || pointer >= MAX_ID) continue;
      const uint32_t pointee = g_pointee[pointer];
      if (!pointee || pointee >= MAX_ID) continue;
      const uint32_t kind = g_type[pointee].kind;
      const uint32_t set = g_set[id] == 0xffffffffu ? 0 : g_set[id];
      const uint32_t binding = g_binding[id] == 0xffffffffu ? 0 : g_binding[id];

      if (storage == kStoragePushConstant) {
         m->push_size = 128;
      } else if (storage == kStorageUniformConstant) {
         uint32_t inner = pointee, count = 1;
         if (kind == kOpTypeRuntimeArray || kind == kOpTypeArray) {
            inner = g_type[pointee].a;
            count = kind == kOpTypeRuntimeArray ? g_heap : g_constant[g_type[pointee].b];
            if (!count) count = 1;
         }
         if (m->binding_count >= MAX_BINDING) continue;
         binding_t *b = &m->bindings[m->binding_count++];
         b->set = set;
         b->binding = binding;
         b->count = count;
         b->type = g_type[inner].kind == kOpTypeSampler ? VK_DESCRIPTOR_TYPE_SAMPLER
                                                        : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
      } else if (storage == kStorageUniform || storage == kStorageStorageBuffer) {
         if (kind != kOpTypeStruct || m->binding_count >= MAX_BINDING) continue;
         binding_t *b = &m->bindings[m->binding_count++];
         b->set = set;
         b->binding = binding;
         b->count = 1;
         b->type = storage == kStorageUniform ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER
                                              : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
      } else if (storage == kStorageInput && m->stage == VK_SHADER_STAGE_VERTEX_BIT &&
                 g_location[id] != 0xffffffffu) {
         if (m->attribute_count >= MAX_ATTR) continue;
         attribute_t *a = &m->attributes[m->attribute_count++];
         a->location = g_location[id];
         a->components = kind == kOpTypeVector ? g_type[pointee].b : 1;
         if (a->components < 1 || a->components > 4) a->components = 4;
      }
   }

   /* A module that declares a separate sampler (or a sampler array) samples images through
      OpSampledImage; such an image variable wants a SAMPLED_IMAGE descriptor, not a combined one. */
   int separate_samplers = 0;
   for (int i = 0; i < m->binding_count; i++)
      if (m->bindings[i].type == VK_DESCRIPTOR_TYPE_SAMPLER) separate_samplers = 1;
   if (separate_samplers)
      for (int i = 0; i < m->binding_count; i++)
         if (m->bindings[i].type == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER)
            m->bindings[i].type = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
}

/* ---- Vulkan ------------------------------------------------------------------------------------- */

static VkInstance g_instance;
static VkDevice g_device;
static VkPhysicalDeviceMemoryProperties g_memory;
static VkExtent2D g_size;
static uint32_t g_seed = 1, g_index = 1, g_bound = 0;
static VkImage g_texture, g_target;
static VkImageView g_texture_view, g_target_view;
static VkSampler g_sampler;
static VkCommandPool g_command_pool;
static VkFence g_fence;
/* With --batch --churn every pipeline shares one sampler heap set, which is what DXVK 3.x does: the
   heap is created once per device (dxvk_sampler.cpp) and every pipeline layout takes that same set at
   index 0, so a slot written for one pipeline is read by all of them. */
static int g_share_heap;
static VkDescriptorSetLayout g_heap_layout;
static VkDescriptorPool g_heap_pool;
static VkDescriptorSet g_heap_set;

static uint32_t memory_type(uint32_t mask, VkMemoryPropertyFlags want)
{
   for (uint32_t i = 0; i < g_memory.memoryTypeCount; i++)
      if ((mask & (1u << i)) && (g_memory.memoryTypes[i].propertyFlags & want) == want) return i;
   return UINT32_MAX;
}

static VkResult buffer_create(VkDeviceSize size, VkBufferUsageFlags usage, uint32_t seed, VkBuffer *buffer,
                              VkDeviceMemory *memory)
{
   VkBufferCreateInfo info = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size, .usage = usage,
                               .sharingMode = VK_SHARING_MODE_EXCLUSIVE };
   VkResult r = vkCreateBuffer(g_device, &info, NULL, buffer);
   if (r != VK_SUCCESS) return r;
   VkMemoryRequirements req;
   vkGetBufferMemoryRequirements(g_device, *buffer, &req);
   VkMemoryAllocateInfo alloc = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = req.size,
                                  .memoryTypeIndex = memory_type(req.memoryTypeBits,
                                                                 VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                                                 VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) };
   r = vkAllocateMemory(g_device, &alloc, NULL, memory);
   if (r != VK_SUCCESS) return r;
   r = vkBindBufferMemory(g_device, *buffer, *memory, 0);
   if (r != VK_SUCCESS) return r;
   void *map = NULL;
   r = vkMapMemory(g_device, *memory, 0, VK_WHOLE_SIZE, 0, &map);
   if (r != VK_SUCCESS) return r;
   /* Small finite non-zero words: a matrix stays usable, a texture coordinate stays in range, a packed
      descriptor index stays inside the heap, and nothing is a NaN the compiler could fold away. */
   uint32_t *words = map, state = 0x9e3779b9u ^ seed;
   for (VkDeviceSize i = 0; i < size / 4; i++) {
      state = state * 1664525u + 1013904223u;
      words[i] = 0x3d000000u | (state & 0x00ffffffu);
   }
   vkUnmapMemory(g_device, *memory);
   return VK_SUCCESS;
}

static VkResult image_create(VkImage *image, VkImageView *view, VkExtent2D extent, VkImageUsageFlags usage)
{
   VkImageCreateInfo info = { .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
                              .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = { extent.width, extent.height, 1 },
                              .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
                              .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = usage,
                              .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED };
   VkResult r = vkCreateImage(g_device, &info, NULL, image);
   if (r != VK_SUCCESS) return r;
   VkMemoryRequirements req;
   vkGetImageMemoryRequirements(g_device, *image, &req);
   VkDeviceMemory memory;
   VkMemoryAllocateInfo alloc = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = req.size,
                                  .memoryTypeIndex = memory_type(req.memoryTypeBits, 0) };
   r = vkAllocateMemory(g_device, &alloc, NULL, &memory);
   if (r == VK_SUCCESS) r = vkBindImageMemory(g_device, *image, memory, 0);
   if (r != VK_SUCCESS) return r;
   VkImageViewCreateInfo view_info = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = *image,
                                       .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_R8G8B8A8_UNORM,
                                       .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
   return vkCreateImageView(g_device, &view_info, NULL, view);
}

static VkBool32 VKAPI_CALL debug_message(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
                                         VkDebugUtilsMessageTypeFlagsEXT types,
                                         const VkDebugUtilsMessengerCallbackDataEXT *data, void *user)
{
   (void)severity; (void)types; (void)user;
   fprintf(stderr, "driver: %s%s\n", data->pMessageIdName ? data->pMessageIdName : "", data->pMessage);
   return VK_FALSE;
}

static uint32_t has_extension(const VkExtensionProperties *list, uint32_t count, const char *name)
{
   for (uint32_t i = 0; i < count; i++)
      if (!strcmp(list[i].extensionName, name)) return 1;
   return 0;
}

/* The one sampler heap a DXVK 3.x device has: a single update-after-bind set of 2048 sampler entries
   (dxvk_sampler.cpp: UPDATE_AFTER_BIND | UPDATE_UNUSED_WHILE_PENDING | PARTIALLY_BOUND, from an
   update-after-bind pool). Every pipeline layout in the device references this same set at index 0. */
static VkResult heap_create(void)
{
   VkDescriptorSetLayoutBinding binding = { .binding = 0, .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER,
                                            .descriptorCount = g_heap,
                                            .stageFlags = VK_SHADER_STAGE_VERTEX_BIT |
                                                          VK_SHADER_STAGE_FRAGMENT_BIT };
   VkDescriptorBindingFlags flags = VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT |
                                    VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT |
                                    VK_DESCRIPTOR_BINDING_UPDATE_UNUSED_WHILE_PENDING_BIT;
   VkDescriptorSetLayoutBindingFlagsCreateInfo flag_info = {
      .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO,
      .bindingCount = 1, .pBindingFlags = &flags };
   VkDescriptorSetLayoutCreateInfo layout_info = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
      .pNext = &flag_info, .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT,
      .bindingCount = 1, .pBindings = &binding };
   VkResult r = vkCreateDescriptorSetLayout(g_device, &layout_info, NULL, &g_heap_layout);
   if (r != VK_SUCCESS) return r;

   VkDescriptorPoolSize size = { VK_DESCRIPTOR_TYPE_SAMPLER, g_heap };
   VkDescriptorPoolCreateInfo pool_info = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
      .flags = VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT, .maxSets = 1,
      .poolSizeCount = 1, .pPoolSizes = &size };
   if ((r = vkCreateDescriptorPool(g_device, &pool_info, NULL, &g_heap_pool)) != VK_SUCCESS) return r;

   VkDescriptorSetAllocateInfo set_info = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
      .descriptorPool = g_heap_pool, .descriptorSetCount = 1, .pSetLayouts = &g_heap_layout };
   return vkAllocateDescriptorSets(g_device, &set_info, &g_heap_set);
}

/* ---- one pipeline's worth of state -------------------------------------------------------------- */

/* Writes one descriptor set the way a game's per-draw sets are written: the pair's own buffers, the
   probe's 64x64 texture and the module's sampler heap entries (--bound leaves the rest unwritten). */
static void pair_write_set(pair_t *p, uint32_t s, VkDescriptorSet dst)
{
   static VkDescriptorImageInfo image_writes[4096];
   VkDescriptorBufferInfo buffer_writes[MAX_BINDING];
   VkWriteDescriptorSet writes[MAX_BINDING];
   int n = 0, image_at = 0, buffer_at = 0;
   for (int i = 0; i < p->all_count; i++) {
      const VkDescriptorType type = p->all[i].descriptorType;
      const int is_buffer = type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER ||
                            type == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
      const int buffer = is_buffer ? buffer_at++ : 0;
      if (p->all_set[i] != s) continue;
      VkWriteDescriptorSet w = { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = dst,
                                 .dstBinding = p->all[i].binding, .descriptorCount = p->all[i].descriptorCount };
      if (is_buffer) {
         buffer_writes[buffer] = (VkDescriptorBufferInfo){ p->buffers[buffer], 0, VK_WHOLE_SIZE };
         w.descriptorCount = 1;
         w.pBufferInfo = &buffer_writes[buffer];
      } else {
         const int first = image_at;
         /* --bound N leaves the rest of an array unwritten, which the layout allows: a game's sampler
            heap is bound once and only some of its entries point at a real sampler. */
         uint32_t written = p->all[i].descriptorCount;
         if (g_bound && written > g_bound) written = g_bound;
         for (uint32_t k = 0; k < written; k++, image_at++) {
            image_writes[image_at].sampler = g_sampler;
            image_writes[image_at].imageView =
               type == VK_DESCRIPTOR_TYPE_SAMPLER ? VK_NULL_HANDLE : g_texture_view;
            image_writes[image_at].imageLayout =
               type == VK_DESCRIPTOR_TYPE_SAMPLER ? VK_IMAGE_LAYOUT_UNDEFINED
                                                  : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
         }
         w.pImageInfo = &image_writes[first];
         w.descriptorCount = written;
      }
      writes[n++] = w;
   }
   if (n) vkUpdateDescriptorSets(g_device, (uint32_t)n, writes, 0, NULL);
}

static VkResult pair_setup(pair_t *p)
{
   VkDescriptorSetLayoutBinding *const all = p->all;
   uint32_t *const all_set = p->all_set;
   uint32_t set_count = 0;
   int all_count = 0;

   p->sampler_set = -1;
   p->sampler_binding = -1;
   p->sampler_count = 0;
   p->image_set = -1;

   for (int side = 0; side < 2; side++) {
      const module_t *m = side ? &p->frag : &p->vert;
      for (int i = 0; i < m->binding_count; i++) {
         const binding_t *b = &m->bindings[i];
         int merged = 0;
         /* With --batch --churn the heap is the device's one shared set, not this pair's. */
         if (g_share_heap && b->set == 0 && b->type == VK_DESCRIPTOR_TYPE_SAMPLER) continue;
         for (int k = 0; k < all_count; k++)
            if (all_set[k] == b->set && all[k].binding == b->binding && all[k].descriptorType == b->type) {
               if (all[k].descriptorCount < b->count) all[k].descriptorCount = b->count;
               all[k].stageFlags |= m->stage;
               merged = 1;
            }
         if (merged || all_count >= MAX_BINDING) continue;
         all[all_count] = (VkDescriptorSetLayoutBinding){ .binding = b->binding, .descriptorType = b->type,
                                                          .descriptorCount = b->count,
                                                          .stageFlags = m->stage };
         all_set[all_count++] = b->set;
         if ((b->type == VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE ||
              b->type == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER) && p->image_set < 0)
            p->image_set = (int)b->set;
         if (b->set + 1 > set_count) set_count = b->set + 1;
      }
   }
   p->all_count = all_count;

   /* A module may start at set 1: the layout chain runs from 0 and unused sets get an empty layout. */
   VkDescriptorSetLayout set_layout[8];
   if (g_share_heap) set_layout[0] = g_heap_layout;
   for (uint32_t s = g_share_heap ? 1u : 0u; s < set_count; s++) {
      VkDescriptorSetLayoutBinding mine[MAX_BINDING];
      VkDescriptorBindingFlags flags[MAX_BINDING] = {0};
      int n = 0;
      for (int i = 0; i < all_count; i++)
         if (all_set[i] == s) {
            mine[n] = all[i];
            flags[n] = VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT;
            /* DXVK 3.x's sampler heap is one update-after-bind descriptor set that the CPU rewrites
               while frames that index it are still running (src/dxvk/dxvk_sampler.cpp, legacy path):
               UPDATE_AFTER_BIND so the write needs no submission to have finished, and
               UPDATE_UNUSED_WHILE_PENDING because only entries no pending frame reads are recycled. */
            if (all[i].descriptorType == VK_DESCRIPTOR_TYPE_SAMPLER) {
               flags[n] |= VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT |
                           VK_DESCRIPTOR_BINDING_UPDATE_UNUSED_WHILE_PENDING_BIT;
               p->sampler_set = (int)s;
               p->sampler_binding = (int)all[i].binding;
               p->sampler_count = (int)all[i].descriptorCount;
            }
            n++;
         }
      VkDescriptorSetLayoutBindingFlagsCreateInfo flag_info = {
         .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO,
         .bindingCount = (uint32_t)n, .pBindingFlags = flags };
      VkDescriptorSetLayoutCreateInfo info = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                               .pNext = &flag_info, .bindingCount = (uint32_t)n,
                                               .pBindings = mine };
      VkResult r = vkCreateDescriptorSetLayout(g_device, &info, NULL, &set_layout[s]);
      if (r != VK_SUCCESS) return r;
   }
   p->set_count = set_count;
   for (uint32_t s = 0; s < set_count; s++) p->own_layout[s] = set_layout[s];

   p->push_size = p->vert.push_size > p->frag.push_size ? p->vert.push_size : p->frag.push_size;
   VkPushConstantRange push = { .offset = 0, .size = p->push_size };
   if (p->vert.push_size) push.stageFlags |= VK_SHADER_STAGE_VERTEX_BIT;
   if (p->frag.push_size) push.stageFlags |= VK_SHADER_STAGE_FRAGMENT_BIT;
   VkPipelineLayoutCreateInfo layout_info = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                              .setLayoutCount = set_count, .pSetLayouts = set_layout };
   if (p->push_size) { layout_info.pushConstantRangeCount = 1; layout_info.pPushConstantRanges = &push; }
   VkResult r = vkCreatePipelineLayout(g_device, &layout_info, NULL, &p->layout);
   if (r != VK_SUCCESS) return r;

   VkDescriptorPoolSize pool_sizes[4];
   int pool_count = 0;
   for (int i = 0; i < all_count; i++) {
      int found = -1;
      for (int k = 0; k < pool_count; k++) if (pool_sizes[k].type == all[i].descriptorType) found = k;
      if (found < 0) { pool_sizes[pool_count] = (VkDescriptorPoolSize){ all[i].descriptorType, 0 }; found = pool_count++; }
      pool_sizes[found].descriptorCount += all[i].descriptorCount;
   }
   VkDescriptorPoolCreateInfo pool_info = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
                                            .flags = p->sampler_set >= 0
                                                ? VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT : 0u,
                                            .maxSets = set_count ? set_count : 1,
                                            .poolSizeCount = (uint32_t)pool_count, .pPoolSizes = pool_sizes };
   r = vkCreateDescriptorPool(g_device, &pool_info, NULL, &p->pool);
   if (r != VK_SUCCESS) return r;
   VkDescriptorSet own[8];
   VkDescriptorSetAllocateInfo set_alloc = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
                                             .descriptorPool = p->pool,
                                             .descriptorSetCount = set_count - (g_share_heap ? 1u : 0u),
                                             .pSetLayouts = set_layout + (g_share_heap ? 1 : 0) };
   if (set_count > (g_share_heap ? 1u : 0u)) {
      r = vkAllocateDescriptorSets(g_device, &set_alloc, own);
      if (r != VK_SUCCESS) return r;
   }
   /* The heap set is the device's; the pair's own sets follow it in the layout chain. */
   if (g_share_heap) p->sets[0] = g_heap_set;
   for (uint32_t s = g_share_heap ? 1u : 0u; s < set_count; s++) p->sets[s] = own[s - (g_share_heap ? 1u : 0u)];
   if (g_share_heap) {
      p->sampler_set = 0;
      p->sampler_binding = 0;
      p->sampler_count = (int)g_heap;
   }

   /* the data: buffers of finite floats, one texture and one sampler for every image/sampler binding */
   int buffer_count = 0;
   for (int i = 0; i < all_count; i++) {
      const VkDescriptorType t = all[i].descriptorType;
      if (t != VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER && t != VK_DESCRIPTOR_TYPE_STORAGE_BUFFER) continue;
      r = buffer_create(BUFFER_SIZE, t == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER ? VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT
                                                                           : VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                        g_seed, &p->buffers[buffer_count], &p->buffer_memory[buffer_count]);
      if (r != VK_SUCCESS) return r;
      buffer_count++;
   }
   for (uint32_t s = g_share_heap ? 1u : 0u; s < set_count; s++) pair_write_set(p, s, p->sets[s]);

   /* vertex input: one binding per attribute location, the exact format the module declares */
   static const VkFormat formats[5] = { VK_FORMAT_UNDEFINED, VK_FORMAT_R32_SFLOAT, VK_FORMAT_R32G32_SFLOAT,
                                        VK_FORMAT_R32G32B32_SFLOAT, VK_FORMAT_R32G32B32A32_SFLOAT };
   VkVertexInputBindingDescription vertex_bind[MAX_ATTR];
   VkVertexInputAttributeDescription vertex_attr[MAX_ATTR];
   int vertex_count = 0;
   for (int i = 0; i < p->vert.attribute_count; i++) {
      const uint32_t comps = p->vert.attributes[i].components;
      r = buffer_create(4096, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, g_seed, &p->vertex_buffers[vertex_count],
                        &p->vertex_memory[vertex_count]);
      if (r != VK_SUCCESS) return r;
      vertex_bind[vertex_count] = (VkVertexInputBindingDescription){ (uint32_t)i, comps * 4,
                                                                     VK_VERTEX_INPUT_RATE_VERTEX };
      vertex_attr[vertex_count] = (VkVertexInputAttributeDescription){ p->vert.attributes[i].location,
                                                                       (uint32_t)i, formats[comps], 0 };
      vertex_count++;
   }

   VkShaderModuleCreateInfo module_info = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
   module_info.codeSize = p->vert.words * 4;
   module_info.pCode = p->vert.code;
   r = vkCreateShaderModule(g_device, &module_info, NULL, &p->vertex_module);
   if (r != VK_SUCCESS) return r;
   module_info.codeSize = p->frag.words * 4;
   module_info.pCode = p->frag.code;
   r = vkCreateShaderModule(g_device, &module_info, NULL, &p->fragment_module);
   if (r != VK_SUCCESS) return r;

   p->vertex_count = vertex_count;
   memcpy(p->vertex_bind, vertex_bind, sizeof(VkVertexInputBindingDescription) * vertex_count);
   memcpy(p->vertex_attr, vertex_attr, sizeof(VkVertexInputAttributeDescription) * vertex_count);
   return VK_SUCCESS;
}

static VkResult pair_compile(pair_t *p)
{
   VkPipelineShaderStageCreateInfo stages[2] = {
      { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT,
        .module = p->vertex_module, .pName = "main" },
      { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
        .module = p->fragment_module, .pName = "main" } };
   VkPipelineVertexInputStateCreateInfo vertex_input = {
      .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
      .vertexBindingDescriptionCount = p->vertex_count, .pVertexBindingDescriptions = p->vertex_bind,
      .vertexAttributeDescriptionCount = p->vertex_count, .pVertexAttributeDescriptions = p->vertex_attr };
   VkPipelineInputAssemblyStateCreateInfo assembly = {
      .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
      .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST };
   VkPipelineViewportStateCreateInfo viewport_state = {
      .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1, .scissorCount = 1 };
   VkPipelineRasterizationStateCreateInfo raster = {
      .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .polygonMode = VK_POLYGON_MODE_FILL,
      .cullMode = VK_CULL_MODE_NONE, .lineWidth = 1.0f };
   VkPipelineMultisampleStateCreateInfo multisample = {
      .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
      .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT };
   VkPipelineColorBlendAttachmentState blend = { .colorWriteMask = 0xf };
   VkPipelineColorBlendStateCreateInfo color_blend = {
      .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1,
      .pAttachments = &blend };
   VkDynamicState dynamic[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
   VkPipelineDynamicStateCreateInfo dynamic_state = {
      .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, .dynamicStateCount = 2,
      .pDynamicStates = dynamic };
   VkFormat color_format = VK_FORMAT_R8G8B8A8_UNORM;
   VkPipelineRenderingCreateInfo rendering = {
      .sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, .colorAttachmentCount = 1,
      .pColorAttachmentFormats = &color_format };
   VkGraphicsPipelineCreateInfo info = {
      .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .pNext = &rendering, .stageCount = 2,
      .pStages = stages, .pVertexInputState = &vertex_input, .pInputAssemblyState = &assembly,
      .pViewportState = &viewport_state, .pRasterizationState = &raster, .pMultisampleState = &multisample,
      .pColorBlendState = &color_blend, .pDynamicState = &dynamic_state, .layout = p->layout };
   return vkCreateGraphicsPipelines(g_device, VK_NULL_HANDLE, 1, &info, NULL, &p->pipeline);
}

typedef struct { pair_t *pairs; int count, next; } compile_queue;

static void *compile_worker(void *arg)
{
   compile_queue *q = arg;
   for (;;) {
      const int i = __sync_fetch_and_add(&q->next, 1);
      if (i >= q->count) return NULL;
      q->pairs[i].compiled = pair_compile(&q->pairs[i]);
      __sync_synchronize();
      q->pairs[i].done = 1;
   }
}

/* Draws one pipeline over the whole target, once per frame. */
static VkResult pair_draw(pair_t *p, uint32_t frames)
{
   VkCommandBuffer command;
   VkCommandBufferAllocateInfo command_alloc = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
                                                 .commandPool = g_command_pool,
                                                 .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
                                                 .commandBufferCount = 1 };
   VkResult r = vkAllocateCommandBuffers(g_device, &command_alloc, &command);
   if (r != VK_SUCCESS) return r;
   VkCommandBufferBeginInfo begin = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
   VkImageMemoryBarrier barrier = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
                                    .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                                    .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
                                    .newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                    .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                    .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = g_target,
                                    .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
   VkRenderingAttachmentInfo attachment = { .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
                                            .imageView = g_target_view,
                                            .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                            .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
                                            .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
                                            .clearValue = { .color = { .float32 = { 0, 0, 0, 1 } } } };
   VkRenderingInfo rendering = { .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
                                 .renderArea = { { 0, 0 }, { g_size.width, g_size.height } },
                                 .colorAttachmentCount = 1, .pColorAttachments = &attachment };
   VkViewport viewport = { 0, 0, (float)g_size.width, (float)g_size.height, 0.0f, 1.0f };
   VkRect2D scissor = { { 0, 0 }, { g_size.width, g_size.height } };
   VkDeviceSize offset = 0;
   VkQueue queue;
   vkGetDeviceQueue(g_device, 0, 0, &queue);
   /* One submit per frame and a wait after it, the shape a game has: a single submission carrying
      thousands of full-screen draws is a GPU hang of the probe's own making. */
   for (uint32_t frame = 0; frame < frames; frame++) {
      vkResetCommandBuffer(command, 0);
      vkBeginCommandBuffer(command, &begin);
      if (!frame)
         vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                              VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, NULL, 0, NULL, 1, &barrier);
      vkCmdBeginRendering(command, &rendering);
      vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, p->pipeline);
      vkCmdSetViewport(command, 0, 1, &viewport);
      vkCmdSetScissor(command, 0, 1, &scissor);
      for (uint32_t i = 0; i < p->vertex_count; i++)
         vkCmdBindVertexBuffers(command, i, 1, &p->vertex_buffers[i], &offset);
      if (p->set_count)
         vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS, p->layout, 0, p->set_count,
                                 p->sets, 0, NULL);
      if (p->push_size) {
         uint32_t push_data[32];
         for (unsigned i = 0; i < 32; i++) push_data[i] = (g_index << 16) | (g_index + i);
         vkCmdPushConstants(command, p->layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                            p->push_size, push_data);
      }
      vkCmdDraw(command, 3, 1, 0, 0);
      vkCmdEndRendering(command);
      r = vkEndCommandBuffer(command);
      if (r != VK_SUCCESS) return r;
      VkSubmitInfo submit = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1,
                              .pCommandBuffers = &command };
      r = vkQueueSubmit(queue, 1, &submit, g_fence);
      if (r != VK_SUCCESS) return r;
      r = vkWaitForFences(g_device, 1, &g_fence, VK_TRUE, 30000000000ull);
      if (r != VK_SUCCESS) return r;
      vkResetFences(g_device, 1, &g_fence);
   }
   vkFreeCommandBuffers(g_device, g_command_pool, 1, &command);
   return VK_SUCCESS;
}

/* ---- the churn shape ---------------------------------------------------------------------------- */

/* DXVK 3.x keeps every sampler in one update-after-bind descriptor set of 2048 entries and rewrites
   entries with vkUpdateDescriptorSets while the frames that index them are still on the GPU
   (src/dxvk/dxvk_sampler.cpp: UPDATE_AFTER_BIND | UPDATE_UNUSED_WHILE_PENDING | PARTIALLY_BOUND, with
   slots recycled through an LRU list). --churn does exactly that to a module the game itself produced:
   every frame writes a fresh sampler into the next heap slots and draws with them while the frames
   before it are still running. A sampler is destroyed only when its slot comes round again, which is
   far enough behind the frames in flight that no pending draw can still index it - the same guarantee
   DXVK's refcounted samplers give it. A driver that resolves the heap when a set is bound instead of
   when the draw reads it, or that moves descriptor memory when an update arrives, loses the device
   here. */
static uint64_t now_ms(void)
{
   struct timespec ts;
   clock_gettime(CLOCK_MONOTONIC, &ts);
   return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

static VkResult pair_churn(pair_t *const *list, int count, uint32_t frames, uint32_t seconds,
                           uint32_t inflight, uint32_t updates, uint32_t draws, uint32_t fps,
                           uint32_t pool_sets)
{
   const uint32_t heap = (uint32_t)list[0]->sampler_count;
   if (list[0]->sampler_set < 0 || heap < 2) {
      fprintf(stderr, "spirv-run: --churn needs a runtime sampler array in the module\n");
      return VK_ERROR_FEATURE_NOT_PRESENT;
   }
   if (inflight < 1) inflight = 1;
   if (inflight > 4) inflight = 4;
   if (updates < 1) updates = 1;
   if (updates > heap / 2) updates = heap / 2 ? heap / 2 : 1;
   if (draws < 1) draws = 1;

   VkCommandBuffer command[4];
   VkFence fence[4];
   VkCommandBufferAllocateInfo command_alloc = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
                                                 .commandPool = g_command_pool,
                                                 .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
                                                 .commandBufferCount = inflight };
   VkResult r = vkAllocateCommandBuffers(g_device, &command_alloc, command);
   if (r != VK_SUCCESS) return r;
   VkFenceCreateInfo fence_info = { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
   for (uint32_t i = 0; i < inflight; i++)
      if ((r = vkCreateFence(g_device, &fence_info, NULL, &fence[i])) != VK_SUCCESS) return r;

   VkSampler *slot_sampler = calloc(heap, sizeof(*slot_sampler));
   if (!slot_sampler) return VK_ERROR_OUT_OF_HOST_MEMORY;

   /* DXVK 3.x allocates a set for every draw out of a pool of up to 1024 sets, and resets that pool
      only once the submissions that allocated from it have completed (dxvk_descriptor_pool.cpp:
      getNextPool()/notifyCompletion()). --pool-sets N does the same per draw and keeps four pools in
      rotation, so a reset always lands on a pool whose frames have fenced - the case the pool code
      promises, and the one a driver that frees descriptor memory at reset instead of at completion
      would get wrong. */
   enum { kChurnPools = 4 };
   static VkDescriptorPoolSize pool_sizes[3] = {
      { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,   1024 },
      { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,  2048 },
      { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,   512 } };
   struct { VkDescriptorPool pool; uint32_t last_frame; int in_use; } pools[kChurnPools] = { { 0 } };
   uint32_t pool_at = 0;
   const int pools_on = pool_sets && list[0]->image_set >= 0;
   if (pools_on) {
      VkDescriptorPoolCreateInfo info = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
                                          .maxSets = 1024, .poolSizeCount = 3, .pPoolSizes = pool_sizes };
      for (int i = 0; i < kChurnPools; i++)
         if ((r = vkCreateDescriptorPool(g_device, &info, NULL, &pools[i].pool)) != VK_SUCCESS) return r;
   }

   VkCommandBufferBeginInfo begin = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
   VkImageMemoryBarrier barrier = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
                                    .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                                    .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
                                    .newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                    .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                    .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = g_target,
                                    .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
   VkRenderingAttachmentInfo attachment = { .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
                                            .imageView = g_target_view,
                                            .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                            .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
                                            .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
                                            .clearValue = { .color = { .float32 = { 0, 0, 0, 1 } } } };
   VkRenderingInfo rendering = { .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
                                 .renderArea = { { 0, 0 }, { g_size.width, g_size.height } },
                                 .colorAttachmentCount = 1, .pColorAttachments = &attachment };
   VkViewport viewport = { 0, 0, (float)g_size.width, (float)g_size.height, 0.0f, 1.0f };
   VkRect2D scissor = { { 0, 0 }, { g_size.width, g_size.height } };
   VkDeviceSize offset = 0;
   VkQueue queue;
   vkGetDeviceQueue(g_device, 0, 0, &queue);

   uint32_t frame = 0, submitted = 0;
   const uint64_t started = now_ms(), report = 10000;
   uint64_t last_report = started;
   printf("spirv-run: churn heap %u, %u update(s) and %u draw(s) per frame, %u frame(s) in flight%s\n",
          heap, updates, draws, inflight, pools_on ? ", a descriptor pool per draw" : "");
   for (;;) {
      const uint64_t now = now_ms();
      if (seconds && now - started >= (uint64_t)seconds * 1000u) break;
      if (frames && frame >= frames) break;
      if (now - last_report >= report) {
         last_report = now;
         printf("spirv-run: churn %u frames, %u updates, %.1f s\n", frame, frame * updates,
                (double)(now - started) / 1000.0);
      }
      const uint32_t at = frame % inflight;
      /* One draw's worth of state per frame, and a different pipeline every frame when there is a
         batch: a game switches pipelines many times per frame, and every one of them reads the same
         heap set through a layout of its own. */
      pair_t *p = list[frame % (uint32_t)count];

      /* The update lands while the frames before this one are still executing: that is the shape a
         game has, and the entire question. */
      for (uint32_t u = 0; u < updates; u++) {
         const uint32_t slot = (uint32_t)(((uint64_t)frame * updates + u) % heap);
         VkSamplerCreateInfo info = { .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
            .magFilter = (slot & 1u) ? VK_FILTER_LINEAR : VK_FILTER_NEAREST,
            .minFilter = VK_FILTER_LINEAR,
            .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
            .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
            .addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT,
            .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
            .maxLod = 16.0f + (float)(slot & 7u) };
         VkSampler sampler = VK_NULL_HANDLE;
         r = vkCreateSampler(g_device, &info, NULL, &sampler);
         if (r != VK_SUCCESS) goto out;
         if (slot_sampler[slot]) vkDestroySampler(g_device, slot_sampler[slot], NULL);
         slot_sampler[slot] = sampler;

         VkDescriptorImageInfo sampler_info = { .sampler = sampler };
         VkWriteDescriptorSet write = { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                                        .dstSet = p->sets[p->sampler_set],
                                        .dstBinding = (uint32_t)p->sampler_binding,
                                        .dstArrayElement = slot, .descriptorCount = 1,
                                        .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER,
                                        .pImageInfo = &sampler_info };
         vkUpdateDescriptorSets(g_device, 1, &write, 0, NULL);
      }

      if (submitted >= inflight) {
         r = vkWaitForFences(g_device, 1, &fence[at], VK_TRUE, 30000000000ull);
         if (r != VK_SUCCESS) goto out;      /* a fence that never signals is a stopped GPU: LOST */
         vkResetFences(g_device, 1, &fence[at]);
      }
      /* A pool is reset only when every frame that allocated from it has fenced. */
      for (uint32_t i = 0; pools_on && i < kChurnPools; i++)
         if (pools[i].in_use && i != pool_at && pools[i].last_frame + inflight <= frame) {
            vkResetDescriptorPool(g_device, pools[i].pool, 0);
            pools[i].in_use = 0;
         }
      vkResetCommandBuffer(command[at], 0);
      vkBeginCommandBuffer(command[at], &begin);
      if (!submitted)
         vkCmdPipelineBarrier(command[at], VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                              VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, NULL, 0, NULL, 1, &barrier);
      vkCmdBeginRendering(command[at], &rendering);
      vkCmdBindPipeline(command[at], VK_PIPELINE_BIND_POINT_GRAPHICS, p->pipeline);
      vkCmdSetViewport(command[at], 0, 1, &viewport);
      vkCmdSetScissor(command[at], 0, 1, &scissor);
      for (uint32_t i = 0; i < p->vertex_count; i++)
         vkCmdBindVertexBuffers(command[at], i, 1, &p->vertex_buffers[i], &offset);
      /* A pair whose fragment module has no image samples through the heap only; it keeps its sets. */
      const int pools_here = pools_on && p->image_set >= 0 && p->push_size;
      const uint32_t static_sets = pools_here ? (uint32_t)p->image_set : p->set_count;
      if (static_sets)
         vkCmdBindDescriptorSets(command[at], VK_PIPELINE_BIND_POINT_GRAPHICS, p->layout, 0, static_sets,
                                 p->sets, 0, NULL);
      if (p->push_size) {
         uint32_t push_data[32];
         for (uint32_t k = 0; k < draws; k++) {
            if (pools_here) {
               VkDescriptorSetAllocateInfo set_info = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
                  .descriptorPool = pools[pool_at].pool, .descriptorSetCount = 1,
                  .pSetLayouts = &p->own_layout[p->image_set] };
               VkDescriptorSet set = VK_NULL_HANDLE;
               VkResult vr = vkAllocateDescriptorSets(g_device, &set_info, &set);
               if (vr != VK_SUCCESS) {
                  /* Full: retire this pool at the current frame and take the next one, exactly the
                     rotation dxvk_descriptor_pool.cpp does on VK_ERROR_OUT_OF_POOL_MEMORY. */
                  pools[pool_at].last_frame = frame;
                  pools[pool_at].in_use = 1;
                  pool_at = (pool_at + 1) % kChurnPools;
                  set_info.descriptorPool = pools[pool_at].pool;
                  if ((vr = vkAllocateDescriptorSets(g_device, &set_info, &set)) != VK_SUCCESS) {
                     r = vr;
                     goto out;
                  }
               }
               pools[pool_at].last_frame = frame;
               pools[pool_at].in_use = 1;
               pair_write_set(p, (uint32_t)p->image_set, set);
               vkCmdBindDescriptorSets(command[at], VK_PIPELINE_BIND_POINT_GRAPHICS, p->layout,
                                       (uint32_t)p->image_set, 1, &set, 0, NULL);
            }
            /* A draw reads the entry this frame just wrote, and every other draw reads one written
               many frames ago that is still alive in the heap: a game binds old and new samplers
               side by side in one submission. */
            const uint64_t slot = (k & 1u) ? (uint64_t)frame * updates % heap
                                           : ((uint64_t)frame * updates + (k % updates)) % heap;
            for (unsigned i = 0; i < 32; i++) push_data[i] = ((uint32_t)slot << 16) | ((uint32_t)slot + i);
            vkCmdPushConstants(command[at], p->layout,
                               VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                               p->push_size, push_data);
            vkCmdDraw(command[at], 3, 1, 0, 0);
         }
      } else {
         vkCmdDraw(command[at], 3, 1, 0, 0);
      }
      vkCmdEndRendering(command[at]);
      if ((r = vkEndCommandBuffer(command[at])) != VK_SUCCESS) goto out;
      VkSubmitInfo submit = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1,
                              .pCommandBuffers = &command[at] };
      if ((r = vkQueueSubmit(queue, 1, &submit, fence[at])) != VK_SUCCESS) goto out;
      submitted++;
      frame++;

      if (fps) {
         const uint64_t due = started + (uint64_t)frame * 1000u / fps;
         const uint64_t at_now = now_ms();
         if (due > at_now) usleep((useconds_t)(due - at_now) * 1000u);
      }
   }

out:
   if (r == VK_SUCCESS) r = vkDeviceWaitIdle(g_device);
   if (r == VK_SUCCESS) {
      printf("spirv-run: churn done %u frames, %u heap updates, %u samplers created\n", frame,
             frame * updates, frame * updates);
   } else {
      printf("spirv-run: churn stopped at frame %u (%d)\n", frame, r);
   }
   for (uint32_t i = 0; i < heap; i++)
      if (slot_sampler[i]) vkDestroySampler(g_device, slot_sampler[i], NULL);
   free(slot_sampler);
   for (uint32_t i = 0; i < inflight; i++) vkDestroyFence(g_device, fence[i], NULL);
   for (uint32_t i = 0; pools_on && i < kChurnPools; i++) vkDestroyDescriptorPool(g_device, pools[i].pool, NULL);
   vkFreeCommandBuffers(g_device, g_command_pool, inflight, command);
   /* A fence that never signalled is a GPU that stopped: the same verdict as a lost device. */
   if (r == VK_TIMEOUT) r = VK_ERROR_DEVICE_LOST;
   return r;
}

/* ---- start-up ------------------------------------------------------------------------------------ */

static VkResult open_device(void)
{
   VkApplicationInfo app = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_3 };
   uint32_t instance_ext_count = 0;
   vkEnumerateInstanceExtensionProperties(NULL, &instance_ext_count, NULL);
   VkExtensionProperties *instance_exts = calloc(instance_ext_count + 1, sizeof(*instance_exts));
   vkEnumerateInstanceExtensionProperties(NULL, &instance_ext_count, instance_exts);
   const char *instance_enabled[2];
   uint32_t instance_enabled_count = 0;
   if (has_extension(instance_exts, instance_ext_count, "VK_EXT_debug_utils"))
      instance_enabled[instance_enabled_count++] = "VK_EXT_debug_utils";
   VkInstanceCreateInfo instance_info = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
                                          .pApplicationInfo = &app,
                                          .enabledExtensionCount = instance_enabled_count,
                                          .ppEnabledExtensionNames = instance_enabled };
   VkResult r = vkCreateInstance(&instance_info, NULL, &g_instance);
   if (r != VK_SUCCESS) return r;
   if (instance_enabled_count) {
      VkDebugUtilsMessengerCreateInfoEXT messenger_info = {
         .sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT,
         .messageSeverity = 0x00000001u | 0x00000100u | 0x00001000u,   /* verbose | warning | error */
         .messageType = 0x00000001u | 0x00000002u | 0x00000004u,       /* general | validation | perf */
         .pfnUserCallback = debug_message };
      PFN_vkCreateDebugUtilsMessengerEXT create = (PFN_vkCreateDebugUtilsMessengerEXT)
         vkGetInstanceProcAddr(g_instance, "vkCreateDebugUtilsMessengerEXT");
      VkDebugUtilsMessengerEXT messenger;
      if (create) create(g_instance, &messenger_info, NULL, &messenger);
   }

   uint32_t gpu_count = 0;
   vkEnumeratePhysicalDevices(g_instance, &gpu_count, NULL);
   if (!gpu_count) return VK_ERROR_INITIALIZATION_FAILED;
   VkPhysicalDevice *gpus = calloc(gpu_count, sizeof(*gpus));
   vkEnumeratePhysicalDevices(g_instance, &gpu_count, gpus);
   VkPhysicalDevice gpu = gpus[0];
   VkPhysicalDeviceProperties props;
   vkGetPhysicalDeviceProperties(gpu, &props);
   vkGetPhysicalDeviceMemoryProperties(gpu, &g_memory);

   uint32_t device_ext_count = 0;
   vkEnumerateDeviceExtensionProperties(gpu, NULL, &device_ext_count, NULL);
   VkExtensionProperties *device_exts = calloc(device_ext_count + 1, sizeof(*device_exts));
   vkEnumerateDeviceExtensionProperties(gpu, NULL, &device_ext_count, device_exts);
   const char *device_enabled[2];
   uint32_t device_enabled_count = 0;
   if (has_extension(device_exts, device_ext_count, "VK_KHR_shader_float_controls2"))
      device_enabled[device_enabled_count++] = "VK_KHR_shader_float_controls2";

   /* What a module that declares PhysicalStorageBufferAddresses, VulkanMemoryModel,
      RuntimeDescriptorArray, Int16, FloatControls2 and RoundingModeRTE needs the device to have. */
   VkPhysicalDeviceVulkan12Features v12 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES };
   VkPhysicalDeviceVulkan13Features v13 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES };
   VkPhysicalDeviceShaderFloatControls2FeaturesKHR fc2 = {
      .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT_CONTROLS_2_FEATURES_KHR };
   VkPhysicalDeviceFeatures2 query = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &v12 };
   v12.pNext = &v13;
   v13.pNext = &fc2;
   vkGetPhysicalDeviceFeatures2(gpu, &query);

   VkPhysicalDeviceFeatures use_features = {0};
   use_features.shaderInt16 = query.features.shaderInt16;
   use_features.shaderInt64 = query.features.shaderInt64;
   use_features.shaderClipDistance = query.features.shaderClipDistance;
   use_features.shaderCullDistance = query.features.shaderCullDistance;
   VkPhysicalDeviceVulkan12Features use12 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES };
   use12.runtimeDescriptorArray = v12.runtimeDescriptorArray;
   use12.descriptorBindingPartiallyBound = v12.descriptorBindingPartiallyBound;
   use12.descriptorBindingUpdateUnusedWhilePending = v12.descriptorBindingUpdateUnusedWhilePending;
   use12.descriptorIndexing = v12.descriptorIndexing;
   use12.shaderSampledImageArrayNonUniformIndexing = v12.shaderSampledImageArrayNonUniformIndexing;
   use12.shaderUniformBufferArrayNonUniformIndexing = v12.shaderUniformBufferArrayNonUniformIndexing;
   use12.bufferDeviceAddress = v12.bufferDeviceAddress;
   use12.vulkanMemoryModel = v12.vulkanMemoryModel;
   use12.vulkanMemoryModelDeviceScope = v12.vulkanMemoryModelDeviceScope;
   VkPhysicalDeviceVulkan13Features use13 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES };
   use13.dynamicRendering = v13.dynamicRendering;
   use13.maintenance4 = v13.maintenance4;
   VkPhysicalDeviceShaderFloatControls2FeaturesKHR use_fc2 = {
      .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT_CONTROLS_2_FEATURES_KHR,
      .shaderFloatControls2 = fc2.shaderFloatControls2 };
   if (!v13.dynamicRendering) return VK_ERROR_FEATURE_NOT_PRESENT;
   void *next = NULL;
   if (v12.runtimeDescriptorArray) { use12.pNext = next; next = &use12; }
   use13.pNext = next; next = &use13;
   if (fc2.shaderFloatControls2) { use_fc2.pNext = next; next = &use_fc2; }
   VkPhysicalDeviceFeatures2 use = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .features = use_features,
                                     .pNext = next };

   float priority = 1.0f;
   VkDeviceQueueCreateInfo queue_info = { .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
                                          .queueCount = 1, .pQueuePriorities = &priority };
   VkDeviceCreateInfo device_info = { .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &use,
                                      .queueCreateInfoCount = 1, .pQueueCreateInfos = &queue_info,
                                      .enabledExtensionCount = device_enabled_count,
                                      .ppEnabledExtensionNames = device_enabled };
   r = vkCreateDevice(gpu, &device_info, NULL, &g_device);
   if (r != VK_SUCCESS) return r;
   printf("spirv-run: %s  api %u.%u.%u  driver 0x%08x  float_controls2 %d  bda %d  memory_model %d"
          "  runtime_descriptor_array %d  shaderInt16 %d\n", props.deviceName,
          VK_VERSION_MAJOR(props.apiVersion), VK_VERSION_MINOR(props.apiVersion),
          VK_VERSION_PATCH(props.apiVersion), props.driverVersion, fc2.shaderFloatControls2,
          v12.bufferDeviceAddress, v12.vulkanMemoryModel, v12.runtimeDescriptorArray, query.features.shaderInt16);

   VkCommandPoolCreateInfo pool_info = { .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
   r = vkCreateCommandPool(g_device, &pool_info, NULL, &g_command_pool);
   if (r != VK_SUCCESS) return r;
   VkFenceCreateInfo fence_info = { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
   r = vkCreateFence(g_device, &fence_info, NULL, &g_fence);
   if (r != VK_SUCCESS) return r;

   VkExtent2D tile = { 64, 64 };
   r = image_create(&g_texture, &g_texture_view, tile,
                    VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
   if (r != VK_SUCCESS) return r;
   r = image_create(&g_target, &g_target_view, g_size, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
   if (r != VK_SUCCESS) return r;
   VkSamplerCreateInfo sampler_info = { .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
                                        .magFilter = VK_FILTER_LINEAR, .minFilter = VK_FILTER_LINEAR,
                                        .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
                                        .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                                        .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                                        .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE };
   VkResult sampler_created = vkCreateSampler(g_device, &sampler_info, NULL, &g_sampler);
   if (sampler_created != VK_SUCCESS) return sampler_created;
   return g_share_heap ? heap_create() : VK_SUCCESS;
}

/* ---- main ---------------------------------------------------------------------------------------- */

static int load_module(module_t *scratch, int *scratch_count, const char *path)
{
   if (*scratch_count >= 2) return 0;
   module_t *m = &scratch[(*scratch_count)++];
   m->path = path;
   m->code = read_module(path, &m->words);
   if (!m->code) { fprintf(stderr, "spirv-run: cannot read %s\n", path); return 0; }
   reflect(m);
   if (m->stage != VK_SHADER_STAGE_VERTEX_BIT && m->stage != VK_SHADER_STAGE_FRAGMENT_BIT) {
      fprintf(stderr, "spirv-run: %s is neither a vertex nor a fragment module\n", path);
      return 0;
   }
   return 1;
}

int main(int argc, char **argv)
{
   static pair_t pairs[MAX_PAIR];
   static module_t single[2];
   const char *paths[2] = {0};
   int single_count = 0;
   int self_test = 0;
   int pair_count = 0;
   uint32_t frames = 60, threads = 1;
   int frames_given = 0, churn = 0;
   uint32_t churn_seconds = 0, inflight = 2, updates = 1, draws = 1, fps = 0, pool_sets = 0;
   const char *batch = NULL;
   setvbuf(stdout, NULL, _IOLBF, 0);
   g_size = (VkExtent2D){ 2560, 1600 };

   for (int i = 1; i < argc; i++) {
      if (!strcmp(argv[i], "--spv") && i + 1 < argc) {
         if (single_count >= 2) { fprintf(stderr, "spirv-run: at most two modules\n"); return 1; }
         paths[single_count++] = argv[++i];
      } else if (!strcmp(argv[i], "--batch") && i + 1 < argc) {
         batch = argv[++i];
      } else if (!strcmp(argv[i], "--size") && i + 1 < argc) {
         if (sscanf(argv[++i], "%ux%u", &g_size.width, &g_size.height) != 2 || !g_size.width) return 1;
      } else if (!strcmp(argv[i], "--frames") && i + 1 < argc) {
         frames = (uint32_t)strtoul(argv[++i], NULL, 10);
         frames_given = 1;
      } else if (!strcmp(argv[i], "--churn")) {
         churn = 1;
      } else if (!strcmp(argv[i], "--seconds") && i + 1 < argc) {
         churn_seconds = (uint32_t)strtoul(argv[++i], NULL, 10);
         churn = 1;
      } else if (!strcmp(argv[i], "--inflight") && i + 1 < argc) {
         inflight = (uint32_t)strtoul(argv[++i], NULL, 10);
      } else if (!strcmp(argv[i], "--updates") && i + 1 < argc) {
         updates = (uint32_t)strtoul(argv[++i], NULL, 10);
      } else if (!strcmp(argv[i], "--draws") && i + 1 < argc) {
         draws = (uint32_t)strtoul(argv[++i], NULL, 10);
      } else if (!strcmp(argv[i], "--fps") && i + 1 < argc) {
         fps = (uint32_t)strtoul(argv[++i], NULL, 10);
      } else if (!strcmp(argv[i], "--pool-sets") && i + 1 < argc) {
         pool_sets = (uint32_t)strtoul(argv[++i], NULL, 10);
         churn = 1;
      } else if (!strcmp(argv[i], "--threads") && i + 1 < argc) {
         threads = (uint32_t)strtoul(argv[++i], NULL, 10);
      } else if (!strcmp(argv[i], "--seed") && i + 1 < argc) {
         g_seed = (uint32_t)strtoul(argv[++i], NULL, 10);
      } else if (!strcmp(argv[i], "--index") && i + 1 < argc) {
         g_index = (uint32_t)strtoul(argv[++i], NULL, 10);
      } else if (!strcmp(argv[i], "--bound") && i + 1 < argc) {
         g_bound = (uint32_t)strtoul(argv[++i], NULL, 10);
      } else if (!strcmp(argv[i], "--heap") && i + 1 < argc) {
         g_heap = (uint32_t)strtoul(argv[++i], NULL, 10);
         if (!g_heap) g_heap = 1;
         if (g_heap > 4096) g_heap = 4096;
      } else if (!strcmp(argv[i], "--selftest")) {
         self_test = 1;
      } else {
         fprintf(stderr, "usage: spirv-run (--spv module [--spv module] | --batch list) [--size WxH]"
                         " [--frames N] [--threads N] [--seed N] [--index N] [--bound N] [--churn] [--seconds S] [--heap N] [--inflight N] [--updates N] [--draws N] [--fps N]\n");
         return 1;
      }
   }
   if (batch) {
      FILE *f = fopen(batch, "r");
      if (!f) { fprintf(stderr, "spirv-run: cannot read %s\n", batch); return 1; }
      char line[1024];
      while (fgets(line, sizeof(line), f) && pair_count < MAX_PAIR) {
         char *vertex = line, *fragment = strchr(line, '|');
         if (!fragment) continue;
         *fragment++ = 0;
         char *label = strchr(fragment, '|');
         if (label) { *label++ = 0; label[strcspn(label, "\r\n")] = 0; }
         char *end = fragment + strlen(fragment);
         while (end > fragment && (end[-1] == '\n' || end[-1] == '\r')) *--end = 0;
         pair_t *p = &pairs[pair_count];
         /* The line buffer is reused by the next fgets, so everything that outlives it is copied. */
         p->label = strdup(label ? label : vertex);
         vertex = strdup(vertex);
         fragment = strdup(fragment);
         p->vert.path = vertex;
         p->vert.code = read_module(vertex, &p->vert.words);
         if (!p->vert.code) { fprintf(stderr, "spirv-run: cannot read %s\n", vertex); return 1; }
         reflect(&p->vert);
         p->frag.path = fragment;
         p->frag.code = read_module(fragment, &p->frag.words);
         if (!p->frag.code) { fprintf(stderr, "spirv-run: cannot read %s\n", fragment); return 1; }
         reflect(&p->frag);
         pair_count++;
      }
      fclose(f);
   }
   if (!pair_count) {
      if (self_test) {
         single_count = 2;
         single[0] = (module_t){ .path = "built-in vertex stub", .code = (uint32_t *)kSelfTestVertex,
                                 .words = sizeof(kSelfTestVertex) / sizeof(uint32_t) };
         single[1] = (module_t){ .path = "built-in fragment stub", .code = (uint32_t *)kSelfTestFragment,
                                 .words = sizeof(kSelfTestFragment) / sizeof(uint32_t) };
         reflect(&single[0]);
         reflect(&single[1]);
      } else {
         if (single_count != 2) { fprintf(stderr, "spirv-run: need one vertex and one fragment module\n"); return 1; }
         int loaded = 0;
         for (int i = 0; i < 2; i++)
            if (!load_module(single, &loaded, paths[i])) return 1;
      }
      for (int i = 0; i < 2; i++)
         if (single[i].stage == VK_SHADER_STAGE_VERTEX_BIT) pairs[0].vert = single[i];
         else pairs[0].frag = single[i];
      pair_count = 1;
   }
   if (!pair_count) { fprintf(stderr, "spirv-run: no pipeline\n"); return 1; }
   if (churn && !frames_given) frames = 0;   /* churn runs until --seconds */
   if (churn && pair_count > 1) g_share_heap = 1;
   if (!churn) frames_given = 1;
   if (frames < 1 && frames_given) frames = 1;
   if (threads < 1) threads = 1;

   VkResult r = open_device();
   if (r != VK_SUCCESS) { fprintf(stderr, "spirv-run: device setup failed (%d)\n", r); return 1; }

   for (int i = 0; i < pair_count; i++) {
      if (!pairs[i].vert.code || !pairs[i].frag.code) { fprintf(stderr, "spirv-run: incomplete pipeline\n"); return 1; }
      if (pairs[i].vert.stage != VK_SHADER_STAGE_VERTEX_BIT ||
          pairs[i].frag.stage != VK_SHADER_STAGE_FRAGMENT_BIT) {
         fprintf(stderr, "spirv-run: %s is not a vertex+fragment pair\n", pairs[i].label ? pairs[i].label : "");
         return 1;
      }
   }

   for (int i = 0; i < pair_count; i++) {
      r = pair_setup(&pairs[i]);
      if (r != VK_SUCCESS) {
         printf("spirv-run: %s SETUP %d\n", pairs[i].vert.path, r);
         return r == VK_ERROR_DEVICE_LOST ? 3 : 2;
      }
   }

   compile_queue queue = { pairs, pair_count, 0 };
   int lost = 0, rejected = 0;
   pthread_t workers[32];
   const uint32_t worker_count = threads > 32 ? 32 : threads;
   if (threads > 1)
      for (uint32_t t = 0; t < worker_count; t++) pthread_create(&workers[t], NULL, compile_worker, &queue);
   else
      compile_worker(&queue);

   /* Draw each pipeline as soon as its compile lands, instead of after all of them: a game keeps
      submitting while DXVK's eight compiler threads work, and a driver that only breaks under that
      overlap is exactly what this shape is for. Churn is the other way round: every pipeline exists
      first, then one loop draws them in turn while the heap changes. */
   pair_t *list[MAX_PAIR];
   for (int i = 0; i < pair_count; i++) list[i] = &pairs[i];
   int compiled_all = 1;
   for (int i = 0; i < pair_count && !lost && !rejected; i++) {
      if (churn) {
         while (!pairs[i].done) usleep(200);
         if (pairs[i].compiled != VK_SUCCESS) {
            printf("spirv-run: %s FAIL vkCreateGraphicsPipelines %d\n",
                   pairs[i].label ? pairs[i].label : pairs[i].vert.path, pairs[i].compiled);
            if (pairs[i].compiled == VK_ERROR_DEVICE_LOST) lost = 1;
            else rejected = 1;
         }
         compiled_all = !lost && !rejected;
         continue;
      }
      while (!pairs[i].done) usleep(200);
      if (pairs[i].compiled != VK_SUCCESS) {
         printf("spirv-run: %s FAIL vkCreateGraphicsPipelines %d\n",
                pairs[i].label ? pairs[i].label : pairs[i].vert.path, pairs[i].compiled);
         if (pairs[i].compiled == VK_ERROR_DEVICE_LOST) lost = 1;
         else rejected = 1;
         continue;
      }
      r = pair_draw(&pairs[i], frames);
      if (r != VK_SUCCESS) {
         printf("spirv-run: %s LOST in the draw: %d\n", pairs[i].label ? pairs[i].label : pairs[i].vert.path, r);
         lost = r == VK_ERROR_DEVICE_LOST;
         if (!lost) rejected = 1;
      }
   }
   if (churn && compiled_all) {
      r = pair_churn(list, pair_count, frames, churn_seconds, inflight, updates, draws, fps, pool_sets);
      if (r != VK_SUCCESS) {
         printf("spirv-run: %s LOST in the churn: %d\n", list[0]->label ? list[0]->label : "", r);
         lost = r == VK_ERROR_DEVICE_LOST;
         if (!lost) rejected = 1;
      }
   }
   /* The churn shape needs a module with a sampler heap. The built-in pair has one, so this half of
      the instrument proves itself on any host, without a shader dump: 300 frames of heap writes while
      two frames are in flight. */
   if (self_test && !lost && !rejected && pair_count < MAX_PAIR) {
      pair_t *hp = &pairs[pair_count];
      hp->label = "built-in heap pair";
      hp->vert = (module_t){ .path = "built-in heap vertex", .code = (uint32_t *)kHeapVertex,
                             .words = sizeof(kHeapVertex) / sizeof(uint32_t) };
      hp->frag = (module_t){ .path = "built-in heap fragment", .code = (uint32_t *)kHeapFragment,
                             .words = sizeof(kHeapFragment) / sizeof(uint32_t) };
      reflect(&hp->vert);
      reflect(&hp->frag);
      if (pair_setup(hp) != VK_SUCCESS || pair_compile(hp) != VK_SUCCESS) {
         printf("spirv-run: heap self-test could not be set up\n");
         rejected = 1;
      } else {
         pair_t *one[1] = { hp };
         r = pair_churn(one, 1, 300, 0, 2, 2, 4, 0, 0);
         if (r != VK_SUCCESS) {
            printf("spirv-run: heap self-test LOST in the churn: %d\n", r);
            lost = r == VK_ERROR_DEVICE_LOST;
            if (!lost) rejected = 1;
         }
      }
   }
   for (uint32_t t = 0; t < (threads > 1 ? worker_count : 0); t++) pthread_join(workers[t], NULL);
   if (!lost) {
      r = vkDeviceWaitIdle(g_device);
      if (r != VK_SUCCESS) { printf("spirv-run: LOST at the final wait (%d)\n", r); lost = 1; }
   }
   if (lost) { printf("spirv-run: LOST after %d pipeline(s) %ux%u frames %u threads %u\n", pair_count,
                      g_size.width, g_size.height, frames, threads); return 3; }
   if (rejected) { printf("spirv-run: FAIL some pipeline was rejected\n"); return 2; }
   printf("spirv-run: PASS %d pipeline(s) %ux%u frames %u threads %u\n", pair_count, g_size.width, g_size.height,
          frames, threads);
   return 0;
}
