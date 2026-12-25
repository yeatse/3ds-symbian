#pragma once

#include <cstdint>
#include <cstring>
#include <vector>

#include "native_heap.h"

namespace sm3dl::gpu {

constexpr bool CacheIndexRange(std::uintptr_t addr, std::uint32_t count,
                               bool shorts) {
  return count >= 128 && count <= 65536 &&
         !(addr & (shorts ? 1u : 3u));
}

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

  // The SDK's memcmp goes byte by byte.
  static bool SameVector(const float* a, const float* b) {
    std::uint32_t x[4], y[4];
    __builtin_memcpy(x, a, sizeof(x));
    __builtin_memcpy(y, b, sizeof(y));
    return !((x[0] ^ y[0]) | (x[1] ^ y[1]) | (x[2] ^ y[2]) | (x[3] ^ y[3]));
  }

  bool ReuseFixed(const float* src) {
    if (kind == Fixed && SameVector(value, src)) return true;
    kind = Fixed;
    __builtin_memcpy(value, src, sizeof(value));
    return false;
  }
};

// EqualRange prefetch: distance in bytes, and how much of the start of both
// ranges to request up front.
inline constexpr std::uint32_t kComparePrefetch = 320;
inline constexpr std::uint32_t kCompareWarm = 160;

// The address alone cannot identify immutable data in the guest's linear heap.
struct VertexSnapshot {
  std::vector<std::uint8_t, NativeAllocator<std::uint8_t>> bytes;
  std::uint32_t frame = 0;
  bool changed = false;  // the last Observe found different bytes of the same size

  enum class Use { Client, Upload, Reuse };

  // Join aligned little-endian loads without reading beyond either range.
  template <unsigned Head>
  static bool MatchShifted(const std::uint8_t* copy, const std::uint8_t* data,
                           std::uint32_t size) {
    if (size < Head + 16) return std::memcmp(copy, data, size) == 0;
    std::uint32_t carry = 0;
    __builtin_memcpy(&carry, data, Head);
    do {
      if (size >= kComparePrefetch + 32) {
        __builtin_prefetch(copy + kComparePrefetch, 0, 0);
        __builtin_prefetch(data + kComparePrefetch, 0, 0);
      }
      std::uint32_t diff = 0;
      for (unsigned off = 0; off < 16; off += 4) {
        std::uint32_t next, word;
        __builtin_memcpy(&next, __builtin_assume_aligned(data + Head + off, 4), 4);
        __builtin_memcpy(&word, __builtin_assume_aligned(copy + off, 4), 4);
        diff |= (carry | (next << (8 * Head))) ^ word;
        carry = next >> (32 - 8 * Head);
      }
      if (diff) return false;
      copy += 16;
      data += 16;
      size -= 16;
    } while (size >= Head + 16);
    return std::memcmp(copy, data, size) == 0;
  }

  bool Matches(const std::uint8_t* data, std::uint32_t size) const {
    return bytes.size() == size && EqualRange(bytes.data(), data, size);
  }

  static bool EqualRange(const std::uint8_t* copy, const std::uint8_t* data,
                         std::uint32_t size) {
    if (!size) return true;
    // Both ranges are usually cold: start the first lines together.
    for (std::uint32_t off = 32; off < kCompareWarm && off < size; off += 32) {
      __builtin_prefetch(copy + off, 0, 0);
      __builtin_prefetch(data + off, 0, 0);
    }
    if (reinterpret_cast<std::uintptr_t>(copy) & 3)
      return std::memcmp(copy, data, size) == 0;
    switch (reinterpret_cast<std::uintptr_t>(data) & 3) {
      case 1: return MatchShifted<3>(copy, data, size);
      case 2: return MatchShifted<2>(copy, data, size);
      case 3: return MatchShifted<1>(copy, data, size);
    }
    while (size >= 32) {
      if (size >= kComparePrefetch + 32) {
        __builtin_prefetch(copy + kComparePrefetch, 0, 0);
        __builtin_prefetch(data + kComparePrefetch, 0, 0);
      }
#if defined(__arm__) && !defined(__thumb__)
      int diff;
      asm volatile(
          "ldmia %[x]!,{r0-r3}\n\t"
          "ldmia %[y]!,{r4-r7}\n\t"
          "cmp r0,r4\n\tcmpeq r1,r5\n\tcmpeq r2,r6\n\tcmpeq r3,r7\n\t"
          "ldmia %[x]!,{r0-r3}\n\t"
          "ldmia %[y]!,{r4-r7}\n\t"
          "cmpeq r0,r4\n\tcmpeq r1,r5\n\tcmpeq r2,r6\n\tcmpeq r3,r7\n\t"
          "moveq %[diff],#0\n\tmovne %[diff],#1"
          : [x] "+&r"(copy), [y] "+&r"(data), [diff] "=&r"(diff)
          :
          : "r0", "r1", "r2", "r3", "r4", "r5", "r6", "r7", "cc", "memory");
      if (diff) {
        return false;
      }
#else
      std::uint32_t diff = 0;
      for (std::uint32_t off = 0; off < 32; off += 8) {
        std::uint32_t a[2], b[2];
        __builtin_memcpy(a, __builtin_assume_aligned(copy + off, 4), 8);
        __builtin_memcpy(b, __builtin_assume_aligned(data + off, 4), 8);
        diff |= (a[0] ^ b[0]) | (a[1] ^ b[1]);
        __asm__ volatile("" : "+r"(diff));
      }
      if (diff) return false;
      data += 32;
      copy += 32;
#endif
      size -= 32;
    }
    while (size >= 4) {
      std::uint32_t a, b;
      __builtin_memcpy(&a, __builtin_assume_aligned(copy, 4), 4);
      __builtin_memcpy(&b, __builtin_assume_aligned(data, 4), 4);
      if (a != b) return false;
      data += 4;
      copy += 4;
      size -= 4;
    }
    while (size) {
      if (*copy++ != *data++) return false;
      --size;
    }
    return true;
  }

  Use Observe(const std::uint8_t* data, std::uint32_t size,
                  std::uint32_t now, bool uploaded) {
    const bool next_frame = frame != now;
    frame = now;
    changed = false;
    if (Matches(data, size)) {
      if (uploaded) return Use::Reuse;
      return next_frame ? Use::Upload : Use::Client;
    }
    changed = bytes.size() == size;
    bytes.assign(data, data + size);
    return Use::Client;
  }
};

inline std::uint32_t MaxIndex(const std::uint8_t* data, std::uint32_t count,
                                  bool shorts) {
  if (!count) return 0;
  std::uint32_t max = 0;
  if (shorts) {
    if (!(reinterpret_cast<std::uintptr_t>(data) & 1)) {
      if (reinterpret_cast<std::uintptr_t>(data) & 2) {
        std::uint16_t value;
        __builtin_memcpy(&value, data, 2);
        max = value;
        data += 2;
        --count;
      }
#if defined(__arm__) && defined(__ARM_FEATURE_SIMD32) && !defined(__thumb__)
      if (count >= 2) {
        std::uint32_t lanes0 = 0, lanes1 = 0;
        while (count >= 16) {
          if (count >= 80) __builtin_prefetch(data + 128, 0, 0);
          std::uint32_t tmp, a[4], b[4];
          __builtin_memcpy(a, __builtin_assume_aligned(data, 4), sizeof(a));
          asm("usub16 %0, %1, %3\n\tsel %1, %1, %3\n\t"
              "usub16 %0, %2, %4\n\tsel %2, %2, %4\n\t"
              "usub16 %0, %1, %5\n\tsel %1, %1, %5\n\t"
              "usub16 %0, %2, %6\n\tsel %2, %2, %6"
              : "=&r"(tmp), "+r"(lanes0), "+r"(lanes1)
              : "r"(a[0]), "r"(a[1]), "r"(a[2]), "r"(a[3])
              : "cc");
          __builtin_memcpy(b, __builtin_assume_aligned(data + 16, 4), sizeof(b));
          asm("usub16 %0, %1, %3\n\tsel %1, %1, %3\n\t"
              "usub16 %0, %2, %4\n\tsel %2, %2, %4\n\t"
              "usub16 %0, %1, %5\n\tsel %1, %1, %5\n\t"
              "usub16 %0, %2, %6\n\tsel %2, %2, %6"
              : "=&r"(tmp), "+r"(lanes0), "+r"(lanes1)
              : "r"(b[0]), "r"(b[1]), "r"(b[2]), "r"(b[3])
              : "cc");
          data += 32;
          count -= 16;
        }
        while (count >= 2) {
          std::uint32_t word, tmp;
          __builtin_memcpy(&word, __builtin_assume_aligned(data, 4), 4);
          asm("usub16 %0, %1, %2\n\tsel %1, %1, %2"
              : "=&r"(tmp), "+r"(lanes0)
              : "r"(word)
              : "cc");
          data += 4;
          count -= 2;
        }
        std::uint32_t tmp;
        asm("usub16 %0, %1, %2\n\tsel %1, %1, %2"
            : "=&r"(tmp), "+r"(lanes0)
            : "r"(lanes1)
            : "cc");
        const std::uint32_t lo = lanes0 & 0xFFFFu;
        const std::uint32_t hi = lanes0 >> 16;
        if (lo > max) max = lo;
        if (hi > max) max = hi;
      }
#endif
    }
    for (std::uint32_t i = 0; i < count; ++i) {
      std::uint16_t value;
      __builtin_memcpy(&value, data + 2 * i, 2);
      if (value > max) max = value;
    }
    return max;
  }

  while (count && (reinterpret_cast<std::uintptr_t>(data) & 3)) {
    if (*data > max) max = *data;
    ++data;
    --count;
  }
#if defined(__arm__) && defined(__ARM_FEATURE_SIMD32) && !defined(__thumb__)
  if (count >= 4) {
    std::uint32_t lanes0 = 0, lanes1 = 0;
    while (count >= 32) {
      if (count >= 160) __builtin_prefetch(data + 128, 0, 0);
      std::uint32_t tmp, a[4], b[4];
      __builtin_memcpy(a, __builtin_assume_aligned(data, 4), sizeof(a));
      asm("usub8 %0, %1, %3\n\tsel %1, %1, %3\n\t"
          "usub8 %0, %2, %4\n\tsel %2, %2, %4\n\t"
          "usub8 %0, %1, %5\n\tsel %1, %1, %5\n\t"
          "usub8 %0, %2, %6\n\tsel %2, %2, %6"
          : "=&r"(tmp), "+r"(lanes0), "+r"(lanes1)
          : "r"(a[0]), "r"(a[1]), "r"(a[2]), "r"(a[3])
          : "cc");
      __builtin_memcpy(b, __builtin_assume_aligned(data + 16, 4), sizeof(b));
      asm("usub8 %0, %1, %3\n\tsel %1, %1, %3\n\t"
          "usub8 %0, %2, %4\n\tsel %2, %2, %4\n\t"
          "usub8 %0, %1, %5\n\tsel %1, %1, %5\n\t"
          "usub8 %0, %2, %6\n\tsel %2, %2, %6"
          : "=&r"(tmp), "+r"(lanes0), "+r"(lanes1)
          : "r"(b[0]), "r"(b[1]), "r"(b[2]), "r"(b[3])
          : "cc");
      data += 32;
      count -= 32;
    }
    while (count >= 4) {
      std::uint32_t word, tmp;
      __builtin_memcpy(&word, __builtin_assume_aligned(data, 4), 4);
      asm("usub8 %0, %1, %2\n\tsel %1, %1, %2"
          : "=&r"(tmp), "+r"(lanes0)
          : "r"(word)
          : "cc");
      data += 4;
      count -= 4;
    }
    std::uint32_t tmp;
    asm("usub8 %0, %1, %2\n\tsel %1, %1, %2"
        : "=&r"(tmp), "+r"(lanes0)
        : "r"(lanes1)
        : "cc");
    for (; lanes0; lanes0 >>= 8) {
      const std::uint32_t v = lanes0 & 0xFFu;
      if (v > max) max = v;
    }
  }
#endif
  for (std::uint32_t i = 0; i < count; ++i) {
    if (data[i] > max) max = data[i];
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

}  // namespace sm3dl::gpu
