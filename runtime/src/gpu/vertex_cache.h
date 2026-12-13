#pragma once

#include <cstdint>
#include <cstring>
#include <vector>

namespace oot3d::gpu {

// One slot per location. Switching between arrays and constants always rebinds.
struct AttribBinding {
  enum Kind { Empty, Array, Fixed } kind = Empty;
  std::uint32_t buffer = 0, layout = 0;
  const void* pointer = nullptr;
  float value[4] = {};

  bool ReuseArray(std::uint32_t id, const void* ptr, std::uint32_t format,
                  std::uint32_t size, std::uint32_t stride) {
    const auto key = format | (size << 8) | (stride << 16);
    if (kind == Array && buffer == id && pointer == ptr && layout == key)
      return true;
    kind = Array;
    buffer = id;
    pointer = ptr;
    layout = key;
    return false;
  }

  bool ReuseFixed(const float* src) {
    if (kind == Fixed && !__builtin_memcmp(value, src, sizeof(value))) return true;
    kind = Fixed;
    __builtin_memcpy(value, src, sizeof(value));
    return false;
  }
};

// The address alone cannot identify immutable data in the guest's linear heap.
struct VertexSnapshot {
  std::vector<std::uint8_t> bytes;
  std::uint32_t frame = 0;

  enum class Use { Client, Upload, Reuse };

  bool Matches(const std::uint8_t* data, std::uint32_t size) const {
    if (bytes.size() != size) return false;
    const auto* copy = bytes.data();
    if ((reinterpret_cast<std::uintptr_t>(copy) |
         reinterpret_cast<std::uintptr_t>(data)) & 3) {
      return std::memcmp(copy, data, size) == 0;
    }
    // The SDK memcmp walks a byte at a time, including on aligned inputs.
    while (size >= 16) {
      std::uint32_t a[4], b[4];
      __builtin_memcpy(a, __builtin_assume_aligned(copy, 4), sizeof(a));
      __builtin_memcpy(b, __builtin_assume_aligned(data, 4), sizeof(b));
      if ((a[0] ^ b[0]) | (a[1] ^ b[1]) | (a[2] ^ b[2]) | (a[3] ^ b[3])) {
        return false;
      }
      data += 16;
      copy += 16;
      size -= 16;
    }
    return !size || std::memcmp(copy, data, size) == 0;
  }

  Use Observe(const std::uint8_t* data, std::uint32_t size,
              std::uint32_t now, bool uploaded) {
    const bool next_frame = frame != now;
    frame = now;
    if (Matches(data, size)) {
      if (uploaded) return Use::Reuse;
      return next_frame ? Use::Upload : Use::Client;
    }
    bytes.assign(data, data + size);
    return Use::Client;
  }
};

inline std::uint32_t MaxIndex(const std::uint8_t* data, std::uint32_t count,
                              bool shorts) {
  std::uint32_t max = 0;
#if defined(__arm__) && defined(__ARM_FEATURE_SIMD32) && !defined(__thumb__)
  // ARMv6 GE flags select the larger unsigned index in each lane.
  if (!(reinterpret_cast<std::uintptr_t>(data) & 3)) {
    std::uint32_t lanes = 0;
    const auto step = shorts ? 2u : 4u;
    while (count >= step) {
      std::uint32_t word, tmp;
      __builtin_memcpy(&word, __builtin_assume_aligned(data, 4), 4);
      if (shorts) {
        asm("usub16 %0, %1, %2\n\tsel %1, %1, %2"
            : "=&r"(tmp), "+r"(lanes) : "r"(word) : "cc");
      } else {
        asm("usub8 %0, %1, %2\n\tsel %1, %1, %2"
            : "=&r"(tmp), "+r"(lanes) : "r"(word) : "cc");
      }
      data += 4;
      count -= step;
    }
    const unsigned bits = shorts ? 16 : 8;
    for (; lanes; lanes >>= bits) {
      const auto v = lanes & ((1u << bits) - 1);
      if (v > max) max = v;
    }
  }
#endif
  for (std::uint32_t i = 0; i < count; ++i) {
    std::uint16_t value;
    if (shorts) {
      __builtin_memcpy(&value, data + 2 * i, 2);
    } else {
      value = data[i];
    }
    if (value > max) max = value;
  }
  return max;
}

// A stale maximum could expose a shorter vertex stream to a larger index.
// Always compare the entire index range, even if no flush was reported.
struct IndexSnapshot {
  VertexSnapshot snapshot;
  std::uint32_t maximum = 0;
  bool shorts = false;

  bool Update(const std::uint8_t* data, std::uint32_t count, bool wide,
              std::uint32_t frame) {
    const auto size = count * (wide ? 2u : 1u);
    snapshot.frame = frame;
    if (shorts == wide && snapshot.Matches(data, size)) return true;
    shorts = wide;
    snapshot.bytes.assign(data, data + size);
    maximum = MaxIndex(snapshot.bytes.data(), count, wide);
    return false;
  }
};

}  // namespace oot3d::gpu
