#pragma once

#include <algorithm>
#include <cstdint>

#include "gpu/pica_regs.h"
#include "gpu/vshader_trans.h"

namespace oot3d::gpu {

// One shadow per linked program. A larger palette may expose rows that
// haven't been checked in this generation, even when no registers changed.
struct ConstantUpload {
  struct Span {
    int first = 0, end = 0;
  };

  std::uint32_t generation = 0;
  int checked = 0, initialized = 0;
  std::uint32_t versions[kFloatUniforms] = {};
  float packed[kFloatUniforms][4] = {};

  __attribute__((always_inline)) Span Prepare(const PicaState& state,
                                              const VertexConstants& layout,
                                              std::uint32_t gen, int active,
                                              unsigned rigid_rows) {
    if (layout.rigid_palette) {
      const int used = layout.count - kSkinBoneRows + rigid_rows;
      active = std::min(active, used);
    }
    if (generation == gen && active <= checked) {
      return {};
    }
    generation = gen;
    checked = active;
    Span span;
    for (int i = 0; i < active; ++i) {
      const auto src = layout.source[i];
      const auto version = state.uniform_versions[src];
      if (i < initialized && versions[i] == version) {
        continue;
      }
      versions[i] = version;
      __builtin_memcpy(packed[i], state.uniforms[src], sizeof(packed[i]));
      if (!span.end) {
        span.first = i;
      }
      span.end = i + 1;
    }
    initialized = std::max(initialized, active);
    return span;
  }
};

}  // namespace oot3d::gpu
