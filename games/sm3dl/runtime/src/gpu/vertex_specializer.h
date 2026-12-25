// Partial evaluation of a PICA200 vertex program for one draw. Uniforms and
// attributes without an array are constant during a draw, so most branches of
// a general-purpose shader and all bone indices of a rigid mesh are too. The
// result is ordinary PICA code without the decided branches, with direct
// uniform reads in place of decided relative ones, without instructions whose
// results never reach the rasterizer, and with chains of matrix products on an
// attribute folded into rows computed once per draw.
#pragma once

#include <cstdint>
#include <vector>

#include "gpu/derived_rows.h"
#include "gpu/vshader_trans.h"

namespace sm3dl::gpu {

// The per-draw constants a program can read.
struct DrawConstants {
  const float (*uniforms)[4] = nullptr;  // kFloatUniforms rows
  std::uint32_t fixed_mask = 0;          // input registers without an array
  const float* fixed[16] = {};           // xyzw of each of those
  std::uint32_t implied_w = 0;           // inputs whose arrays leave w at 1

  // Lane index: 4 * row + component, uniforms first, then the inputs.
  std::uint32_t Lane(std::uint32_t lane) const {
    const std::uint32_t row = lane >> 2;
    std::uint32_t bits;
    __builtin_memcpy(
        &bits,
        (row < kFloatUniforms ? uniforms[row] : fixed[row - kFloatUniforms]) +
            (lane & 3),
        4);
    return bits;
  }
};

struct SpecializedVertex {
  struct Dependency {
    std::uint32_t lane, bits;
  };

  // Both relative to entry 0 and with the integer uniforms of the original
  // program. `plain` reads guest rows and uses the original swizzles; `code`
  // has folded matrix chains and its own swizzle table.
  std::vector<std::uint32_t> plain, code, swizzle;
  DerivedRows derived;
  std::uint8_t derived_row[DerivedRows::kMaxRows] =
      {};  // uniform row each poses as
  // Constants the code was derived from. It stays valid for every draw of the
  // same program that has the same masks and these exact values.
  std::vector<Dependency> dependencies;
  std::uint32_t fixed_mask = 0, implied_w = 0;

  bool Matches(const DrawConstants& draw) const {
    if (fixed_mask != draw.fixed_mask || implied_w != draw.implied_w) {
      return false;
    }
    for (const auto& d : dependencies) {
      if (draw.Lane(d.lane) != d.bits) {
        return false;
      }
    }
    return true;
  }
};

// Returns false when the program cannot be rewritten; use it unchanged then.
// varyings: kVary* bits the fragment shader reads.
bool SpecializeVertex(const VertexShaderKey& key, const DrawConstants& draw,
                      std::uint32_t varyings, SpecializedVertex* out);

}  // namespace sm3dl::gpu
