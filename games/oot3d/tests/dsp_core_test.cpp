// Host checks of the DSP core against the shared memory contract; built and
// run by test_dsp_core.py.
#include "audio/dsp_core.h"

#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include <cmath>

#include "audio/output_ring.h"
#include "audio/volume.h"
#include "dsp_fuzz.h"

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

void ReportUnsupported(const char*, uint32_t) {
  ++gUnsupported;
}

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
  Core core(Read, ReportUnsupported);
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
  Core core(Read, ReportUnsupported);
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
void TestAdpcm(int length) {
  Regions regions;
  Core core(Read, ReportUnsupported);
  core.Reset();
  uint8_t* data = gArena.data() + 0x10000;
  const int16_t coefficients[16] = {0, 0, 2048, 0, 4096, -2048, 1000, 500,
                                    -300, 200, 3000, -1500, 100, 100, 0, 1024};
  for (int f = 0; f < (length + 13) / 14; ++f) {
    data[f * 8] = static_cast<uint8_t>(((f * 3 + 1) & 7) << 4 | (f % 4 + 2));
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
  PutDsp32(s, 176, length);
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
  for (int n = 0; n < length; ++n) {
    const int slot = (n + 1) % kFrameSamples;
    if (!slot) {
      regions.Next();
      core.Tick(regions.r[0].data(), regions.r[1].data(), out);
    }
    const uint8_t* frame = data + n / 14 * 8;
    const int i = n % 14;
    int nibble = i & 1 ? frame[1 + i / 2] & 0xF : frame[1 + i / 2] >> 4;
    nibble = nibble >= 8 ? nibble - 16 : nibble;
    const int index = (frame[0] >> 4) & 7;
    const int16_t expect = Reference(nibble, 1 << (frame[0] & 0xF), coefficients[index * 2],
                                     coefficients[index * 2 + 1], yn);
    // Interpolation "none" holds x0, so the output trails by one sample.
    CHECK(out[slot][0] == out[slot][1]);
    CHECK(std::abs(out[slot][0] - expect) <= 1);
  }
  CHECK(out[kFrameSamples - 1][0] == 0);
}

// With master volume left at zero, nothing is audible.
void TestMasterVolumeDefault() {
  Regions regions;
  Core core(Read, ReportUnsupported);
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

static void TestOutputRing() {
  assert(Interpolate(-32768, 32767, 0) == -32768);
  assert(Interpolate(-32768, 32767, kUnit / 2) == 0);
  assert(Interpolate(-32768, 32767, kUnit / 4) == -16384);
  assert(Interpolate(32767, -32768, kUnit / 4) == 16383);
  static int16_t input[5000][2];
  for (auto& frame : input) {
    frame[0] = 120;
    frame[1] = 80;
  }
  {
    Ring ring;
    int16_t out[4096] = {};
    ring.Push(input, 5000);
    ring.Push(input, 5000);
    ring.Push(input, 5000);
    ring.Push(input, 5000);
    ring.Push(input, 5000);
    assert(ring.Ahead());
    ring.Render(out, 1, 1.0);
    assert(!ring.Ahead() && !ring.Overruns() && !ring.Underruns());
  }
  {
    Ring ring;
    int16_t out[8192] = {};
    const double ratio = 32728. / 32000;
    assert(!ring.Missing(4096, ratio));
    assert(Ring::RefillTarget(16384, 2.0) < kRingFrames);
    ring.Push(input, 5000);
    ring.Push(input, 5000);
    for (int n = 0; n < 24; ++n) {
      const auto missing = ring.Missing(4096, ratio);
      // One missed refill must not silence the next request.
      assert(missing <= 8384);
      if (n == 1) {
        assert(missing && ring.Fill() > 4192);
        ring.Render(out, 2, ratio);
        assert(!ring.Underruns());
        continue;
      }
      if (missing) {
        for (unsigned i = 0; i < missing; i += 160) {
          ring.Push(input, 160);
        }
      }
      ring.Render(out, 2, ratio);
      assert(!ring.Underruns() && !ring.Overruns());
      assert(out[0] == 120 && out[8191] == 80);
    }
  }
  for (unsigned count = 4500; count < 4600; ++count) {
    Ring ring;
    int16_t out[128] = {1};
    ring.Push(input, 100);
    ring.Render(out, 1, 32728.0 / 16000);
    assert(out[0] == 0 && ring.Fill() == 100 && ring.Priming() == 1);
    ring.Push(input, count);
    for (int i = 0; i < 20 && !ring.Underruns(); ++i) {
      ring.Render(out, 1, 32728.0 / 16000);
      assert(ring.Fill() <= 100 + count);
      if (!i) {
        assert(out[0] == 100);
      }
    }
    assert(ring.Underruns() == 1 && out[127] == 0);
    assert(ring.Missing(64, 1.) >= 64);
    ring.Push(input, 500);
    ring.Render(out, 2, 1.0);
    assert(out[0] == 0 && out[1] == 0 && ring.Priming() == 1);
    assert(out[126] == 118 && out[127] == 78 && !ring.Missing(64, 1.0));
  }
}

static void TestVolumeKeys() {
  Volume v;
  CHECK(v.Level() == 2 && v.Indicator(0) == -1);
  CHECK(Volume::DeviceLevel(v.Level(), 255) == 51);
  CHECK(v.Change(-1, Volume::Remote, 20));
  CHECK(!v.Change(-1, Volume::Window, 42));
  CHECK(v.Level() == 1);
  CHECK(v.Change(-1, Volume::Remote, 50));
  CHECK(v.Change(1, Volume::Window, 80));
  CHECK(v.Change(1, Volume::Remote, 200));
  CHECK(v.Indicator(1599) == 2 && v.Indicator(1600) == -1);
  CHECK(v.Indicator((1u << 25) + 200) == -1);
  v.Focus(false);
  CHECK(!v.Change(-1, Volume::Window, 1700));
  CHECK(!v.Change(-1, Volume::Remote, 1710));
  v.Focus(true);
  for (int i = 0; i < 12; ++i) {
    v.Change(-1, Volume::Remote, 2000 + i);
  }
  CHECK(v.Level() == 0 && Volume::DeviceLevel(0, 255) == 0);
  for (int i = 0; i < 12; ++i) {
    v.Change(1, Volume::Remote, 3000 + i);
  }
  CHECK(v.Level() == 10 && Volume::DeviceLevel(10, 255) == 255);
  CHECK(Volume::DeviceLevel(5, 255) == 128);
  CHECK(v.Change(-1, Volume::Remote, UINT32_MAX - 5));
  CHECK(!v.Change(-1, Volume::Window, 16));
  CHECK(v.Indicator(16) == 9 && v.Indicator(1500) == -1);
}

static void TestResampling() {
  for (unsigned i = 0; i < 64; ++i) {
    const unsigned phase = i * (kUnit / 64);
    for (int n : {-32768, -1000, 1000, 32767}) {
      for (unsigned bank = 0; bank < 3; ++bank) {
        CHECK(Polyphase(n, n, n, n, phase, bank) == n);
      }
    }
    CHECK(std::abs(Polyphase(-6400, 0, 6400, 12800, phase) - int(i * 100)) <=
          2);
  }
  for (unsigned bank = 0; bank < 3; ++bank) {
    CHECK(Polyphase(-8000, 8000, -8000, 8000, 0, bank) ==
          4000 + 2000 * int(bank));
  }
  CHECK(Polyphase(-32768, 32767, 32767, -32768, kUnit / 2) == 32767);
  CHECK(Polyphase(32767, -32768, -32768, 32767, kUnit / 2) == -32768);
  CHECK(SoftClip(0) == 0 && SoftClip(24576) == 24576);
  CHECK(SoftClip(32768) == 30720 && SoftClip(-32768) == -30720);
  CHECK(SoftClip(INT32_MAX) == 32767 && SoftClip(INT32_MIN) == -32768);
  for (int x = -42000; x < 42000; ++x) {
    const int delta = SoftClip(x + 1) - SoftClip(x);
    CHECK(delta >= 0 && delta <= 1);
  }
}

// An impulse in the first aux send, with no direct signal in the main mix.
static void TestEffects(bool reverb) {
  Regions regions;
  Core core(Read, ReportUnsupported);
  core.Reset();
  StereoFrame out;
  auto tick = [&] {
    core.Tick(regions.r[0].data(), regions.r[1].data(), out);
  };
  auto* r = regions.Next();
  auto* cfg = r + kRegionDspConfiguration;
  Put<uint32_t>(cfg, 0, (1u << 16) | (1u << 24) | (1u << (reverb ? 12 : 10)));
  Put<float>(cfg, 4, 1.0f);
  Put<float>(cfg, 8, 1.0f);
  if (reverb) {
    auto* fx = cfg + 84;
    Put<uint16_t>(fx, 2, 1);
    Put<uint16_t>(fx, 6, 2);
    for (int i = 0; i < 5; ++i) {
      Put<uint16_t>(fx, 28 + 2 * i, 1);
    }
    Put<int16_t>(fx, 38, 64);
    Put<int16_t>(fx, 40, 64);
    Put<int16_t>(fx, 42, 64);
    Put<int16_t>(fx, 44, 64);
    Put<int16_t>(fx, 46, 64);
  } else {
    auto* fx = cfg + 44;
    Put<uint16_t>(fx, 2, 1);
    Put<uint16_t>(fx, 6, 2);
    Put<uint16_t>(fx, 12, 1);
    Put<int16_t>(fx, 14, 64);
  }
  auto* s = Source(r, 0);
  Put<float>(s, 20, 1.0f);
  Put<float>(s, 52, 1.0f);
  Put<uint8_t>(s, 56, 0);
  Put<uint8_t>(s, 57, 2);
  Put<uint8_t>(s, 160, 1);
  PutDsp32(s, 172, 0x14000);
  PutDsp32(s, 176, 80);
  Put<int16_t>(gArena.data(), 0x14000, 16000);
  Put<uint16_t>(s, 180, 1 | 1 << 2);
  Put<uint32_t>(s, 0,
                (1u << 16) | (1u << 17) | (1u << 18) | (1u << 26) | (1u << 30));
  tick();
  for (int frame = 0; frame < 4; ++frame) {
    regions.Next();
    tick();
    const int echoes[] = {0, 16000, 8000, 4000};
    const int reflections[] = {0, 8000, -4000, 4000};
    CHECK(out[2][0] == (reverb ? reflections[frame] : echoes[frame]));
    CHECK(out[2][1] == 0);
  }
  core.Reset();
  regions.Next();
  tick();
  CHECK(out[2][0] == 0 && out[2][1] == 0);
}

// Lite mode passes a looping constant through the half-rate mix and the
// half-band upsampler unchanged once the history has filled.
void TestLiteDc() {
  Regions regions;
  Core core(Read, ReportUnsupported);
  core.Reset();
  core.SetLite(true);
  int16_t* samples = reinterpret_cast<int16_t*>(gArena.data() + 0x3000);
  for (int i = 0; i < 64; ++i) {
    samples[i] = 12000;
  }
  uint8_t* region = regions.Next();
  ConfigureUnity(region, 5);
  uint8_t* s = Source(region, 5);
  Put<float>(s, 52, 0.75f);
  Put<uint8_t>(s, 160, 1);
  PutDsp32(s, 172, 0x3000);
  PutDsp32(s, 176, 64);
  Put<uint16_t>(s, 180, 1 | 1 << 2);
  Put<uint16_t>(s, 188, 2);  // looping
  Put<uint32_t>(s, 0, (1u << 0) | (1u << 1) | (1u << 16) | (1u << 17) | (1u << 18) |
                          (1u << 25) | (1u << 30));
  StereoFrame out;
  for (int frame = 0; frame < 4; ++frame) {
    core.Tick(regions.r[0].data(), regions.r[1].data(), out);
    regions.Next();
  }
  for (auto& sample : out) {
    CHECK(sample[0] == 12000 && sample[1] == 12000);
  }
}

// Pins the mixer output bit for bit across optimizations.
void TestRandomGolden() {
  static uint8_t regions[2][kRegionSize];
  Core core(Read, ReportUnsupported);
  static const uint64_t kGolden[] = {0x8589d4ca5b706bd7ull, 0x1aed60aaa836b44eull, 0x630b3c0f46bd74c0ull,
                                     0xb9ad1381c768a6c2ull, 0x5f7ff9c63bcb8b11ull, 0x80b3270666fe9df7ull};
  for (uint64_t seed = 0; seed < 6; ++seed) {
    const uint64_t h = dsp_fuzz::RandomRun(core, gArena.data(), regions, seed, 700, nullptr);
    if (h != kGolden[seed]) {
      std::fprintf(stderr, "random run %llu: 0x%016llxull\n",
                   static_cast<unsigned long long>(seed), static_cast<unsigned long long>(h));
      ++gFailures;
    }
  }
}

int main() {
  TestRandomGolden();
  gUnsupported = 0;
  TestVolumeKeys();
  TestResampling();
  TestEffects(false);
  TestEffects(true);
  CHECK(!gUnsupported);
  TestOutputRing();
  TestPcm16Embedded();
  TestQueue();
  TestAdpcm(56);
  TestAdpcm(377);  // Two full blocks, then a partial tail.
  TestMasterVolumeDefault();
  TestLiteDc();
  gUnsupported = 0;
  if (gFailures) {
    std::fprintf(stderr, "%d failures\n", gFailures);
    return 1;
  }
  std::puts("dsp_core_test: ok");
  return 0;
}
