#pragma once

#include <cstdint>

#include "gpu/pica_regs.h"
#include "gpu/position_bound.h"

namespace sm3dl::gpu {

inline constexpr unsigned kFogTexels = 256;

struct FogTable {
  std::uint8_t factors[kFogTexels]{};
  std::uint32_t mode = 0, generation = 0, slope = 0, offset = 0;
  unsigned white = 0;

  // Gas has different inputs and never uses this table.
  void Update(const PicaState& state);
  FogPlane Plane(const std::uint32_t* regs) const;
};

}  // namespace sm3dl::gpu
