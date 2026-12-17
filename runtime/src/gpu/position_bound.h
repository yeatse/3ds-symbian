// Draw-level culling from a vertex shader's position computation. The
// instructions that feed the clip-space position are extracted once per
// program; per draw they run on a few points of the position attribute's
// bounding box. Only position chains that are affine in one input register
// qualify, so the box's corners bound every transformed vertex.
#pragma once

#include <cstdint>
#include <vector>

#include "gpu/vshader_trans.h"

namespace oot3d::gpu {

struct PositionSlice {
  struct Op {
    std::uint8_t op = 0, dest = 0, mask = 0, sources = 0;
    std::uint8_t src[3]{}, negate[3]{}, lane[3][4]{};
  };
  std::vector<Op> code;
  std::vector<std::uint8_t> scratch;  // temporaries and outputs the code touches
  std::uint8_t input = 0;  // input register holding the position attribute
  std::uint8_t out[4]{};   // register file slot of clip x, y, z, w
  std::uint8_t out_lane[4]{};
  bool valid = false;
};

// path: the vertex selector branch the program was specialized for.
PositionSlice ExtractPositionSlice(const VertexShaderKey& key,
                                   VertexPath path = VertexPath::Dynamic);

enum class Coverage { Visible, Outside, Small };

// lo/hi bound the input register's xyz; w is 1. small_px is the largest
// projected box, in 400x240 top-screen pixels, that counts as Small; 0
// disables that test.
Coverage ClassifyBox(const PositionSlice& slice, const float (*uniforms)[4],
                     const float lo[3], const float hi[3], std::uint32_t small_px);

}  // namespace oot3d::gpu
