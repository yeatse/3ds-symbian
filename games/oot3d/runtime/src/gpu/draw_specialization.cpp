#include "gpu/draw_specialization.h"

#include <algorithm>
#include <cstring>

#include <cmath>

namespace oot3d::gpu {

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

bool SkinBatch::Build(const uint8_t* ids, const uint8_t* weights,
                      unsigned slots, unsigned vertices, const uint8_t* indices,
                      unsigned refs, bool shorts) {
  size = slots;
  prefix = count = bones = max_sum = 0;
  min_sum = 3 * 255;
  blend = false;
  if (slots < 2 || slots > 3 || !vertices || !refs) {
    return false;
  }
  offsets.assign(vertices, 255);
  unsigned unique = 0;
  for (unsigned i = 0; i < refs; ++i) {
    const unsigned index =
        shorts ? indices[2 * i] | (indices[2 * i + 1] << 8) : indices[i];
    if (index >= vertices) {
      return false;
    }
    if (offsets[index] != 255) {
      continue;
    }
    ++unique;
    const auto* b = ids + index * slots;
    const auto* w = weights + index * slots;
    unsigned sum = 0;
    for (unsigned j = 0; j < slots; ++j) {
      if (b[j] >= kMaxCombinations) {
        return false;
      }
      if (!w[j]) {
        continue;
      }
      sum += w[j];
      bones |= 1u << b[j];
      prefix = std::max(prefix, j + 1);
    }
    if (!sum) {
      return false;
    }
    min_sum = std::min(min_sum, sum);
    max_sum = std::max(max_sum, sum);
    if (count > kMaxCombinations) {
      offsets[index] = 0;
      continue;
    }
    unsigned k = 0;
    while (k < count && (std::memcmp(b, palette[k].bone, slots) ||
                         std::memcmp(w, palette[k].weight, slots))) {
      ++k;
    }
    if (k == count) {
      if (count < kMaxCombinations) {
        std::memcpy(palette[k].bone, b, slots);
        std::memcpy(palette[k].weight, w, slots);
      }
      ++count;
    }
    offsets[index] = 3 * k;
  }
  // Amortize the CPU work and two palette uploads over distinct vertices,
  // independent of how many times the index list references each one.
  blend = count <= kMaxCombinations && prefix > 1 && unique >= 16 * count;
  if (blend && unique != vertices) {
    // Some drivers fetch the entire range preceding the highest index.
    for (auto& row : offsets) {
      if (row == 255) {
        row = 0;
      }
    }
  }
  return true;
}

void SkinBatch::Compose(const float (*c)[4], float (*positions)[4],
                        float (*normals)[3]) const {
  for (unsigned j = 0; j < count; ++j) {
    const auto& p = palette[j];
    const float a = p.weight[0] * c[94][3], b = p.weight[1] * c[94][3];
    const float d = prefix == 3 ? p.weight[2] * c[94][3] : 0;
    for (unsigned k = 0; k < 3; ++k) {
      const auto* rows = c + kSkinBoneBase + k;
      const auto* x = rows[p.bone[0] * 3];
      const auto* y = rows[p.bone[1] * 3];
      auto* out = positions[3 * j + k];
      for (unsigned l = 0; l < 4; ++l) {
        out[l] = a * x[l] + b * y[l];
      }
      if (d != 0) {
        const auto* z = rows[p.bone[2] * 3];
        for (unsigned l = 0; l < 4; ++l) {
          out[l] += d * z[l];
        }
      }
      for (unsigned l = 0; l < 3; ++l) {
        normals[3 * j + k][l] = out[l];
      }
    }
  }
}

bool SkinBatch::ClearFog(const float (*c)[4], const FogPlane& plane,
                         const float lo[3], const float hi[3]) const {
  // AQEW's sparse projection needs only the third row of each bone.
  const float scale = plane.z * c[2][2] + plane.w * c[3][2];
  const float offset = plane.z * c[2][3];
  float upper = -1e30f;
  for (unsigned mask = bones; mask; mask &= mask - 1) {
    const float* r = c[kSkinBoneBase + 3 * __builtin_ctz(mask) + 2];
    float v = scale * r[3];
    for (unsigned i = 0; i < 3; ++i) {
      const float d = scale * r[i];
      v += d * (d < 0 ? lo[i] : hi[i]);
    }
    if (!std::isfinite(v)) {
      return false;
    }
    upper = std::max(upper, v);
  }
  // Quantized weights need not sum to exactly one.
  const float total = (upper < 0 ? min_sum : max_sum) * c[94][3];
  return bones && upper * total + offset < -0.001f;
}

}  // namespace oot3d::gpu
