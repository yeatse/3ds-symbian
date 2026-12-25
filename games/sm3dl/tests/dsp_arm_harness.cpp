// Freestanding ARMv6 entry for test_dsp_core.py: runs the random DSP traffic
// of dsp_fuzz.h under Unicorn, with the runtime's own compiler flags.
#include "dsp_fuzz.h"

using namespace sm3dl::audio;

namespace {

alignas(8) uint8_t gArena[dsp_fuzz::kArenaSize];
alignas(8) uint8_t gRegions[2][kRegionSize];
alignas(8) uint8_t gHeap[1 << 20];
uint32_t gHeapUsed;

const uint8_t* Read(uint32_t paddr, uint32_t size) {
  if (paddr + size > dsp_fuzz::kArenaSize) {
    __builtin_trap();
  }
  return gArena + paddr;
}

void Ignore(const char*, uint32_t) {}

}  // namespace

extern "C" {

uint64_t gResult[2];

// Word loops when aligned, like the device's library routines.
void* memcpy(void* d, const void* s, size_t n) {
  auto* dp = static_cast<uint8_t*>(d);
  const auto* sp = static_cast<const uint8_t*>(s);
  if (!((reinterpret_cast<uintptr_t>(dp) | reinterpret_cast<uintptr_t>(sp)) & 3)) {
    for (; n >= 16; n -= 16, dp += 16, sp += 16) {
      auto* dw = reinterpret_cast<uint32_t*>(dp);
      const auto* sw = reinterpret_cast<const uint32_t*>(sp);
      dw[0] = sw[0];
      dw[1] = sw[1];
      dw[2] = sw[2];
      dw[3] = sw[3];
    }
  }
  while (n--) *dp++ = *sp++;
  return d;
}
void* memmove(void* d, const void* s, size_t n) {
  auto* dp = static_cast<uint8_t*>(d);
  const auto* sp = static_cast<const uint8_t*>(s);
  if (dp < sp) {
    while (n--) *dp++ = *sp++;
  } else {
    while (n--) dp[n] = sp[n];
  }
  return d;
}
void* memset(void* d, int c, size_t n) {
  auto* dp = static_cast<uint8_t*>(d);
  if (!(reinterpret_cast<uintptr_t>(dp) & 3)) {
    const uint32_t w = 0x01010101u * static_cast<uint8_t>(c);
    for (; n >= 16; n -= 16, dp += 16) {
      auto* dw = reinterpret_cast<uint32_t*>(dp);
      dw[0] = dw[1] = dw[2] = dw[3] = w;
    }
  }
  while (n--) *dp++ = static_cast<uint8_t>(c);
  return d;
}
int memcmp(const void* a, const void* b, size_t n) {
  const auto* x = static_cast<const uint8_t*>(a);
  const auto* y = static_cast<const uint8_t*>(b);
  for (; n; --n, ++x, ++y) {
    if (*x != *y) return *x - *y;
  }
  return 0;
}
void __aeabi_memcpy(void* d, const void* s, size_t n) { memcpy(d, s, n); }
void __aeabi_memcpy4(void* d, const void* s, size_t n) { memcpy(d, s, n); }
void __aeabi_memcpy8(void* d, const void* s, size_t n) { memcpy(d, s, n); }
void __aeabi_memmove(void* d, const void* s, size_t n) { memmove(d, s, n); }
void __aeabi_memmove4(void* d, const void* s, size_t n) { memmove(d, s, n); }
void __aeabi_memset(void* d, size_t n, int c) { memset(d, c, n); }
void __aeabi_memset4(void* d, size_t n, int c) { memset(d, c, n); }
void __aeabi_memclr(void* d, size_t n) { memset(d, 0, n); }
void __aeabi_memclr4(void* d, size_t n) { memset(d, 0, n); }
void __aeabi_memclr8(void* d, size_t n) { memset(d, 0, n); }

uint64_t __aeabi_uidivmod(uint32_t n, uint32_t d) {
  uint32_t q = 0, r = 0;
  for (int i = 31; i >= 0; --i) {
    r = r << 1 | ((n >> i) & 1);
    if (r >= d) {
      r -= d;
      q |= 1u << i;
    }
  }
  return uint64_t{r} << 32 | q;
}
uint32_t __aeabi_uidiv(uint32_t n, uint32_t d) { return static_cast<uint32_t>(__aeabi_uidivmod(n, d)); }
uint64_t __aeabi_idivmod(int32_t n, int32_t d) {
  const uint64_t u = __aeabi_uidivmod(n < 0 ? -uint32_t(n) : n, d < 0 ? -uint32_t(d) : d);
  uint32_t q = static_cast<uint32_t>(u), r = static_cast<uint32_t>(u >> 32);
  if ((n < 0) != (d < 0)) q = -q;
  if (n < 0) r = -r;
  return uint64_t{r} << 32 | q;
}
int32_t __aeabi_idiv(int32_t n, int32_t d) { return static_cast<int32_t>(__aeabi_idivmod(n, d)); }

float ldexpf(float x, int e) {
  while (e > 0) { x *= 2.0f; --e; }
  while (e < 0) { x *= 0.5f; ++e; }
  return x;
}

void Run(uint32_t seed, uint32_t frames, uint32_t lite);
void Bench(uint32_t frames, uint32_t lite);
}

void* operator new(size_t n) {
  void* p = gHeap + gHeapUsed;
  gHeapUsed += (n + 7) & ~7u;
  if (gHeapUsed > sizeof(gHeap)) __builtin_trap();
  return p;
}
void operator delete(void*) noexcept {}
void operator delete(void*, size_t) noexcept {}

void Run(uint32_t seed, uint32_t frames, uint32_t lite) {
  gHeapUsed = 0;
  Core core(Read, Ignore);
  core.SetLite(lite != 0);
  gResult[0] = dsp_fuzz::RandomRun(core, gArena, gRegions, seed, static_cast<int>(frames), &gResult[1]);
}

// A frame like the ones SM3DL sends in Kokiri Forest: twelve mono ADPCM
// voices with polyphase resampling into the main and the first aux bus, a
// delay on that bus and the second bus handed to the application.
void Bench(uint32_t frames, uint32_t lite) {
  using namespace dsp_fuzz;
  gHeapUsed = 0;
  Core core(Read, Ignore);
  core.SetLite(lite != 0);
  core.Reset();
  Rng rng{12345};
  for (uint32_t i = 0x10000; i < kArenaSize; ++i) {
    gArena[i] = static_cast<uint8_t>(rng.Next());
  }
  __builtin_memset(gRegions, 0, sizeof(gRegions));
  StereoFrame out;
  for (uint16_t counter = 1; counter <= frames; ++counter) {
    uint8_t* region = gRegions[counter & 1];
    __builtin_memcpy(region + kRegionFrameCounter, &counter, 2);
    if (counter == 1) {
      uint8_t* d = region + kRegionDspConfiguration;
      Put<uint32_t>(d, 0, (1u << 16) | (1u << 24) | (1u << 25) | (1u << 9) | (1u << 10) |
                              (1u << 26) | (1u << 27) | (1u << 31));
      Put<float>(d, 4, 1.0f);
      Put<float>(d, 8, 1.0f);
      Put<float>(d, 12, 1.0f);
      Put<uint16_t>(d, 22, 1);
      Put<uint16_t>(d, 24, 1);
      Put<uint16_t>(d, 34, 0x8000);
      Put<uint16_t>(d, 42, 1);
      Put<uint16_t>(d, 44 + 2, 1);
      Put<uint16_t>(d, 44 + 12, 20);
      Put<int16_t>(d, 44 + 14, 40);
      Put<int16_t>(d, 44 + 16, 100);
      Put<int16_t>(d, 44 + 18, 20);
      auto* coefficients = reinterpret_cast<int16_t*>(region + kRegionAdpcmCoefficients);
      for (int k = 0; k < 24 * 16; ++k) {
        coefficients[k] = static_cast<int16_t>(rng.Below(0x1000));
      }
      for (int i = 0; i < 12; ++i) {
        uint8_t* s = Source(region, i);
        Put<float>(s, 4, 0.6f);
        Put<float>(s, 8, 0.6f);
        if (i % 4 != 3) {
          Put<float>(s, 20, 0.3f);
          Put<float>(s, 24, 0.3f);
        }
        Put<float>(s, 52, i % 2 ? 0.5f + 0.04f * i : 1.05f + 0.07f * i);
        Put<uint8_t>(s, 56, 0);
        Put<uint8_t>(s, 57, static_cast<uint8_t>(i % 3));
        Put<uint8_t>(s, 160, 1);
        PutDsp32(s, 172, 0x10000 + 0x4000 * i);
        PutDsp32(s, 176, 24000);
        Put<uint16_t>(s, 180, 1 | 2 << 2);
        Put<uint16_t>(s, 188, 2);
        Put<uint16_t>(s, 190, static_cast<uint16_t>(i + 1));
        Put<uint32_t>(s, 0, (1u << 0) | (1u << 1) | (1u << 2) | (1u << 16) | (1u << 17) |
                                (1u << 18) | (1u << 25) | (1u << 26) | (1u << 30));
      }
    }
    core.Tick(gRegions[0], gRegions[1], out);
  }
}
