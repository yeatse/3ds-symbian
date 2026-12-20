#pragma once

#include <cstdint>
#include <vector>

#include "gpu/geometry.h"
#include "gpu/position_bound.h"

namespace oot3d::gpu {

inline constexpr unsigned kFogTexels = 256;

struct FogTable {
  std::uint8_t factors[kFogTexels]{};
  std::uint32_t mode = 0, generation = 0, slope = 0, offset = 0;
  unsigned white = 0;

  // Gas has different inputs and never uses this table.
  void Update(const PicaState& state);
  FogPlane Plane(const std::uint32_t* regs) const;
};

struct SkinBatch {
  struct Combination {
    std::uint8_t bone[3], weight[3];
  };

  static constexpr unsigned kMaxCombinations = kSkinBoneRows / 3;
  Combination palette[kMaxCombinations]{};
  std::vector<std::uint8_t> offsets;
  unsigned size = 0, prefix = 0, count = 0, bones = 0;
  unsigned min_sum = 0, max_sum = 0;
  bool blend = false;

  // Called only when the packed attributes or index list change.
  bool Build(const std::uint8_t* ids, const std::uint8_t* weights,
             unsigned slots, unsigned vertices, const std::uint8_t* indices,
             unsigned refs, bool shorts);
  void Compose(const float (*c)[4], float (*positions)[4],
               float (*normals)[3]) const;
  bool ClearFog(const float (*c)[4], const FogPlane& plane, const float lo[3],
                const float hi[3]) const;
};

}  // namespace oot3d::gpu
