#pragma once

#include <cstdint>
#include <vector>

#include "gpu/pica_regs.h"

namespace oot3d::gpu {
struct Vec4 {
  float v[4];
};

struct Attribute {
  const std::uint8_t* data = nullptr;
  std::uint32_t stride = 0, type = 0, size = 0;
};

struct Emitted {
  Vec4 output[7];
};

// GLES2 has no geometry stage. Execute the pair on the CPU and send
// already assembled triangles through the normal outmap and TEV.
void ExpandGeometry(const PicaState& state, const Attribute* attrs,
                    const std::uint8_t* indices, bool shorts,
                    std::uint32_t first, std::uint32_t count,
                    std::vector<Emitted>& triangles);
}  // namespace oot3d::gpu
