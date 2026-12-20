#pragma once

#include <cstdint>

namespace oot3d::gpu {

// Keep Clang from replacing a multiply and rotate with two multiplies on ARM11.
template <unsigned Shift>
inline uint32_t HashRotate(uint32_t word) {
#if defined(__arm__) && !defined(__thumb__)
  __asm__("ror %0, %1, %2" : "=r"(word) : "r"(word), "I"(32 - Shift));
  return word;
#else
  return (word << Shift) | (word >> (32 - Shift));
#endif
}

// Keep the state before rotation so ARM can fold it into the next EOR.
template <unsigned Shift>
inline uint32_t HashXor(uint32_t state, uint32_t word) {
#if defined(__arm__) && !defined(__thumb__)
  __asm__("eor %0, %1, %0, ror %2" : "+r"(state) : "r"(word), "I"(32 - Shift));
  return state;
#else
  return HashRotate<Shift>(state) ^ word;
#endif
}

// The freestanding SDK emits an external call for each std::memcpy.
template <bool Aligned>
inline uint64_t HashBytes(const uint8_t* data, uint32_t size) {
  if constexpr (Aligned) {
    data = static_cast<const uint8_t*>(__builtin_assume_aligned(data, 4));
  }
  uint32_t h0 = 0x811C9DC5u ^ size;
  uint32_t h1 = 0x9E3779B9u ^ (size << 7);
  h0 = HashRotate<19>(h0);
  h1 = HashRotate<21>(h1);
  uint32_t i = 0;
  auto pair = [&](uint32_t pos) {
    uint32_t w0, w1;
    __builtin_memcpy(&w0, data + pos, 4);
    __builtin_memcpy(&w1, data + pos + 4, 4);
    h0 = HashXor<13>(h0, w0) * 0x01000193u;
    h1 = HashXor<11>(h1, w1) * 0x85EBCA6Bu;
  };
  if constexpr (Aligned) {
    for (; size - i >= 32; i += 32) {
      if (size - i > 128) __builtin_prefetch(data + i + 128, 0, 0);
      pair(i);
      pair(i + 8);
      pair(i + 16);
      pair(i + 24);
    }
  }
  for (; size - i >= 8; i += 8) {
    pair(i);
  }
  h0 = HashRotate<13>(h0);
  h1 = HashRotate<11>(h1);
  if (size - i >= 4) {
    uint32_t w0;
    __builtin_memcpy(&w0, data + i, 4);
    h0 = (h0 ^ w0) * 0x01000193u;
    i += 4;
  }
  for (; i < size; ++i) {
    h1 = (h1 ^ data[i]) * 0x85EBCA6Bu;
    h1 ^= h1 >> 15;
  }
  h0 ^= h1;
  h1 = h1 ^ (h0 * 0xC2B2AE35u);
  const uint64_t result = (static_cast<uint64_t>(h0) << 32) | h1;
  return result ? result : 1;
}

inline uint64_t FastHash(const uint8_t* data, uint32_t size) {
  if (reinterpret_cast<uintptr_t>(data) & 3) {
    return HashBytes<false>(data, size);
  }
  return HashBytes<true>(data, size);
}

}  // namespace oot3d::gpu
