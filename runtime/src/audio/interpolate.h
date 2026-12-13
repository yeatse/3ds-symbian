#pragma once

#include <array>
#include <cstdint>

namespace oot3d::audio {

// Preserve signed truncation toward zero without floating point in the sample loop.
inline constexpr int kFractionBits = 24;
inline constexpr std::uint32_t kUnit = 1u << kFractionBits;

inline std::int16_t Interpolate(std::int16_t a, std::int16_t b,
                                std::uint32_t phase) {
  const auto value = std::int64_t{a} * kUnit + std::int64_t{b - a} * phase;
  return static_cast<std::int16_t>(value / kUnit);
}

// Four-tap cubic phase bank. Derive the center weight last for exact DC gain.
constexpr auto PhaseBank(int bandwidth) {
  std::array<std::array<int, 4>, 64> table{};
  for (int i = 0; i < 64; ++i) {
    const int j = 64 - i;
    const int a = -i * j * j / 32;
    const int d = -j * i * i / 32;
    const int c = i * (4096 + 256 * i - 3 * i * i) / 32;
    // Blend toward a binomial low-pass kernel for rates above unity.
    const int low = (2 - bandwidth);
    const int x = (a * (4 - low) + low * j * 64) / 4;
    const int z = (c * (4 - low) + low * (64 + i) * 64) / 4;
    const int w = (d * (4 - low) + low * i * 64) / 4;
    table[i] = {x, 16384 - x - z - w, z, w};
  }
  return table;
}

inline constexpr std::array kPhases = {PhaseBank(0), PhaseBank(1),
                                       PhaseBank(2)};

inline std::int16_t Polyphase(std::int16_t a, std::int16_t b, std::int16_t c,
                              std::int16_t d, std::uint32_t phase,
                              unsigned bank = 2) {
  const auto& w = kPhases[bank][phase >> (kFractionBits - 6)];
  const int x = (a * w[0] + b * w[1] + c * w[2] + d * w[3] + 8192) >> 14;
  return static_cast<std::int16_t>(x < -32768 ? -32768 : x > 32767 ? 32767 : x);
}

// Unity through 75% of full scale, then a quadratic knee with zero end slope.
inline std::int16_t SoftClip(std::int32_t x) {
  if (x >= 40960) {
    return 32767;
  }
  if (x <= -40960) {
    return -32768;
  }
  const int over = (x < 0 ? -x : x) - 24576;
  if (over <= 0) {
    return static_cast<std::int16_t>(x);
  }
  const int reduction = (over * over + 16384) >> 15;
  const int clipped = x < 0 ? x + reduction : x - reduction;
  return static_cast<std::int16_t>(clipped > 32767 ? 32767 : clipped);
}

}  // namespace oot3d::audio
