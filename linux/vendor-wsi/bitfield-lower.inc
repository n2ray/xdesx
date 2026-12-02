// The Qualcomm 0.800.71 compiler fails a pipeline (VK_ERROR_UNKNOWN) whose shader has an
// OpBitFieldInsert with a constant Base. Rewrites those as shift and mask. Covers a scalar
// 32-bit result with constant Offset and Count (what DXVK emits); anything else is left alone.
#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// Returns false if the module has nothing to rewrite; otherwise the rewritten module in out.
static bool lower_bitfield_insert(const uint32_t *code, size_t words, std::vector<uint32_t> &out)
{
   enum { TypeInt = 21, Constant = 43, ConstantComposite = 44, ConstantNull = 46, Function = 54, CopyObject = 83,
          ShiftLeftLogical = 196, BitwiseOr = 197, BitwiseAnd = 199, BitFieldInsert = 201 };
   if (!code || words < 5 || code[0] != 0x07230203) return false;
   std::unordered_set<uint32_t> int32_types, constants;
   std::unordered_map<uint32_t, uint32_t> int32_values;
   struct site { size_t at; uint32_t mask, shift; };
   std::vector<site> sites;
   size_t first_function = 0;
   for (size_t i = 5; i < words;) {
      const uint32_t count = code[i] >> 16, op = code[i] & 0xffff;
      if (!count || count > words - i) return false;
      const uint32_t *w = code + i;
      if (op == TypeInt && count == 4 && w[2] == 32) int32_types.insert(w[1]);
      if ((op == Constant || op == ConstantComposite || op == ConstantNull) && count >= 3) constants.insert(w[2]);
      if (op == Constant && count == 4 && int32_types.count(w[1])) int32_values[w[2]] = w[3];
      if (op == Function && !first_function) first_function = i;
      if (op == BitFieldInsert && count == 7 && int32_types.count(w[1]) && constants.count(w[3])) {
         const auto offset = int32_values.find(w[5]), bits = int32_values.find(w[6]);
         if (offset != int32_values.end() && bits != int32_values.end() && offset->second <= 32 &&
             bits->second <= 32 - offset->second) {
            const uint32_t low = bits->second == 32 ? ~0u : (1u << bits->second) - 1;
            sites.push_back({i, bits->second ? low << offset->second : 0, w[5]});
         }
      }
      i += count;
   }
   if (sites.empty() || !first_function) return false;
   uint32_t bound = code[3];
   out.assign(code, code + first_function);
   std::vector<uint32_t> keep, clear; // the mask constants, in each site's result type
   for (const site &s : sites) {
      const uint32_t type = code[s.at + 1];
      keep.push_back(bound);
      out.insert(out.end(), {4u << 16 | Constant, type, bound++, s.mask});
      clear.push_back(bound);
      out.insert(out.end(), {4u << 16 | Constant, type, bound++, ~s.mask});
   }
   size_t from = first_function;
   for (size_t n = 0; n < sites.size(); n++) {
      const uint32_t *w = code + sites[n].at, type = w[1], result = w[2], base = w[3], insert = w[4];
      out.insert(out.end(), code + from, w);
      if (!sites[n].mask) {
         out.insert(out.end(), {4u << 16 | CopyObject, type, result, base});
      } else {
         const uint32_t shifted = bound++, field = bound++, rest = bound++;
         out.insert(out.end(), {5u << 16 | ShiftLeftLogical, type, shifted, insert, sites[n].shift,
                                5u << 16 | BitwiseAnd, type, field, shifted, keep[n],
                                5u << 16 | BitwiseAnd, type, rest, base, clear[n],
                                5u << 16 | BitwiseOr, type, result, rest, field});
      }
      from = sites[n].at + 7;
   }
   out.insert(out.end(), code + from, code + words);
   out[3] = bound;
   return true;
}
