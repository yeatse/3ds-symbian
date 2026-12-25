#include "gpu/fog_table.h"

#include <algorithm>
#include <cstring>

#include <cmath>

namespace sm3dl::gpu {

using std::uint32_t;
using std::uint8_t;

void FogTable::Update(const PicaState& state) {
  const auto* regs = state.regs;
  const auto next = regs[kRegTexEnvUpdateBuffer] & 7;
  const auto s = regs[kRegFogSlope] & 0xffff;
  const auto o = regs[kRegFogOffset] & 0xffff;
  if (next == mode && ((mode == 5 && generation == state.fog_generation) ||
                       (mode == 1 && s == slope && o == offset))) {
    return;
  }
  mode = next;
  slope = s;
  offset = o;
  generation = state.fog_generation;
  white = 0;
  if (mode != 1 && mode != 5) {
    return;
  }
  for (unsigned i = 0; i < kFogTexels; ++i) {
    const float index = (i + 0.5f) * 128.f / kFogTexels;
    float f;
    if (mode == 1) {
      f = (static_cast<int16_t>(slope) * index / 128.f +
           static_cast<int16_t>(offset)) /
          2048.f;
    } else {
      const uint32_t entry = state.fog_lut[static_cast<unsigned>(index)];
      const float value = ((entry >> 13) & 2047) / 2047.f;
      const float diff = static_cast<int32_t>(entry << 19) / 524288 / 2047.f;
      f = value + diff * (index - static_cast<unsigned>(index));
    }
    factors[i] = static_cast<uint8_t>(std::clamp(f, 0.f, 1.f) * 255.f + 0.5f);
    if (white == i && factors[i] == 255) {
      ++white;
    }
  }
}

FogPlane FogTable::Plane(const uint32_t* regs) const {
  if (white == kFogTexels) {
    return {0, 0, true};
  }
  if (white <= 3) {
    return {};
  }
  const bool mapped = regs[kRegDepthTransform] & 1;
  float z = mapped ? Float24(regs[kRegDepthScale]) : -1.f;
  float w = mapped ? Float24(regs[kRegDepthOffset]) : 0.f;
  if (regs[kRegTexEnvUpdateBuffer] & 0x10000) {
    z = -z;
    w = 1.f - w;
  }
  // The last white texel's centre, with two extra texels for depth precision.
  return {z, w - (white - 2.5f) / kFogTexels, false};
}

}  // namespace sm3dl::gpu
