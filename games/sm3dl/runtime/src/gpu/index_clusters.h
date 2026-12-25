// Culling inside one draw. Level geometry comes as single meshes much larger
// than the view. Their triangles are divided into small clusters once; per draw
// only the ranges near the view are submitted. Consecutive triangles of the
// original order make clusters that keep its vertex reuse; regrouping by
// position makes tighter ones, but shades vertices on their borders twice.
#pragma once

#include <cstdint>
#include <vector>

#include "gpu/position_bound.h"

namespace sm3dl::gpu {

struct IndexClusters {
  static constexpr std::uint32_t kTriangles = 64;  // most per cluster
  static constexpr std::uint32_t kMinIndices =
      3 * 256;  // smaller draws stay whole
  // One more draw call costs the handset about as much as this many indices.
  static constexpr std::uint32_t kGap = 192;
  static constexpr std::uint32_t kMaxRanges = 4;

  // How many vertices per index the regrouped order shades, relative to the
  // original: about 1.2 on this game's levels.
  static constexpr float kRegroupedCost = 1.2f;

  struct Box {
    float center[3], extent[3];
    std::uint32_t end;  // index position after its last triangle
  };

  struct Range {
    std::uint32_t first, count;
  };

  std::vector<Box> boxes;      // of the original order
  std::vector<Box> regrouped;  // of `indices`, which follow the original ones
  std::vector<std::uint8_t> indices;  // in the source's index type

  // positions: xyz of every vertex the indices can name. Regroups only if the
  // order of the triangles is free.
  void Build(const std::uint8_t* source, std::uint32_t count, bool shorts,
             const std::vector<float>& positions, bool regroup);

  // clip: rows of clip-space x, y, z, w as {constant, x, y, z} in the input's
  // coordinates. Returns how many ranges may be visible, 0 for none.
  std::uint32_t Select(const float clip[4][4], Range out[kMaxRanges]) const;
};

}  // namespace sm3dl::gpu
