// compute-fix.cpp — standalone SPIR-V compute-module repair for the affected
// Adreno 830 driver.
//
// The driver mishandles large compute-only modules that keep a non-trivial call
// graph, calls into functions with several returns, and function-local
// aggregates.  Naga also emits explicit layout decorations (ArrayStride,
// Offset, MatrixStride) on types that are only ever used by Function-storage
// variables, which Vulkan rejects (VUID-StandaloneSpirv-None-10684).
//
// Repair: drop only those layout decorations that sit on types which are
// exclusively reachable from Function-storage variables, then run
// eliminate-dead-branches, merge-return and inline-entry-points-exhaustive,
// normalize once more (inlining reshapes the storage-class usage), and accept
// the result only if it validates for Vulkan 1.3.
//
// Explicit layout that belongs to externally visible storage (uniforms, storage
// buffers, push constants, workgroup/private memory, IO, ...) is never touched:
// if such a type is shared with a function-local consumer the module is
// declined instead.  Nothing is emitted unless the output validates.
//
// No Vulkan headers, no device access, no exceptions escape the C ABI.

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unordered_map>
#include <vector>

#include <spirv-tools/libspirv.hpp>
#include <spirv-tools/optimizer.hpp>

namespace {

// ---------------------------------------------------------------- limits ----

constexpr uint32_t kSpirvMagic = 0x07230203u;
constexpr size_t kMaxInputWords = size_t(8) << 20;    // 32 MiB of SPIR-V
constexpr size_t kMaxOutputWords = size_t(32) << 20;  // 128 MiB after inlining
constexpr uint32_t kMaxId = 4u << 20;                 // id-space guard
constexpr size_t kMinWords = 4096;                    // "large" module gate
constexpr size_t kMinFunctions = 4;
constexpr size_t kMinCalls = 4;

// -------------------------------------------------------------- opcodes ----

enum : uint16_t {
  kOpEntryPoint = 15,
  kOpCapability = 17,
  kOpTypeVoid = 19,
  kOpTypeBool = 20,
  kOpTypeInt = 21,
  kOpTypeFloat = 22,
  kOpTypeVector = 23,
  kOpTypeMatrix = 24,
  kOpTypeImage = 25,
  kOpTypeSampler = 26,
  kOpTypeSampledImage = 27,
  kOpTypeArray = 28,
  kOpTypeRuntimeArray = 29,
  kOpTypeStruct = 30,
  kOpTypeOpaque = 31,
  kOpTypePointer = 32,
  kOpTypeFunction = 33,
  kOpTypeForwardPointer = 39,
  kOpFunction = 54,
  kOpFunctionEnd = 56,
  kOpFunctionCall = 57,
  kOpVariable = 59,
  kOpDecorate = 71,
  kOpMemberDecorate = 72,
  kOpDecorationGroup = 73,
  kOpGroupDecorate = 74,
  kOpGroupMemberDecorate = 75,
  kOpReturn = 253,
  kOpReturnValue = 254,
};

enum : uint32_t {
  kDecorationArrayStride = 6,
  kDecorationMatrixStride = 7,
  kDecorationOffset = 35,
};

enum : uint32_t {
  kStorageFunction = 7,
  kStorageGeneric = 8,
};

enum : uint32_t {
  kCapabilityShader = 1,
  kCapabilityAddresses = 4,
  kCapabilityLinkage = 5,
  kCapabilityKernel = 6,
  kCapabilityVariablePointers = 4222,
  kCapabilityVariablePointersStorageBuffer = 4441,
  kCapabilityRayQueryKHR = 4472,
  kCapabilityRayTracingKHR = 4479,
  kCapabilityPhysicalStorageBufferAddresses = 5347,
  kCapabilityMeshShadingNV = 5266,
  kCapabilityMeshShadingEXT = 5283,
  kCapabilityCooperativeMatrixNV = 5357,
  kCapabilityCooperativeMatrixKHR = 6022,
};

constexpr uint32_t kExecutionModelGLCompute = 5;

// ----------------------------------------------------------------- diag ----

bool DebugEnabled() {
  static const bool on = std::getenv("XDESX_COMPUTE_FIX_DEBUG") != nullptr;
  return on;
}

#define XD(...)                       \
  do {                                \
    if (DebugEnabled()) {             \
      std::fprintf(stderr, __VA_ARGS__); \
    }                                 \
  } while (0)

// ------------------------------------------------------------- scanning ----

struct Inst {
  uint16_t op = 0;
  uint16_t len = 0;
  size_t at = 0;  // word offset of the instruction's first word
};

struct Stats {
  size_t entry_points = 0;
  size_t functions = 0;
  size_t calls = 0;
  size_t multi_return_functions = 0;
  size_t local_aggregate_vars = 0;
};

struct Analysis {
  uint32_t bound = 0;
  std::vector<Inst> insts;
  std::vector<uint8_t> in_external;  // reachable from non-Function storage
  std::vector<uint8_t> in_function;  // reachable from Function storage
  std::vector<uint8_t> drop;         // per-instruction: drop this instruction
  bool shared_conflict = false;      // illegal decoration on a shared type
  Stats stats;
};

// Operand ids of a type instruction that name other types.
void AppendTypeDeps(const uint32_t* ins, uint16_t len, std::vector<uint32_t>* deps) {
  switch (static_cast<uint16_t>(ins[0] & 0xffffu)) {
    case kOpTypeVector:
    case kOpTypeMatrix:
    case kOpTypeImage:
    case kOpTypeSampledImage:
    case kOpTypeArray:
    case kOpTypeRuntimeArray:
      if (len >= 3) deps->push_back(ins[2]);
      break;
    case kOpTypeStruct:
    case kOpTypeFunction:
      for (uint16_t i = 2; i < len; ++i) deps->push_back(ins[i]);
      break;
    case kOpTypePointer:
      if (len >= 4) deps->push_back(ins[3]);
      break;
    default:
      break;
  }
}

bool IsTypeOp(uint16_t op) {
  switch (op) {
    case kOpTypeVoid:
    case kOpTypeBool:
    case kOpTypeInt:
    case kOpTypeFloat:
    case kOpTypeVector:
    case kOpTypeMatrix:
    case kOpTypeImage:
    case kOpTypeSampler:
    case kOpTypeSampledImage:
    case kOpTypeArray:
    case kOpTypeRuntimeArray:
    case kOpTypeStruct:
    case kOpTypeOpaque:
    case kOpTypePointer:
    case kOpTypeFunction:
      return true;
    default:
      return false;
  }
}

bool IsAggregateTypeOp(uint16_t op) {
  return op == kOpTypeStruct || op == kOpTypeArray || op == kOpTypeRuntimeArray;
}

bool IsUnsupportedCapability(uint32_t cap) {
  switch (cap) {
    case kCapabilityAddresses:
    case kCapabilityLinkage:
    case kCapabilityKernel:
    case kCapabilityVariablePointers:
    case kCapabilityVariablePointersStorageBuffer:
    case kCapabilityRayQueryKHR:
    case kCapabilityRayTracingKHR:
    case kCapabilityPhysicalStorageBufferAddresses:
    case kCapabilityMeshShadingNV:
    case kCapabilityMeshShadingEXT:
    case kCapabilityCooperativeMatrixNV:
    case kCapabilityCooperativeMatrixKHR:
      return true;
    default:
      return false;
  }
}

bool Scan(const std::vector<uint32_t>& words, Analysis* a) {
  const size_t count = words.size();
  if (count < 5 || words[0] != kSpirvMagic) return false;

  a->bound = words[3];
  // Every id is produced by an instruction of at least two words, so the bound
  // cannot exceed the word count by much; anything else is corrupt or hostile.
  if (a->bound == 0 || a->bound > kMaxId || a->bound > count * 8 + 1) return false;

  a->insts.clear();
  size_t at = 5;
  while (at < count) {
    const uint32_t head = words[at];
    const uint16_t len = static_cast<uint16_t>(head >> 16);
    const uint16_t op = static_cast<uint16_t>(head & 0xffffu);
    if (len == 0 || at + len > count) return false;
    Inst inst;
    inst.op = op;
    inst.len = len;
    inst.at = at;
    a->insts.push_back(inst);
    at += len;
  }
  return !a->insts.empty();
}

bool AnalyzeCapsAndStats(const std::vector<uint32_t>& words, Analysis* a) {
  bool has_shader = false;
  uint32_t entry_model = 0;
  const std::vector<Inst>& insts = a->insts;

  size_t current_returns = 0;
  bool in_function = false;

  for (size_t i = 0; i < insts.size(); ++i) {
    const Inst& in = insts[i];
    const uint32_t* w = words.data() + in.at;
    switch (in.op) {
      case kOpCapability:
        if (in.len < 2) return false;
        if (w[1] == kCapabilityShader) has_shader = true;
        if (IsUnsupportedCapability(w[1])) {
          XD("compute-fix: unsupported capability %u\n", w[1]);
          return false;
        }
        break;
      case kOpEntryPoint:
        if (in.len < 3) return false;
        if (a->stats.entry_points == 0) entry_model = w[1];
        if (w[1] != entry_model) return false;  // mixed execution models
        ++a->stats.entry_points;
        break;
      case kOpFunction:
        ++a->stats.functions;
        current_returns = 0;
        in_function = true;
        break;
      case kOpReturn:
      case kOpReturnValue:
        if (in_function) ++current_returns;
        break;
      case kOpFunctionEnd:
        if (in_function) {
          if (current_returns > 1) ++a->stats.multi_return_functions;
          in_function = false;
        }
        break;
      case kOpFunctionCall:
        ++a->stats.calls;
        break;
      case kOpDecorationGroup:
      case kOpGroupDecorate:
      case kOpGroupMemberDecorate:
      case kOpTypeForwardPointer:
        XD("compute-fix: decoration groups / forward pointers unsupported\n");
        return false;
      default:
        break;
    }
  }

  if (!has_shader) {
    XD("compute-fix: not a Shader module\n");
    return false;
  }
  if (a->stats.entry_points != 1 || entry_model != kExecutionModelGLCompute) {
    XD("compute-fix: entry points=%zu model=%u (compute-only required)\n",
       a->stats.entry_points, entry_model);
    return false;
  }
  return true;
}

// Build the reachable-type sets and locate the layout decorations that only a
// Function-storage consumer can see.
bool AnalyzeTypes(const std::vector<uint32_t>& words, Analysis* a) {
  const uint32_t bound = a->bound;
  const std::vector<Inst>& insts = a->insts;

  std::unordered_map<uint32_t, size_t> type_by_id;
  type_by_id.reserve(insts.size() / 2 + 16);
  for (size_t i = 0; i < insts.size(); ++i) {
    if (IsTypeOp(insts[i].op)) {
      const uint32_t* w = words.data() + insts[i].at;
      if (insts[i].len < 2 || w[1] == 0 || w[1] >= bound) return false;
      type_by_id.emplace(w[1], i);
    }
  }

  a->in_external.assign(bound, 0);
  a->in_function.assign(bound, 0);

  auto closure = [&](std::vector<uint8_t>* set, const std::vector<uint32_t>& roots) {
    std::vector<uint32_t> stack = roots;
    std::vector<uint32_t> deps;
    while (!stack.empty()) {
      const uint32_t id = stack.back();
      stack.pop_back();
      if (id == 0 || id >= bound || (*set)[id]) continue;
      auto it = type_by_id.find(id);
      if (it == type_by_id.end()) continue;
      (*set)[id] = 1;
      const Inst& type_inst = insts[it->second];
      deps.clear();
      AppendTypeDeps(words.data() + type_inst.at, type_inst.len, &deps);
      for (uint32_t d : deps) stack.push_back(d);
    }
  };

  std::vector<uint32_t> external_roots, function_roots;
  for (const Inst& in : insts) {
    if (in.op != kOpVariable || in.len < 4) continue;
    const uint32_t* w = words.data() + in.at;
    const uint32_t ptr_type = w[1];
    const uint32_t storage = w[3];
    if (ptr_type == 0 || ptr_type >= bound) return false;
    auto it = type_by_id.find(ptr_type);
    if (it == type_by_id.end()) return false;  // variable over a non-type id
    const Inst& ptr_inst = insts[it->second];
    if (ptr_inst.op != kOpTypePointer || ptr_inst.len < 4) return false;
    const uint32_t pointee = words[ptr_inst.at + 3];
    if (pointee == 0 || pointee >= bound) return false;

    const bool local = (storage == kStorageFunction || storage == kStorageGeneric);
    (local ? function_roots : external_roots).push_back(pointee);
    if (local) {
      auto pit = type_by_id.find(pointee);
      if (pit != type_by_id.end() && IsAggregateTypeOp(insts[pit->second].op)) {
        ++a->stats.local_aggregate_vars;
      }
    }
  }

  closure(&a->in_external, external_roots);
  closure(&a->in_function, function_roots);

  // Decide which layout decorations are safe to strip.
  a->drop.assign(insts.size(), 0);
  for (size_t i = 0; i < insts.size(); ++i) {
    const Inst& in = insts[i];
    const uint32_t* w = words.data() + in.at;
    uint32_t target = 0;
    bool layout = false;
    if (in.op == kOpDecorate && in.len >= 3) {
      target = w[1];
      layout = (w[2] == kDecorationArrayStride);
    } else if (in.op == kOpMemberDecorate && in.len >= 4) {
      target = w[1];
      layout = (w[3] == kDecorationOffset || w[3] == kDecorationMatrixStride);
    } else {
      continue;
    }
    if (!layout) continue;
    if (target == 0 || target >= bound) return false;
    if (!a->in_function[target]) continue;  // not part of a local aggregate

    if (a->in_external[target]) {
      // Shared between external layout and a function-local consumer: the
      // offsets are externally significant, the local use is not fixable.
      XD("compute-fix: type %%%u is externally laid out and used by Function "
         "storage; declining\n", target);
      a->shared_conflict = true;
      continue;
    }
    a->drop[i] = 1;
  }

  size_t dropped = 0;
  for (size_t i = 0; i < a->drop.size(); ++i) dropped += a->drop[i];
  XD("compute-fix: types ext=%zu fn-local=%zu decorations dropped=%zu\n",
     static_cast<size_t>(std::count(a->in_external.begin(), a->in_external.end(), 1)),
     static_cast<size_t>(std::count(a->in_function.begin(), a->in_function.end(), 1)),
     dropped);
  return true;
}

bool Normalize(const std::vector<uint32_t>& in, std::vector<uint32_t>* out) {
  Analysis a;
  if (!Scan(in, &a)) {
    XD("compute-fix: unreadable instruction stream\n");
    return false;
  }
  if (!AnalyzeTypes(in, &a)) return false;
  if (a.shared_conflict) {
    XD("compute-fix: shared layout decorations cannot be normalized\n");
    return false;
  }

  size_t dropped = 0;
  out->clear();
  out->reserve(in.size());
  out->insert(out->end(), in.begin(), in.begin() + 5);  // header
  for (size_t i = 0; i < a.insts.size(); ++i) {
    const Inst& inst = a.insts[i];
    if (a.drop[i]) {
      ++dropped;
      continue;
    }
    out->insert(out->end(), in.begin() + inst.at,
                in.begin() + inst.at + inst.len);
  }
  XD("compute-fix: normalize removed %zu instruction(s)\n", dropped);
  return true;
}

// ------------------------------------------------------------- pipeline ----

bool Validate(const std::vector<uint32_t>& words) {
  if (words.size() < 5) return false;
  spvtools::SpirvTools tools(SPV_ENV_VULKAN_1_3);
  tools.SetMessageConsumer([](spv_message_level_t, const char*,
                              const spv_position_t&, const char* message) {
    XD("compute-fix: validator: %s\n", message ? message : "");
  });
  return tools.Validate(words);
}

bool Optimize(const std::vector<uint32_t>& in, std::vector<uint32_t>* out) {
  spvtools::Optimizer optimizer(SPV_ENV_VULKAN_1_3);
  optimizer.SetMessageConsumer([](spv_message_level_t, const char*,
                                  const spv_position_t&, const char* message) {
    XD("compute-fix: optimizer: %s\n", message ? message : "");
  });
  // Order matters: collapse the produced branches, canonicalise the multiple
  // returns, flatten the whole call graph into the entry point, then drop the
  // now-unreachable callees so the module really carries no call graph.
  if (!optimizer.RegisterPassFromFlag("--eliminate-dead-branches") ||
      !optimizer.RegisterPassFromFlag("--merge-return") ||
      !optimizer.RegisterPassFromFlag("--inline-entry-points-exhaustive") ||
      !optimizer.RegisterPassFromFlag("--eliminate-dead-functions")) {
    return false;
  }
  return optimizer.Run(in.data(), in.size(), out) && !out->empty();
}

// The transformed module must still be a single compute entry point.
bool RecheckShape(const std::vector<uint32_t>& words) {
  Analysis a;
  if (!Scan(words, &a)) return false;
  if (!AnalyzeCapsAndStats(words, &a)) return false;
  return true;
}

// Bound the reachable expanded call tree before running the exhaustive inliner.
bool WithinInlineBudget(const std::vector<uint32_t>& words, const Analysis& analysis) {
  struct Function {
    size_t words = 0;
    size_t expanded = 0;
    bool visiting = false;
    std::vector<uint32_t> calls;
  };
  constexpr size_t limit = 1024 * 1024;
  std::unordered_map<uint32_t, Function> functions;
  Function* current = nullptr;
  uint32_t entry = 0;
  for (const Inst& inst : analysis.insts) {
    const uint32_t* w = words.data() + inst.at;
    if (inst.op == kOpEntryPoint && inst.len >= 4) entry = w[2];
    if (inst.op == kOpFunction && inst.len >= 5) current = &functions[w[2]];
    if (!current) continue;
    current->words += inst.len;
    if (inst.op == kOpFunctionCall && inst.len >= 4) current->calls.push_back(w[3]);
    if (inst.op == kOpFunctionEnd) current = nullptr;
  }
  auto cost = [&](auto&& recurse, uint32_t id, unsigned depth) -> size_t {
    auto iter = functions.find(id);
    if (depth > 128 || iter == functions.end() || iter->second.visiting) return limit + 1;
    Function& f = iter->second;
    if (f.expanded) return f.expanded;
    f.visiting = true;
    size_t total = f.words;
    for (uint32_t callee : f.calls) {
      total += recurse(recurse, callee, depth + 1);
      if (total > limit) break;
    }
    f.visiting = false;
    return f.expanded = total;
  };
  return cost(cost, entry, 0) <= limit;
}

bool Fix(const std::vector<uint32_t>& input, std::vector<uint32_t>* output) {
  if (input.size() < kMinWords || input.size() > kMaxInputWords) {
    XD("compute-fix: size %zu outside the supported range\n", input.size());
    return false;
  }

  // Gate on shape before spending any work on the module.
  {
    Analysis a;
    if (!Scan(input, &a)) return false;
    if (!AnalyzeCapsAndStats(input, &a)) return false;
    if (!WithinInlineBudget(input, a) || !AnalyzeTypes(input, &a)) return false;
    if (a.stats.functions < kMinFunctions || a.stats.calls < kMinCalls ||
        a.stats.multi_return_functions == 0 ||
        a.stats.local_aggregate_vars == 0) {
      XD("compute-fix: shape not targeted (funcs=%zu calls=%zu multi-ret=%zu "
         "local-aggregates=%zu)\n",
         a.stats.functions, a.stats.calls, a.stats.multi_return_functions,
         a.stats.local_aggregate_vars);
      return false;
    }
  }

  std::vector<uint32_t> normalized;
  if (!Normalize(input, &normalized)) return false;

  // Everything after normalization has to be well-formed on its own; the
  // inliner is not a validator and will happily accept broken input.
  if (!Validate(normalized)) {
    XD("compute-fix: normalized input does not validate\n");
    return false;
  }

  std::vector<uint32_t> optimized;
  if (!Optimize(normalized, &optimized)) {
    XD("compute-fix: optimization failed\n");
    return false;
  }
  if (optimized.size() > kMaxOutputWords) {
    XD("compute-fix: inlined module too large (%zu words)\n", optimized.size());
    return false;
  }

  // Inlining moves variables and types across function boundaries; normalise
  // the storage-class picture again before the final check.
  std::vector<uint32_t> renormalized;
  if (!Normalize(optimized, &renormalized)) return false;

  if (!Validate(renormalized)) {
    XD("compute-fix: transformed module does not validate for Vulkan 1.3\n");
    return false;
  }
  if (!RecheckShape(renormalized)) {
    XD("compute-fix: transformed module changed shape\n");
    return false;
  }

  output->swap(renormalized);
  return true;
}

}  // namespace

// Thin C ABI: returns 1 with a malloc-owned word array on success, 0 otherwise.
extern "C" __attribute__((visibility("default"))) int xdesx_fix_compute(
    const uint32_t* words, size_t count, uint32_t** result,
    size_t* result_count) {
  if (result) *result = nullptr;
  if (result_count) *result_count = 0;
  if (!words || !result || !result_count || count == 0) return 0;
  if (count > kMaxInputWords) return 0;

  try {
    std::vector<uint32_t> input(words, words + count);
    std::vector<uint32_t> output;
    if (!Fix(input, &output) || output.empty()) return 0;

    const size_t bytes = output.size() * sizeof(uint32_t);
    void* buffer = std::malloc(bytes);
    if (!buffer) return 0;
    std::memcpy(buffer, output.data(), bytes);
    *result = static_cast<uint32_t*>(buffer);
    *result_count = output.size();
    return 1;
  } catch (...) {
    return 0;
  }
}
