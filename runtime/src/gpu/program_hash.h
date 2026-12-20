#pragma once

#include <cstddef>
#include <cstdint>

#include "gpu/tev_shader_gen.h"
#include "gpu/vshader_trans.h"

namespace oot3d::gpu {

// Draw order predicts a slot only. Compare every byte of the original FNV input.
struct ProgramHashSlot {
  static constexpr auto kVsSize =
      offsetof(VertexShaderKey, input_mask) + sizeof(std::uint32_t) -
      offsetof(VertexShaderKey, entry);
  std::uint64_t seed = 0, hash = 0;
  alignas(4) unsigned char vertex[kVsSize], fragment[sizeof(FragmentKey)];
  bool valid = false;

  static bool Equal(const unsigned char* saved, const void* key, std::size_t n) {
    const auto* bytes = static_cast<const unsigned char*>(key);
    for (std::size_t i = 0; i < n; i += 4) {
      std::uint32_t a, b;
      __builtin_memcpy(&a, __builtin_assume_aligned(saved + i, 4), 4);
      __builtin_memcpy(&b, __builtin_assume_aligned(bytes + i, 4), 4);
      if (a != b) return false;
    }
    return true;
  }

  bool Matches(std::uint64_t code, const VertexShaderKey& vs,
               const FragmentKey& fs) const {
    static_assert(kVsSize % 4 == 0 && sizeof(fs) % 4 == 0);
    return valid && seed == code && Equal(vertex, &vs.entry, kVsSize) &&
           Equal(fragment, &fs, sizeof(fs));
  }

  void Store(std::uint64_t code, const VertexShaderKey& vs,
             const FragmentKey& fs, std::uint64_t value) {
    seed = code;
    hash = value;
    __builtin_memcpy(vertex, &vs.entry, kVsSize);
    __builtin_memcpy(fragment, &fs, sizeof(fs));
    valid = true;
  }
};

}  // namespace oot3d::gpu
