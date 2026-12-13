#pragma once

#include <cstdint>

#include <cmath>

namespace oot3d::gpu {

inline std::uint32_t CubeFaceWord(std::uint32_t first, std::uint32_t face) {
  return (first & 0x0fc00000) | (face & 0x003fffff);
}

inline float Half(std::uint32_t h) {
  const int e = (h >> 10) & 31;
  const int mantissa = h & 1023;
  return std::ldexp(static_cast<float>(e ? 1024 + mantissa : mantissa),
                    e ? e - 25 : -24) *
         ((h & 0x8000) ? -1 : 1);
}

inline std::uint8_t Byte(float f) {
  return static_cast<std::uint8_t>(f <= 0 ? 0 : f >= 1 ? 255 : f * 255 + 0.5f);
}

// Use two RGBA8 texels with a shared exponent for three signed components.
inline void PackVector(std::uint8_t* out, float x, float y, float z) {
  const float v[] = {x, y, z};
  float largest = 0;
  for (float f : v) {
    if (std::fabs(f) > largest) {
      largest = std::fabs(f);
    }
  }
  int e = 0;
  if (largest) {
    std::frexp(largest, &e);
  }
  const float scale = std::ldexp(1.f, 15 - e);
  for (int i = 0; i < 3; ++i) {
    const auto n = static_cast<std::uint32_t>(v[i] * scale + 32768.f);
    out[i] = n >> 8;
    out[i + 4] = n;
  }
  out[3] = 128 + e;
  out[7] = 0;
}

inline void LightColor(std::uint8_t* out, std::uint32_t word) {
  out[0] = word >> 20;
  out[1] = word >> 10;
  out[2] = word;
  out[3] = 255;
}

inline void PackLightLut(std::uint8_t* out, std::uint32_t entry) {
  out[0] = entry;
  out[1] = (entry >> 8) & 15;
  out[2] = entry >> 12;
  out[3] = (entry >> 20) & 15;
}

inline void GasColor(std::uint8_t* out, const std::uint32_t* lut, int i) {
  const int segment = i / 32;
  for (int c = 0; c < 3; ++c) {
    const int base = (lut[8 + segment] >> (8 * c)) & 255;
    const int slope = static_cast<std::int8_t>(lut[segment] >> (8 * c));
    const int value = base + slope * (i % 32) / 32;
    out[c] = value < 0 ? 0 : value > 255 ? 255 : value;
  }
  out[3] = 255;
}

}  // namespace oot3d::gpu
