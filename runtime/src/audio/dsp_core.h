// The audio work of the 3DS DSP firmware, run once per audio frame on the
// shared memory regions the application writes (dsp::DSP, SPEC M4 task 1).
// Region layout and semantics follow the HLE DSP of Citra/Azahar; no Symbian
// dependency, so tests build it on the host.
#pragma once

#include <cstddef>
#include <cstdint>

namespace oot3d::audio {

inline constexpr int kSampleRate = 32728;  // Hz
inline constexpr std::size_t kFrameSamples = 160;
inline constexpr std::size_t kSources = 24;

// Byte offsets inside a shared memory region (0x50000 and 0x70000 in DSP RAM).
inline constexpr std::uint32_t kRegionDspStatus = 0x0800;
inline constexpr std::uint32_t kRegionFinalSamples = 0x0A80;
inline constexpr std::uint32_t kRegionSourceStatuses = 0x0D00;
inline constexpr std::uint32_t kRegionDspConfiguration = 0x2860;
inline constexpr std::uint32_t kRegionIntermediateMix = 0x2924;
inline constexpr std::uint32_t kRegionSourceConfigurations = 0x3D24;
inline constexpr std::uint32_t kRegionAdpcmCoefficients = 0x4F24;
inline constexpr std::uint32_t kRegionFrameCounter = 0x7FFE;
inline constexpr std::uint32_t kRegionSize = 0x8000;

// Maps a DSP DMA physical address range to host memory; never returns null.
using PhysicalReader = const std::uint8_t* (*)(std::uint32_t paddr, std::uint32_t size);

// Reports a feature the core does not render, once per kind.
using Unsupported = void (*)(const char* what, std::uint32_t value);

using StereoFrame = std::int16_t[kFrameSamples][2];

class Core {
 public:
  Core(PhysicalReader read, Unsupported unsupported);
  ~Core();
  Core(const Core&) = delete;
  Core& operator=(const Core&) = delete;

  // Clears every source and the mixer, as the firmware does on initialize.
  void Reset();

  // Runs one audio frame. region0/region1 are the two shared memory regions;
  // the one with the newer frame counter is read and the other is written.
  // The final mix is also returned in out.
  void Tick(std::uint8_t* region0, std::uint8_t* region1, StereoFrame out);

  // Mix at half the DSP rate and interpolate the final output back up.
  // Buffer positions and statuses stay exact; the sound loses its top octave.
  void SetLite(bool lite);

 private:
  struct Impl;
  Impl* impl_;
};

}  // namespace oot3d::audio
