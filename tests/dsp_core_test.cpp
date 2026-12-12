// Host checks of the DSP core against the shared memory contract; built and
// run by test_dsp_core.py.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "audio/dsp_core.h"

using namespace oot3d::audio;

namespace {

std::vector<uint8_t> gArena(1 << 20);

const uint8_t* Read(uint32_t paddr, uint32_t size) {
  if (paddr + size > gArena.size()) {
    std::fprintf(stderr, "read outside the arena 0x%x+0x%x\n", paddr, size);
    std::exit(1);
  }
  return gArena.data() + paddr;
}

int gUnsupported = 0;
void Unsupported(const char*, uint32_t) { ++gUnsupported; }

int gFailures = 0;
#define CHECK(cond)                                              \
  do {                                                           \
    if (!(cond)) {                                               \
      std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #cond); \
      ++gFailures;                                               \
    }                                                            \
  } while (0)

struct Regions {
  std::vector<uint8_t> r[2] = {std::vector<uint8_t>(kRegionSize),
                               std::vector<uint8_t>(kRegionSize)};
  uint16_t counter = 0;

  // The application writes the region the DSP will read next.
  uint8_t* Next() {
    ++counter;
    uint8_t* region = r[counter & 1].data();
    std::memcpy(region + kRegionFrameCounter, &counter, 2);
    return region;
  }
  uint8_t* Last() { return r[counter & 1].data(); }
  uint8_t* Other() { return r[(counter & 1) ^ 1].data(); }
};

template <typename T>
void Put(uint8_t* p, uint32_t offset, T value) {
  std::memcpy(p + offset, &value, sizeof(T));
}

template <typename T>
T Get(const uint8_t* p, uint32_t offset) {
  T value;
  std::memcpy(&value, p + offset, sizeof(T));
  return value;
}

void PutDsp32(uint8_t* p, uint32_t offset, uint32_t value) {
  Put<uint16_t>(p, offset, value >> 16);
  Put<uint16_t>(p, offset + 2, static_cast<uint16_t>(value));
}

uint32_t GetDsp32(const uint8_t* p, uint32_t offset) {
  return uint32_t{Get<uint16_t>(p, offset)} << 16 | Get<uint16_t>(p, offset + 2);
}

uint8_t* Source(uint8_t* region, int i) { return region + kRegionSourceConfigurations + i * 0xC0; }
const uint8_t* Status(const uint8_t* region, int i) { return region + kRegionSourceStatuses + i * 12; }

// Master volume 1.0 and gain 1.0 on the front of mix 0.
void ConfigureUnity(uint8_t* region, int source) {
  uint8_t* dsp = region + kRegionDspConfiguration;
  Put<uint32_t>(dsp, 0, 1u << 16);
  Put<float>(dsp, 4, 1.0f);
  uint8_t* s = Source(region, source);
  Put<float>(s, 4, 1.0f);
  Put<float>(s, 8, 1.0f);
}

// A 400-sample mono PCM16 embedded buffer plays back one sample late
// (linear interpolation starts from silence) and then reports completion.
void TestPcm16Embedded() {
  Regions regions;
  Core core(Read, Unsupported);
  core.Reset();
  int16_t* samples = reinterpret_cast<int16_t*>(gArena.data() + 0x1000);
  for (int i = 0; i < 400; ++i) {
    samples[i] = static_cast<int16_t>(i * 50 - 10000);
  }
  uint8_t* region = regions.Next();
  ConfigureUnity(region, 3);
  uint8_t* s = Source(region, 3);
  Put<float>(s, 52, 1.0f);
  Put<uint8_t>(s, 56, 1);  // linear
  Put<uint8_t>(s, 160, 1);
  PutDsp32(s, 172, 0x1000);
  PutDsp32(s, 176, 400);
  Put<uint16_t>(s, 180, 1 | 1 << 2);  // mono PCM16
  Put<uint16_t>(s, 190, 7);
  Put<uint32_t>(s, 0, (1u << 0) | (1u << 1) | (1u << 16) | (1u << 17) | (1u << 18) |
                          (1u << 25) | (1u << 30));
  StereoFrame out;
  core.Tick(regions.r[0].data(), regions.r[1].data(), out);
  const uint8_t* st = Status(regions.Other(), 3);
  CHECK(st[0] == 1);
  CHECK(Get<uint16_t>(st, 8) == 7);

  std::vector<int16_t> played;
  for (int frame = 0; frame < 3; ++frame) {
    regions.Next();
    core.Tick(regions.r[0].data(), regions.r[1].data(), out);
    for (auto& sample : out) {
      CHECK(sample[0] == sample[1]);
      played.push_back(sample[0]);
    }
    CHECK(std::memcmp(regions.Other() + kRegionFinalSamples, out, sizeof(out)) == 0);
  }
  CHECK(played[0] == 0);
  for (int i = 0; i < 399; ++i) {
    CHECK(std::abs(played[i + 1] - samples[i]) <= 1);
  }
  st = Status(regions.Other(), 3);
  CHECK(st[0] == 0);
  CHECK(st[1] == 1);
  CHECK(Get<uint16_t>(st, 8) == 0);
  CHECK(Get<uint16_t>(st, 10) == 7);
}

// Two queued buffers play in order; statuses report each as it starts.
void TestQueue() {
  Regions regions;
  Core core(Read, Unsupported);
  core.Reset();
  uint8_t* pcm8 = gArena.data() + 0x8000;
  for (int i = 0; i < 200; ++i) {
    pcm8[i] = 0x10;
    pcm8[0x100 + i] = 0xF0;
  }
  uint8_t* region = regions.Next();
  ConfigureUnity(region, 0);
  uint8_t* s = Source(region, 0);
  Put<float>(s, 52, 1.0f);
  Put<uint8_t>(s, 56, 2);  // no interpolation
  Put<uint8_t>(s, 160, 1);
  Put<uint16_t>(s, 180, 1);  // mono PCM8
  for (int b = 0; b < 2; ++b) {
    uint8_t* e = s + 76 + b * 20;
    PutDsp32(e, 0, 0x8000 + b * 0x100);
    PutDsp32(e, 4, 200);
    Put<uint16_t>(e, 16, static_cast<uint16_t>(b + 1));
  }
  Put<uint16_t>(s, 74, 3);
  Put<uint32_t>(s, 0, (1u << 0) | (1u << 1) | (1u << 16) | (1u << 17) | (1u << 18) |
                          (1u << 19) | (1u << 25));
  StereoFrame out;
  core.Tick(regions.r[0].data(), regions.r[1].data(), out);
  const uint8_t* st = Status(regions.Other(), 0);
  CHECK(Get<uint16_t>(st, 8) == 1);
  CHECK(st[1] == 1);
  regions.Next();
  core.Tick(regions.r[0].data(), regions.r[1].data(), out);
  CHECK(out[1][0] == 0x1000);
  regions.Next();
  core.Tick(regions.r[0].data(), regions.r[1].data(), out);
  st = Status(regions.Other(), 0);
  CHECK(Get<uint16_t>(st, 8) == 2);
  CHECK(out[159][0] == static_cast<int16_t>(0xF000));
  CHECK(GetDsp32(st, 4) == 121);
  regions.Next();
  core.Tick(regions.r[0].data(), regions.r[1].data(), out);
  st = Status(regions.Other(), 0);
  CHECK(st[0] == 0);
  CHECK(Get<uint16_t>(st, 10) == 2);
}

int16_t Reference(int nibble, int scale, int c1, int c2, int16_t (&yn)[2]) {
  int v = ((nibble * scale) << 11) + 0x400 + c1 * yn[0] + c2 * yn[1];
  v >>= 11;
  v = v < -32768 ? -32768 : (v > 32767 ? 32767 : v);
  yn[1] = yn[0];
  yn[0] = static_cast<int16_t>(v);
  return yn[0];
}

// ADPCM decodes through the per-source coefficient table and the history
// from the buffer.
void TestAdpcm() {
  Regions regions;
  Core core(Read, Unsupported);
  core.Reset();
  uint8_t* data = gArena.data() + 0x10000;
  const int16_t coefficients[16] = {0, 0, 2048, 0, 4096, -2048, 1000, 500,
                                    -300, 200, 3000, -1500, 100, 100, 0, 1024};
  for (int f = 0; f < 4; ++f) {
    data[f * 8] = static_cast<uint8_t>(((f * 3 + 1) & 7) << 4 | (f + 2));
    for (int i = 1; i < 8; ++i) {
      data[f * 8 + i] = static_cast<uint8_t>(f * 37 + i * 29);
    }
  }
  uint8_t* region = regions.Next();
  ConfigureUnity(region, 5);
  std::memcpy(region + kRegionAdpcmCoefficients + 5 * 32, coefficients, 32);
  uint8_t* s = Source(region, 5);
  Put<float>(s, 52, 1.0f);
  Put<uint8_t>(s, 56, 2);
  Put<uint8_t>(s, 160, 1);
  PutDsp32(s, 172, 0x10000);
  PutDsp32(s, 176, 56);
  Put<uint16_t>(s, 180, 1 | 2 << 2);
  Put<int16_t>(s, 184, 300);
  Put<int16_t>(s, 186, -200);
  Put<uint16_t>(s, 188, 1);
  Put<uint32_t>(s, 0, (1u << 0) | (1u << 1) | (1u << 2) | (1u << 16) | (1u << 17) |
                          (1u << 18) | (1u << 25) | (1u << 30));
  StereoFrame out;
  core.Tick(regions.r[0].data(), regions.r[1].data(), out);
  regions.Next();
  core.Tick(regions.r[0].data(), regions.r[1].data(), out);
  int16_t yn[2] = {300, -200};
  for (int n = 0; n < 56; ++n) {
    const uint8_t* frame = data + n / 14 * 8;
    const int i = n % 14;
    int nibble = i & 1 ? frame[1 + i / 2] & 0xF : frame[1 + i / 2] >> 4;
    nibble = nibble >= 8 ? nibble - 16 : nibble;
    const int index = (frame[0] >> 4) & 7;
    const int16_t expect = Reference(nibble, 1 << (frame[0] & 0xF), coefficients[index * 2],
                                     coefficients[index * 2 + 1], yn);
    // Interpolation "none" holds x0, so the output trails by one sample.
    CHECK(std::abs(out[n + 1][0] - expect) <= 1);
  }
  CHECK(out[100][0] == 0);
}

// With master volume left at zero, nothing is audible.
void TestMasterVolumeDefault() {
  Regions regions;
  Core core(Read, Unsupported);
  core.Reset();
  int16_t* samples = reinterpret_cast<int16_t*>(gArena.data() + 0x20000);
  for (int i = 0; i < 320; ++i) {
    samples[i] = 12345;
  }
  uint8_t* region = regions.Next();
  uint8_t* s = Source(region, 0);
  Put<float>(s, 4, 1.0f);
  Put<float>(s, 52, 1.0f);
  Put<uint8_t>(s, 160, 1);
  PutDsp32(s, 172, 0x20000);
  PutDsp32(s, 176, 320);
  Put<uint16_t>(s, 180, 1 | 1 << 2);
  Put<uint32_t>(s, 0, (1u << 0) | (1u << 1) | (1u << 16) | (1u << 18) | (1u << 25) | (1u << 30));
  StereoFrame out;
  core.Tick(regions.r[0].data(), regions.r[1].data(), out);
  regions.Next();
  core.Tick(regions.r[0].data(), regions.r[1].data(), out);
  for (auto& sample : out) {
    CHECK(sample[0] == 0 && sample[1] == 0);
  }
  // The main mix still reaches the intermediate buffer of the aux path only
  // when a bus is enabled; mix 1 had no gain.
  CHECK(Get<int32_t>(regions.Other() + kRegionIntermediateMix, 0) == 0);
}

}  // namespace

int main() {
  TestPcm16Embedded();
  TestQueue();
  TestAdpcm();
  TestMasterVolumeDefault();
  if (gFailures) {
    std::fprintf(stderr, "%d failures\n", gFailures);
    return 1;
  }
  std::puts("dsp_core_test: ok");
  return 0;
}
