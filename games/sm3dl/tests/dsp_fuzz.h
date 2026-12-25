// Random application traffic for the DSP core, shared by the host test and
// the ARMv6 run under Unicorn (test_dsp_core.py). Freestanding on purpose.
#pragma once

#include <cstddef>
#include <cstdint>

#include "audio/dsp_core.h"

namespace dsp_fuzz {

using namespace sm3dl::audio;
using std::int16_t;
using std::int32_t;
using std::size_t;
using std::uint16_t;
using std::uint32_t;
using std::uint64_t;
using std::uint8_t;

inline constexpr uint32_t kArenaSize = 1u << 20;

template <typename T>
void Put(uint8_t* p, uint32_t offset, T value) {
  __builtin_memcpy(p + offset, &value, sizeof(T));
}

template <typename T>
T Get(const uint8_t* p, uint32_t offset) {
  T value;
  __builtin_memcpy(&value, p + offset, sizeof(T));
  return value;
}

inline void PutDsp32(uint8_t* p, uint32_t offset, uint32_t value) {
  Put<uint16_t>(p, offset, static_cast<uint16_t>(value >> 16));
  Put<uint16_t>(p, offset + 2, static_cast<uint16_t>(value));
}

inline uint8_t* Source(uint8_t* region, int i) { return region + kRegionSourceConfigurations + i * 0xC0; }
inline const uint8_t* Status(const uint8_t* region, int i) { return region + kRegionSourceStatuses + i * 12; }

struct Rng {
  uint64_t x;
  uint32_t Next() {
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    return static_cast<uint32_t>(x >> 16);
  }
  uint32_t Below(uint32_t n) { return Next() % n; }
  bool Chance(uint32_t percent) { return Below(100) < percent; }
  // A product of exact operands; no fused multiply-add on either side.
  float Unit() { return static_cast<float>(Next() & 0xFFFF) / 65536.0f; }
};

inline uint64_t Fnv(uint64_t h, const void* data, size_t size) {
  const auto* p = static_cast<const uint8_t*>(data);
  for (size_t i = 0; i < size; ++i) {
    h = (h ^ p[i]) * 0x100000001B3ull;
  }
  return h;
}

inline float RandomGain(Rng& rng) {
  static const float kGains[] = {0.0f, 0.0f, 0.5f, 1.0f, 1.7f};
  return rng.Chance(70) ? kGains[rng.Below(5)] : rng.Unit() * 2.2f;
}

inline float RandomRate(Rng& rng) {
  static const float kRates[] = {1.0f, 1.0f, 0.5f, 2.0f, 0.0f, 3.5f, 9.0f};
  return rng.Chance(50) ? kRates[rng.Below(7)] : static_cast<float>(5 + rng.Below(260)) / 100.0f;
}

inline void RandomBuffer(Rng& rng, uint8_t* p, bool queue) {
  PutDsp32(p, 0, 0x10000 + rng.Below(0xD0000));
  PutDsp32(p, 4, rng.Chance(5) ? 0 : 1 + rng.Below(rng.Chance(50) ? 400 : 3000));
  if (queue) {
    Put<int16_t>(p, 10, static_cast<int16_t>(rng.Next()));
    Put<int16_t>(p, 12, static_cast<int16_t>(rng.Next()));
    Put<uint8_t>(p, 14, rng.Chance(50));
    Put<uint8_t>(p, 15, rng.Chance(30));
    Put<uint16_t>(p, 16, static_cast<uint16_t>(rng.Next()));
  }
}

// One application update of a source, with a random set of dirty flags. The
// region still holds the statuses of the last frame.
inline void RandomSource(Rng& rng, uint8_t* region, int i) {
  uint8_t* s = Source(region, i);
  uint32_t dirty = 0;
  if (rng.Chance(30)) {
    dirty |= 1u << 16;
    Put<uint8_t>(s, 160, rng.Chance(80));
  }
  if (rng.Chance(30)) {
    dirty |= 1u << 18;
    Put<float>(s, 52, RandomRate(rng));
  }
  for (int mix = 0; mix < 3; ++mix) {
    if (rng.Chance(25)) {
      dirty |= 1u << (25 + mix);
      for (int c = 0; c < 4; ++c) {
        Put<float>(s, 4 + 16 * mix + 4 * c, c >= 2 && rng.Chance(60) ? 0.0f : RandomGain(rng));
      }
    }
  }
  if (rng.Chance(20)) {
    dirty |= 1u << 17;
    Put<uint8_t>(s, 56, rng.Below(rng.Chance(3) ? 4 : 3));
    Put<uint8_t>(s, 57, rng.Below(rng.Chance(3) ? 4 : 3));
  }
  if (rng.Chance(15)) {
    dirty |= 1u << 22;
    Put<uint16_t>(s, 58, rng.Below(4));
  }
  if (rng.Chance(15)) {
    dirty |= 1u << 23;
    Put<int16_t>(s, 60, static_cast<int16_t>(rng.Next()));
    Put<int16_t>(s, 62, static_cast<int16_t>(rng.Below(0x8000) - 0x4000));
  }
  if (rng.Chance(15)) {
    dirty |= 1u << 24;
    for (int k = 0; k < 5; ++k) {
      Put<int16_t>(s, 64 + 2 * k, static_cast<int16_t>(rng.Below(0x8000) - 0x4000));
    }
  }
  if (rng.Chance(20)) {
    dirty |= (1u << 0) | (1u << 1);
    Put<uint16_t>(s, 180, static_cast<uint16_t>(
                              (rng.Chance(70) ? 1 : 2) | rng.Below(rng.Chance(5) ? 4 : 3) << 2 |
                              (rng.Chance(10) ? 0x40 : 0)));
  }
  if (rng.Chance(10)) {
    dirty |= 1u << 2;
    auto* coefficients = reinterpret_cast<int16_t*>(region + kRegionAdpcmCoefficients) + 16 * i;
    for (int k = 0; k < 16; ++k) {
      coefficients[k] = static_cast<int16_t>(rng.Below(0x10000) - 0x8000);
    }
  }
  if (rng.Chance(20)) {
    dirty |= 1u << 30;
    RandomBuffer(rng, s + 172, false);
    Put<int16_t>(s, 184, static_cast<int16_t>(rng.Next()));
    Put<int16_t>(s, 186, static_cast<int16_t>(rng.Next()));
    Put<uint16_t>(s, 188, static_cast<uint16_t>(rng.Below(4)));
    Put<uint16_t>(s, 190, static_cast<uint16_t>(rng.Next()));
    if (rng.Chance(30)) {
      dirty |= 1u << 21;
      PutDsp32(s, 164, rng.Below(500));
    }
  }
  if (rng.Chance(20)) {
    dirty |= 1u << 19;
    uint16_t mask = 0;
    for (int q = 0; q < 4; ++q) {
      if (rng.Chance(40)) {
        mask |= 1u << q;
        RandomBuffer(rng, s + 76 + 20 * q, true);
      }
    }
    Put<uint16_t>(s, 74, mask);
  }
  if (rng.Chance(5) && !(dirty & (1u << 30))) {
    dirty |= 1u << 3;
    PutDsp32(s, 176, 1 + rng.Below(3000));
    Put<uint16_t>(s, 188, static_cast<uint16_t>(rng.Below(4)));
    if (rng.Chance(50)) {
      Put<uint16_t>(s, 190, Get<uint16_t>(Status(region, i), 8));
    }
  }
  if (rng.Chance(3)) dirty |= 1u << 29;
  if (rng.Chance(3)) dirty |= 1u << 4;
  if (rng.Chance(5)) {
    dirty |= 1u << 28;
    Put<uint16_t>(s, 162, static_cast<uint16_t>(rng.Next()));
  }
  Put<uint32_t>(s, 0, Get<uint32_t>(s, 0) | dirty);
}

inline void RandomMixer(Rng& rng, uint8_t* region) {
  uint8_t* d = region + kRegionDspConfiguration;
  uint32_t dirty = 0;
  if (rng.Chance(20)) {
    dirty |= 1u << 16;
    Put<float>(d, 4, rng.Chance(50) ? 1.0f : rng.Unit() * 2.0f);
  }
  for (int bus = 0; bus < 2; ++bus) {
    if (rng.Chance(10)) {
      dirty |= 1u << (24 + bus);
      Put<float>(d, 8 + 4 * bus, rng.Chance(30) ? 0.0f : rng.Unit() * 1.5f);
    }
    if (rng.Chance(8)) {
      dirty |= 1u << (6 + bus);
      Put<uint16_t>(d, 36 + 2 * bus, rng.Chance(50));
    }
    if (rng.Chance(8)) {
      dirty |= 1u << (8 + bus);
      Put<uint16_t>(d, 40 + 2 * bus, rng.Chance(40));
    }
    if (rng.Chance(8)) {
      dirty |= 1u << (10 + bus);
      uint8_t* fx = d + 44 + 20 * bus;
      Put<uint16_t>(fx, 2, rng.Chance(60));
      Put<uint16_t>(fx, 12, static_cast<uint16_t>(rng.Chance(5) ? 200 : 1 + rng.Below(128)));
      for (int k = 0; k < 3; ++k) {
        Put<int16_t>(fx, 14 + 2 * k, static_cast<int16_t>(rng.Below(256) - 128));
      }
    }
    if (rng.Chance(8)) {
      dirty |= 1u << (12 + bus);
      uint8_t* fx = d + 84 + 52 * bus;
      Put<uint16_t>(fx, 2, rng.Chance(60));
      for (int k = 0; k < 5; ++k) {
        Put<uint16_t>(fx, 28 + 2 * k, static_cast<uint16_t>(rng.Chance(3) ? 40 : 1 + rng.Below(32)));
      }
      for (int k = 0; k < 7; ++k) {
        Put<int16_t>(fx, 38 + 2 * k, static_cast<int16_t>(rng.Below(256) - 128));
      }
    }
  }
  if (rng.Chance(10)) {
    dirty |= 1u << 26;
    Put<uint16_t>(d, 22, static_cast<uint16_t>(rng.Below(rng.Chance(10) ? 3 : 2)));
  }
  if (rng.Chance(10)) {
    dirty |= 1u << 27;
    Put<uint16_t>(d, 24, static_cast<uint16_t>(rng.Below(rng.Chance(10) ? 3 : 2)));
  }
  if (rng.Chance(10)) {
    dirty |= 1u << 31;
    Put<uint16_t>(d, 34, rng.Chance(40) ? 0 : static_cast<uint16_t>(rng.Next()));
  }
  Put<uint32_t>(d, 0, Get<uint32_t>(d, 0) | dirty);
}

// Random application traffic; returns a hash of everything the core writes,
// and in *statuses a hash of the source statuses alone.
inline uint64_t RandomRun(Core& core, uint8_t* arena, uint8_t (*r)[kRegionSize], uint64_t seed,
                          int frames, uint64_t* statuses) {
  Rng rng{seed * 0x9E3779B97F4A7C15ull + 1};
  for (uint32_t i = 0x10000; i < kArenaSize; ++i) {
    arena[i] = static_cast<uint8_t>(rng.Next());
  }
  __builtin_memset(r, 0, 2 * kRegionSize);
  uint16_t counter = 0;
  core.Reset();
  uint64_t h = 0xCBF29CE484222325ull;
  uint64_t hs = h;
  StereoFrame out;
  for (int frame = 0; frame < frames; ++frame) {
    ++counter;
    uint8_t* region = r[counter & 1];
    uint8_t* other = r[(counter & 1) ^ 1];
    __builtin_memcpy(region + kRegionFrameCounter, &counter, 2);
    for (int i = 0; i < 24; ++i) {
      if (rng.Chance(frame < 4 ? 100 : 12)) {
        RandomSource(rng, region, i);
      }
    }
    if (rng.Chance(frame < 4 ? 100 : 10)) {
      RandomMixer(rng, region);
    }
    if (rng.Chance(20)) {
      auto* mix = reinterpret_cast<int32_t*>(other + kRegionIntermediateMix);
      for (size_t k = 0; k < 2 * 4 * kFrameSamples; ++k) {
        mix[k] = static_cast<int32_t>(rng.Below(0x20000)) - 0x10000;
      }
    }
    core.Tick(r[0], r[1], out);
    const uint8_t* written = other;
    hs = Fnv(hs, written + kRegionSourceStatuses, 24 * 12);
    h = Fnv(h, out, sizeof(out));
    h = Fnv(h, written + kRegionSourceStatuses, 24 * 12);
    h = Fnv(h, written + kRegionIntermediateMix, 2 * 4 * 4 * kFrameSamples);
    h = Fnv(h, written + kRegionFinalSamples, sizeof(out));
  }
  if (statuses) {
    *statuses = hs;
  }
  return h;
}

}  // namespace dsp_fuzz
