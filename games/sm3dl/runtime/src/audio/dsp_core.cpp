#include "audio/dsp_core.h"

#include <array>
#include <cstring>

#include <cmath>

#include "audio/interpolate.h"
#include "native_heap.h"

namespace sm3dl::audio {

namespace {

using std::int16_t;
using std::int32_t;
using std::int64_t;
using std::uint16_t;
using std::uint32_t;
using std::uint8_t;

// 32-bit DSP values keep their high half first (middle-endian to the ARM11).
uint32_t Dsp32(const uint16_t (&v)[2]) { return static_cast<uint32_t>(v[0]) << 16 | v[1]; }

void SetDsp32(uint16_t (&v)[2], uint32_t value) {
  v[0] = static_cast<uint16_t>(value >> 16);
  v[1] = static_cast<uint16_t>(value);
}

struct QueueEntry {
  uint16_t physical_address[2];
  uint16_t length[2];
  uint16_t adpcm_ps;
  int16_t adpcm_yn[2];
  uint8_t adpcm_dirty;
  uint8_t is_looping;
  uint16_t buffer_id;
  uint16_t padding;
};
static_assert(sizeof(QueueEntry) == 20);

struct SourceConfig {
  uint32_t dirty;
  float gain[3][4];
  float rate_multiplier;
  uint8_t interpolation_mode;
  uint8_t polyphase_table;
  uint16_t filters_enabled;
  int16_t simple_b0, simple_a1;
  int16_t biquad_a2, biquad_a1, biquad_b2, biquad_b1, biquad_b0;
  uint16_t buffers_dirty;
  QueueEntry buffers[4];
  uint16_t loop_related[2];
  uint8_t enable;
  uint8_t padding0;
  uint16_t sync_count;
  uint16_t play_position[2];
  uint16_t padding1[2];
  uint16_t physical_address[2];
  uint16_t length[2];
  uint16_t flags1;  // 0-1 mono (1) or stereo (2), 2-3 format, 4 front bypass, 6 surround front
  uint16_t adpcm_ps;
  int16_t adpcm_yn[2];
  uint16_t flags2;  // 0 adpcm_dirty, 1 is_looping
  uint16_t buffer_id;
};
static_assert(sizeof(SourceConfig) == 0xC0);

struct SourceStatus {
  uint8_t is_enabled;
  uint8_t current_buffer_id_dirty;
  uint16_t sync_count;
  uint16_t buffer_position[2];
  uint16_t current_buffer_id;
  uint16_t last_buffer_id;
};
static_assert(sizeof(SourceStatus) == 12);

struct DelayConfig {
  uint16_t dirty, enable, padding, outputs;
  uint16_t work_buffer_address[2];
  uint16_t frame_count;
  int16_t g, a, b;
};
static_assert(sizeof(DelayConfig) == 20);

struct ReverbConfig {
  uint16_t dirty, enable, padding, outputs;
  uint16_t addresses[5][2];
  uint16_t frame_counts[5];
  int16_t early_g, fused_g, all_pass_coef, comb_coef[2], a, b;
};
static_assert(sizeof(ReverbConfig) == 52);

struct DspConfig {
  uint32_t dirty;
  float master_volume;
  float aux_return_volume[2];
  uint16_t output_buffer_count;
  uint16_t padding[2];
  uint16_t output_format;  // 0 mono, 1 stereo, 2 surround
  uint16_t clipping_mode;
  uint16_t headphones_connected;
  uint16_t surround_depth;
  uint16_t surround_speaker_position;
  uint16_t surround_iir_enable;
  uint16_t rear_ratio;
  uint16_t aux_front_bypass[2];
  uint16_t aux_bus_enable[2];
  DelayConfig delay[2];
  ReverbConfig reverb[2];
  uint16_t sync_mode;
};
static_assert(offsetof(DspConfig, delay) == 44);
static_assert(offsetof(DspConfig, sync_mode) == 0xBC);

enum SourceDirty : uint32_t {
  kFormatDirty = 1u << 0,
  kMonoStereoDirty = 1u << 1,
  kAdpcmCoefficientsDirty = 1u << 2,
  kPartialEmbeddedDirty = 1u << 3,
  kPartialReset = 1u << 4,
  kEnableDirty = 1u << 16,
  kInterpolationDirty = 1u << 17,
  kRateDirty = 1u << 18,
  kQueueDirty = 1u << 19,
  kLoopRelatedDirty = 1u << 20,
  kPlayPositionDirty = 1u << 21,
  kFiltersEnabledDirty = 1u << 22,
  kSimpleFilterDirty = 1u << 23,
  kBiquadFilterDirty = 1u << 24,
  kGain0Dirty = 1u << 25,
  kSyncCountDirty = 1u << 28,
  kReset = 1u << 29,
  kEmbeddedDirty = 1u << 30,
};

enum Format : uint32_t { kPcm8 = 0, kPcm16 = 1, kAdpcm = 2 };
enum Interpolation : uint8_t { kPolyphase = 0, kLinear = 1, kNone = 2 };

// The DSP accumulates in 32 bits and wraps.
int32_t Wrap(uint32_t v) { return static_cast<int32_t>(v); }

int16_t Saturate16(int64_t v) {
  return static_cast<int16_t>(v < -32768 ? -32768 : (v > 32767 ? 32767 : v));
}

// ARMv6 DSP instructions where the target has them, with exact C fallbacks
// for the host tests. dsp_arm_run.py checks the ARM side against the host.
#if defined(__ARM_FEATURE_DSP) && defined(__ARM_FEATURE_SIMD32) && !defined(__aarch64__)
#define SM3DL_ARM_DSP 1
#endif

// Signed 16-bit saturation of v >> shift.
template <int shift>
int32_t Sat16(int32_t v) {
#ifdef SM3DL_ARM_DSP
  return __builtin_arm_ssat(v >> shift, 16);
#else
  v >>= shift;
  return v < -32768 ? -32768 : v > 32767 ? 32767 : v;
#endif
}

constexpr uint32_t Pack(int32_t low, int32_t high) {
  return (static_cast<uint32_t>(low) & 0xFFFF) | static_cast<uint32_t>(high) << 16;
}

// acc + low*low + high*high over packed signed halves, wrapping.
int32_t Dot2(uint32_t x, uint32_t y, int32_t acc) {
#ifdef SM3DL_ARM_DSP
  return __builtin_arm_smlad(static_cast<int32_t>(x), static_cast<int32_t>(y), acc);
#else
  const int32_t lo = static_cast<int16_t>(x) * static_cast<int16_t>(y);
  const int32_t hi = static_cast<int16_t>(x >> 16) * static_cast<int16_t>(y >> 16);
  return Wrap(static_cast<uint32_t>(acc) + static_cast<uint32_t>(lo) + static_cast<uint32_t>(hi));
#endif
}

// acc + ((g2 * half) >> 16) for the low or high signed half of pair; with
// g2 = 2 * gain this is the Q15 product (gain * half) >> 15 exactly.
int32_t MulLow(int32_t g2, uint32_t pair, int32_t acc) {
#ifdef SM3DL_ARM_DSP
  return __builtin_arm_smlawb(g2, static_cast<int32_t>(pair), acc);
#else
  return Wrap(static_cast<uint32_t>(acc) +
              static_cast<uint32_t>((int64_t{g2} * static_cast<int16_t>(pair)) >> 16));
#endif
}

int32_t MulHigh(int32_t g2, uint32_t pair, int32_t acc) {
#ifdef SM3DL_ARM_DSP
  return __builtin_arm_smlawt(g2, static_cast<int32_t>(pair), acc);
#else
  return MulLow(g2, pair >> 16, acc);
#endif
}

// Word access to 4-byte aligned sample pairs.
using Word = uint32_t __attribute__((may_alias));


// Adds (gain * sample) >> 15 into plane for n samples (a multiple of 4);
// High picks the upper half of each word.
template <bool High>
void MixWords(int32_t* plane, const Word* words, int32_t g2, uint32_t n) {
  for (uint32_t i = 0; i < n; i += 4, words += 4, plane += 4) {
    const uint32_t a = words[0], b = words[1], c = words[2], d = words[3];
    plane[0] = High ? MulHigh(g2, a, plane[0]) : MulLow(g2, a, plane[0]);
    plane[1] = High ? MulHigh(g2, b, plane[1]) : MulLow(g2, b, plane[1]);
    plane[2] = High ? MulHigh(g2, c, plane[2]) : MulLow(g2, c, plane[2]);
    plane[3] = High ? MulHigh(g2, d, plane[3]) : MulLow(g2, d, plane[3]);
  }
}

// The same for packed consecutive mono samples, two per word.
void MixMono(int32_t* plane, const Word* words, int32_t g2, uint32_t n) {
#if defined(SM3DL_ARM_DSP) && !defined(__thumb__)
  if (!n) {
    return;
  }
  asm volatile(
      "1:\n\t"
      "ldmia %[words]!, {r0,r1}\n\t"
      "ldmia %[plane], {r2,r3,r4,r5}\n\t"
      "smlawb r2, %[gain], r0, r2\n\t"
      "smlawt r3, %[gain], r0, r3\n\t"
      "smlawb r4, %[gain], r1, r4\n\t"
      "smlawt r5, %[gain], r1, r5\n\t"
      "subs %[count], %[count], #4\n\t"
      "stmia %[plane]!, {r2,r3,r4,r5}\n\t"
      "bne 1b"
      : [plane] "+&r"(plane), [words] "+&r"(words), [count] "+&r"(n)
      : [gain] "r"(g2)
      : "r0", "r1", "r2", "r3", "r4", "r5", "cc", "memory");
#else
  for (uint32_t i = 0; i < n; i += 4, words += 2, plane += 4) {
    const uint32_t a = words[0], b = words[1];
    plane[0] = MulLow(g2, a, plane[0]);
    plane[1] = MulHigh(g2, a, plane[1]);
    plane[2] = MulLow(g2, b, plane[2]);
    plane[3] = MulHigh(g2, b, plane[3]);
  }
#endif
}

// The polyphase banks as packed {w0, w1} and {w2, w3} halves.
constexpr auto PackBanks() {
  std::array<std::array<std::array<uint32_t, 2>, 64>, 3> out{};
  for (int b = 0; b < 3; ++b) {
    for (int i = 0; i < 64; ++i) {
      const auto& w = kPhases[b][i];
      out[b][i] = {Pack(w[0], w[1]), Pack(w[2], w[3])};
    }
  }
  return out;
}

constexpr bool WeightsFit16() {
  for (const auto& bank : kPhases) {
    for (const auto& w : bank) {
      for (int v : w) {
        if (v < -32768 || v > 32767) return false;
      }
    }
  }
  return true;
}
static_assert(WeightsFit16());

constexpr auto kPackedPhases = PackBanks();

// Polyphase() of interpolate.h on p[0..3].
int16_t PolyphaseAt(const int16_t* p, uint32_t phase, const std::array<std::array<uint32_t, 2>, 64>& bank) {
  const auto& w = bank[phase >> (kFractionBits - 6)];
  const int32_t acc = Dot2(Pack(p[0], p[1]), w[0], Dot2(Pack(p[2], p[3]), w[1], 8192));
  return static_cast<int16_t>(Sat16<14>(acc));
}

// The same on interleaved stereo pairs, one channel.
int16_t PolyphaseAt2(const int16_t* p, uint32_t phase, const std::array<std::array<uint32_t, 2>, 64>& bank) {
  const auto& w = bank[phase >> (kFractionBits - 6)];
  const int32_t acc = Dot2(Pack(p[0], p[2]), w[0], Dot2(Pack(p[4], p[6]), w[1], 8192));
  return static_cast<int16_t>(Sat16<14>(acc));
}

// Non-negative float to unsigned fixed point, saturated; NaN and negatives are 0.
uint32_t ToFixed(float value, int fraction_bits, uint32_t max) {
  if (!(value > 0.0f)) {
    return 0;
  }
  const float scaled = std::ldexp(value, fraction_bits);
  return scaled >= static_cast<float>(max) ? max : static_cast<uint32_t>(scaled);
}

struct Buffer {
  uint32_t address = 0;
  uint32_t length = 0;
  int16_t yn[2] = {};
  bool adpcm_dirty = false;
  bool looping = false;
  uint16_t id = 0;
  uint32_t play_position = 0;
  bool has_play_position = false;
};

// Channel planes (front L, front R, rear L, rear R), the layout of the
// intermediate mix in shared memory.
using Quad = int32_t[4][kFrameSamples];

// Most input samples a frame decodes in one block: rates up to 4.
inline constexpr uint32_t kMaxInput = 4 * kFrameSamples;

// Per-frame work space shared by all sources, which run one at a time.
struct Scratch {
  alignas(8) int16_t block[2 * (4 + kMaxInput)];
  alignas(8) int16_t mono[kFrameSamples];
  alignas(8) int16_t stereo[kFrameSamples][2];
};

enum class Frame { kSilent, kMono, kStereo };

class Source {
 public:
  void Bind(PhysicalReader read, Unsupported unsupported) {
    read_ = read;
    unsupported_ = unsupported;
  }

  void Reset() {
    const PhysicalReader read = read_;
    const Unsupported unsupported = unsupported_;
    *this = Source();
    Bind(read, unsupported);
  }

  // n output samples per frame: kFrameSamples, or half that in lite mode.
  void Tick(SourceConfig& config, const int16_t* coefficients, Quad* mixes,
            SourceStatus* status, Scratch& scratch, uint32_t n, uint16_t* touched) {
    if (enabled_) {
      Mix(GenerateFrame(scratch, n), scratch, n, mixes, touched);
    }
    ParseConfig(config, coefficients);
    AdvanceBuffers();
    status->is_enabled = enabled_;
    status->current_buffer_id_dirty = buffer_update_;
    buffer_update_ = false;
    status->sync_count = sync_count_;
    SetDsp32(status->buffer_position, has_current_ ? position_ : 0);
    status->current_buffer_id = current_id_;
    status->last_buffer_id = last_id_;
  }

 private:
  void ParseConfig(SourceConfig& config, const int16_t* coefficients) {
    const uint32_t dirty = config.dirty;
    if (!dirty) {
      return;
    }
    if (dirty & kReset) {
      // The current buffer and every parameter survive a reset.
      enabled_ = false;
      ClearHistory();
      current_id_ = 0;
      last_id_ = 0;
      queue_filled_ = 0;
      queue_next_ = 0;
    }
    if (dirty & kPartialReset) {
      queue_filled_ = 0;
      queue_next_ = 0;
    }
    if (dirty & kEnableDirty) {
      enabled_ = config.enable != 0;
    }
    if (dirty & kSyncCountDirty) {
      sync_count_ = config.sync_count;
    }
    if (dirty & kRateDirty) {
      rate_ = ToFixed(config.rate_multiplier, kFractionBits, UINT32_MAX);
    }
    if (dirty & kAdpcmCoefficientsDirty) {
      std::memcpy(coefficients_, coefficients, sizeof(coefficients_));
    }
    for (int mix = 0; mix < 3; ++mix) {
      if (dirty & (kGain0Dirty << mix)) {
        for (int c = 0; c < 4; ++c) {
          gain_[mix][c] = static_cast<uint16_t>(ToFixed(config.gain[mix][c], 15, 0xFFFF));
        }
      }
    }
    if (dirty & kFiltersEnabledDirty) {
      simple_enabled_ = config.filters_enabled & 1;
      biquad_enabled_ = config.filters_enabled & 2;
    }
    if (dirty & kSimpleFilterDirty) {
      simple_b0_ = config.simple_b0;
      simple_a1_ = config.simple_a1;
    }
    if (dirty & kBiquadFilterDirty) {
      biquad_[0] = config.biquad_b0;
      biquad_[1] = config.biquad_b1;
      biquad_[2] = config.biquad_b2;
      biquad_[3] = config.biquad_a1;
      biquad_[4] = config.biquad_a2;
    }
    if (dirty & kInterpolationDirty) {
      interpolation_ = config.interpolation_mode;
      if (interpolation_ == kPolyphase) {
        bank_ = config.polyphase_table;
        if (bank_ > 2) {
          unsupported_("audio polyphase using default bank", bank_);
          bank_ = 2;
        }
      } else if (interpolation_ > kNone) {
        unsupported_("audio unknown interpolation mode", interpolation_);
        interpolation_ = kLinear;
      }
    }
    if (dirty & (kFormatDirty | kEmbeddedDirty)) {
      format_ = (config.flags1 >> 2) & 3;
      Remap();
    }
    if (dirty & (kMonoStereoDirty | kEmbeddedDirty)) {
      stereo_ = (config.flags1 & 3) == 2;
      Remap();
    }
    if ((dirty & kPartialEmbeddedDirty) && config.buffer_id == current_id_) {
      current_.length = Dsp32(config.length);
      current_.looping = config.flags2 & 2;
      Remap();
    }
    if (dirty & kEmbeddedDirty) {
      // Replaces the current buffer and empties the queue; the next queue slot stays.
      embedded_.address = Dsp32(config.physical_address);
      embedded_.length = Dsp32(config.length);
      embedded_.yn[0] = config.adpcm_yn[0];
      embedded_.yn[1] = config.adpcm_yn[1];
      embedded_.adpcm_dirty = config.flags2 & 1;
      embedded_.looping = config.flags2 & 2;
      embedded_.id = config.buffer_id;
      embedded_.has_play_position = dirty & kPlayPositionDirty;
      embedded_.play_position = Dsp32(config.play_position);
      embedded_pending_ = true;
      queue_filled_ = 0;
      surround_front_ = config.flags1 & 0x40;
      if (static_cast<int32_t>(embedded_.length) < 0) {
        unsupported_("audio embedded buffer with negative length", embedded_.length);
        embedded_pending_ = false;
      }
    }
    if ((dirty & kLoopRelatedDirty) && Dsp32(config.loop_related) != 0) {
      unsupported_("audio loop_related", Dsp32(config.loop_related));
    }
    if (dirty & kQueueDirty) {
      for (int i = 0; i < 4; ++i) {
        if (!(config.buffers_dirty & (1u << i))) {
          continue;
        }
        const QueueEntry& e = config.buffers[i];
        Buffer& b = queue_[i];
        b.address = Dsp32(e.physical_address);
        b.length = Dsp32(e.length);
        b.yn[0] = e.adpcm_yn[0];
        b.yn[1] = e.adpcm_yn[1];
        b.adpcm_dirty = e.adpcm_dirty != 0;
        b.looping = e.is_looping != 0;
        b.id = e.buffer_id;
        b.has_play_position = false;
        if (static_cast<int32_t>(b.length) >= 0) {
          queue_filled_ |= static_cast<uint8_t>(1u << i);
        }
      }
      config.buffers_dirty = 0;
    }
    config.dirty = 0;
  }

  void AdvanceBuffers() {
    if (embedded_pending_) {
      Start(embedded_, false);
      return;
    }
    if (!enabled_ || (has_current_ && (current_.looping || position_ < current_.length))) {
      return;
    }
    if (Dequeue()) {
      return;
    }
    enabled_ = false;
    buffer_update_ = true;
    last_id_ = current_id_;
    current_id_ = 0;
    has_current_ = false;
  }

  bool Dequeue() {
    if (!(queue_filled_ & (1u << queue_next_))) {
      return false;
    }
    queue_filled_ &= static_cast<uint8_t>(~(1u << queue_next_));
    const uint8_t slot = queue_next_;
    queue_next_ = (queue_next_ + 1) & 3;
    Start(queue_[slot], true);
    return true;
  }

  void Start(const Buffer& buffer, bool from_queue) {
    if (!from_queue) {
      embedded_pending_ = false;
    }
    // Without a play position the embedded buffer keeps the position reached.
    if (from_queue) {
      position_ = 0;
    } else if (buffer.has_play_position) {
      position_ = buffer.play_position;
      ClearHistory();
    }
    current_ = buffer;
    from_queue_ = from_queue;
    has_current_ = true;
    current_id_ = buffer.id;
    buffer_update_ = from_queue;
    if (buffer.adpcm_dirty) {
      adpcm_[0] = buffer.yn[0];
      adpcm_[1] = buffer.yn[1];
    }
    Remap();
  }

  void RestartLoop() {
    position_ = 0;
    // A queued loop without its own history keeps the decoder history.
    if (format_ != kAdpcm || (from_queue_ && !current_.adpcm_dirty)) {
      return;
    }
    adpcm_[0] = current_.adpcm_dirty ? current_.yn[0] : 0;
    adpcm_[1] = current_.adpcm_dirty ? current_.yn[1] : 0;
  }

  void Remap() {
    data_ = nullptr;
    if (!has_current_ || !current_.length) {
      return;
    }
    const uint32_t channels = stereo_ ? 2 : 1;
    uint32_t bytes;
    switch (format_) {
      case kPcm8:
        bytes = current_.length * channels;
        break;
      case kPcm16:
        bytes = current_.length * channels * 2;
        break;
      case kAdpcm:
        if (stereo_) {
          unsupported_("audio stereo ADPCM played as mono", current_.id);
        }
        bytes = (current_.length + 13) / 14 * 8;
        break;
      default:
        unsupported_("audio sample format", format_);
        has_current_ = false;
        return;
    }
    data_ = read_(current_.address & ~3u, bytes);
  }

  // The next input sample, moving to the next buffer at the end of one.
  bool Next(int16_t* out) {
    for (int guard = 0; guard < 8; ++guard) {
      if (has_current_ && position_ < current_.length) {
        Decode(out);
        ++position_;
        return true;
      }
      if (has_current_ && current_.looping && current_.length) {
        RestartLoop();
        continue;
      }
      if (!Dequeue()) {
        return false;
      }
    }
    return false;
  }

  void Decode(int16_t* out) {
    const uint32_t i = position_;
    switch (format_) {
      case kPcm8:
        if (stereo_) {
          out[0] = static_cast<int16_t>(data_[2 * i] << 8);
          out[1] = static_cast<int16_t>(data_[2 * i + 1] << 8);
        } else {
          out[0] = out[1] = static_cast<int16_t>(data_[i] << 8);
        }
        return;
      case kPcm16:
        if (stereo_) {
          __builtin_memcpy(out, data_ + 4 * i, 4);
        } else {
          __builtin_memcpy(out, data_ + 2 * i, 2);
          out[1] = out[0];
        }
        return;
      default: {
        // 8-byte frames: a predictor/scale header, then 14 four-bit samples.
        const uint8_t* frame = data_ + i / 14 * 8;
        const uint32_t n = i % 14;
        const int scale = 1 << (frame[0] & 0xF);
        const int index = (frame[0] >> 4) & 7;
        const uint8_t byte = frame[1 + n / 2];
        int nibble = n & 1 ? byte & 0xF : byte >> 4;
        nibble = nibble >= 8 ? nibble - 16 : nibble;
        const int value = Wrap(static_cast<uint32_t>((nibble * scale) << 11) + 0x400 +
                               static_cast<uint32_t>(coefficients_[2 * index] * adpcm_[0]) +
                               static_cast<uint32_t>(coefficients_[2 * index + 1] * adpcm_[1]));
        const int16_t sample = Saturate16(value >> 11);
        adpcm_[1] = adpcm_[0];
        adpcm_[0] = sample;
        out[0] = out[1] = sample;
        return;
      }
    }
  }

  void ClearHistory() {
    std::memset(past_, 0, sizeof(past_));
    std::memset(x0_, 0, sizeof(x0_));
    std::memset(x1_, 0, sizeof(x1_));
    fraction_ = 0;
    primed_ = false;
  }

  // Decodes n samples of the current buffer from position_, which has them.
  // A stereo layout interleaves pairs; mono sources fill both halves.
  void DecodeRun(int16_t* dst, uint32_t n, bool pairs) {
    const uint32_t pos = position_;
    position_ += n;
    if (format_ == kPcm16) {
      if (stereo_) {
        std::memcpy(dst, data_ + 4 * pos, n * 4);
      } else if (!pairs) {
        std::memcpy(dst, data_ + 2 * pos, n * 2);
      } else {
        for (uint32_t i = 0; i < n; ++i) {
          int16_t v;
          __builtin_memcpy(&v, data_ + 2 * (pos + i), 2);
          dst[2 * i] = dst[2 * i + 1] = v;
        }
      }
      return;
    }
    if (format_ == kPcm8) {
      if (stereo_) {
        for (uint32_t i = 0; i < 2 * n; ++i) {
          dst[i] = static_cast<int16_t>(data_[2 * pos + i] << 8);
        }
      } else {
        const uint32_t step = pairs ? 2 : 1;
        for (uint32_t i = 0; i < n; ++i) {
          dst[step * i] = dst[step * i + step - 1] = static_cast<int16_t>(data_[pos + i] << 8);
        }
      }
      return;
    }
    if (pairs) {
      DecodeAdpcm<2>(dst, pos, n);
    } else {
      DecodeAdpcm<1>(dst, pos, n);
    }
  }

  // ADPCM: 8-byte frames of a predictor/scale header and 14 four-bit codes,
  // high nibble first. Width 2 writes each sample to both halves of a pair.
  template <int Width>
  void DecodeAdpcm(int16_t* dst, uint32_t pos, uint32_t n) {
    uint32_t history = Pack(adpcm_[0], adpcm_[1]);  // y[n-1] low, y[n-2] high
    auto put = [&](uint32_t coef, int shift, int32_t code) {
      const int32_t v = Dot2(coef, history, Wrap((static_cast<uint32_t>(code) << shift) + 0x400));
      const int32_t y = Sat16<11>(v);
      history = (history << 16) | (static_cast<uint32_t>(y) & 0xFFFF);
      dst[0] = static_cast<int16_t>(y);
      if (Width == 2) dst[1] = static_cast<int16_t>(y);
      dst += Width;
    };
    const uint32_t end = pos + n;
    while (pos < end) {
      const uint8_t* block = data_ + pos / 14 * 8;
      const int shift = (block[0] & 15) + 11;
      const int index = (block[0] >> 4) & 7;
      const uint32_t coef = Pack(coefficients_[2 * index], coefficients_[2 * index + 1]);
      uint32_t i = pos % 14;
      const uint32_t stop = i + (end - pos < 14 - i ? end - pos : 14 - i);
      pos += stop - i;
      if constexpr (Width == 1) {
        if (!i && stop == 14) {
#pragma clang loop unroll(full)
          for (unsigned j = 1; j <= 7; ++j) {
            const uint32_t byte = block[j];
            put(coef, shift, static_cast<int32_t>(byte << 24) >> 28);
            put(coef, shift, static_cast<int32_t>(byte << 28) >> 28);
          }
          continue;
        }
      }
      if (i & 1) {
        put(coef, shift, static_cast<int32_t>(static_cast<uint32_t>(block[1 + i / 2]) << 28) >> 28);
        ++i;
      }
      for (; i + 2 <= stop; i += 2) {
        const uint32_t byte = block[1 + i / 2];
        put(coef, shift, static_cast<int32_t>(byte << 24) >> 28);
        put(coef, shift, static_cast<int32_t>(byte << 28) >> 28);
      }
      if (i < stop) {
        put(coef, shift, static_cast<int32_t>(static_cast<uint32_t>(block[1 + i / 2]) << 24) >> 28);
      }
    }
    adpcm_[0] = static_cast<int16_t>(history);
    adpcm_[1] = static_cast<int16_t>(history >> 16);
  }

  // The next count input samples, as Next() would deliver them one by one.
  void Fill(int16_t* dst, uint32_t count, bool pairs) {
    const uint32_t width = pairs ? 2 : 1;
    uint32_t done = 0;
    while (done < count) {
      if (has_current_ && position_ < current_.length) {
        const uint32_t left = current_.length - position_;
        const uint32_t n = count - done < left ? count - done : left;
        DecodeRun(dst + done * width, n, pairs);
        done += n;
        continue;
      }
      int16_t pair[2];
      if (!Next(pair)) {
        pair[0] = pair[1] = 0;
      }
      dst[done * width] = pair[0];
      dst[done * width + width - 1] = pair[pairs ? 1 : 0];
      ++done;
    }
  }

  int16_t InterpolateAt(const int16_t* p, uint32_t phase, int stride, unsigned bank) const {
    if (interpolation_ == kPolyphase) {
      return stride == 1 ? PolyphaseAt(p, phase, kPackedPhases[bank])
                         : PolyphaseAt2(p, phase, kPackedPhases[bank]);
    }
    if (interpolation_ == kNone) {
      return p[2 * stride];
    }
    return Interpolate(p[2 * stride], p[3 * stride], phase);
  }

  // Interpolates n outputs at step from a window of stride-spaced samples
  // that starts with past_[1], past_[0], x0_, x1_; returns the new position.
  const int16_t* Resample(const int16_t* p, int16_t* out, uint32_t n, uint32_t step, int stride,
                          unsigned bank) {
    uint32_t phase = fraction_;
    if (interpolation_ == kPolyphase && stride == 1) {
      const auto& table = kPackedPhases[bank];
      for (uint32_t i = 0; i < n; ++i) {
        out[i] = PolyphaseAt(p, phase, table);
        phase += step;
        p += phase >> kFractionBits;
        phase &= kUnit - 1;
      }
    } else {
      for (uint32_t i = 0; i < n; ++i) {
        out[i * stride] = InterpolateAt(p, phase, stride, bank);
        phase += step;
        p += (phase >> kFractionBits) * stride;
        phase &= kUnit - 1;
      }
    }
    fraction_ = phase;
    return p;
  }

  // The per-sample path for rates past the block size; always kFrameSamples.
  void GenerateSlow(int16_t (*frame)[2], bool mono) {
    for (size_t s = 0; s < kFrameSamples; ++s) {
      for (int c = 0; c < (mono ? 1 : 2); ++c) {
        if (interpolation_ == kPolyphase) {
          frame[s][c] = Polyphase(past_[1][c], past_[0][c], x0_[c], x1_[c], fraction_, bank_);
        } else {
          frame[s][c] = interpolation_ == kNone ? x0_[c] : Interpolate(x0_[c], x1_[c], fraction_);
        }
      }
      if (mono) frame[s][1] = frame[s][0];
      const auto next = std::uint64_t{fraction_} + rate_;
      fraction_ = static_cast<uint32_t>(next) & (kUnit - 1);
      for (auto steps = next >> kFractionBits; steps; --steps) {
        __builtin_memcpy(past_[1], past_[0], sizeof(x0_));
        __builtin_memcpy(past_[0], x0_, sizeof(x0_));
        x0_[0] = x1_[0];
        x0_[1] = x1_[1];
        if (!Next(x1_)) {
          x1_[0] = x1_[1] = 0;
        }
      }
    }
  }

  // One frame of n output samples into scratch. Lite mode (n below
  // kFrameSamples) steps twice as far per output with the softest bank.
  Frame GenerateFrame(Scratch& scratch, uint32_t n) {
    if (!rate_) {
      return Frame::kSilent;  // a zero rate holds the position
    }
    if (!primed_) {
      primed_ = true;
      if (!Next(x1_)) {
        std::memset(x1_, 0, sizeof(x1_));
      }
    }
    // A mono channel can retain stereo history for the first three advances.
    const bool mono = !stereo_ && x0_[0] == x0_[1] && x1_[0] == x1_[1] &&
                      past_[0][0] == past_[0][1] && past_[1][0] == past_[1][1];
    const bool lite = n < kFrameSamples;
    const uint64_t count = (fraction_ + std::uint64_t{rate_} * kFrameSamples) >> kFractionBits;
    if (count > kMaxInput) {
      GenerateSlow(scratch.stereo, mono);
      for (uint32_t i = 0; lite && i < n; ++i) {
        __builtin_memcpy(scratch.stereo[i], scratch.stereo[2 * i], 4);
      }
      return Filter(scratch.stereo, n);
    }
    const uint32_t step = rate_ << (lite ? 1 : 0);
    const unsigned bank = lite ? 0 : bank_;
    int16_t* w = scratch.block;
    if (mono) {
      w[0] = past_[1][0];
      w[1] = past_[0][0];
      w[2] = x0_[0];
      w[3] = x1_[0];
      Fill(w + 4, static_cast<uint32_t>(count), false);
      const int16_t* p;
      if (!Audible() && !simple_enabled_ && !biquad_enabled_) {
        // Nothing would hear the output; only the window and phase move.
        p = w + count;
        fraction_ = static_cast<uint32_t>(fraction_ + std::uint64_t{step} * n) & (kUnit - 1);
        n = 0;
      } else {
        p = Resample(w, scratch.mono, n, step, 1, bank);
      }
      past_[1][0] = past_[1][1] = p[0];
      past_[0][0] = past_[0][1] = p[1];
      x0_[0] = x0_[1] = p[2];
      x1_[0] = x1_[1] = p[3];
      if (!n) {
        return Frame::kSilent;
      }
      if (!simple_enabled_ && !biquad_enabled_) {
        return Frame::kMono;
      }
      if (SameFilterState()) {
        FilterChannels<1>(&scratch.mono[0], n);
        bx1_[1] = bx1_[0], bx2_[1] = bx2_[0];
        by1_[1] = by1_[0], by2_[1] = by2_[0];
        sy1_[1] = sy1_[0];
        return Frame::kMono;
      }
      for (uint32_t i = 0; i < n; ++i) {
        scratch.stereo[i][0] = scratch.stereo[i][1] = scratch.mono[i];
      }
      return Filter(scratch.stereo, n);
    }
    __builtin_memcpy(w, past_[1], 4);
    __builtin_memcpy(w + 2, past_[0], 4);
    __builtin_memcpy(w + 4, x0_, 4);
    __builtin_memcpy(w + 6, x1_, 4);
    Fill(w + 8, static_cast<uint32_t>(count), true);
    const uint32_t start = fraction_;
    Resample(w, &scratch.stereo[0][0], n, step, 2, bank);
    fraction_ = start;
    const int16_t* p = Resample(w + 1, &scratch.stereo[0][1], n, step, 2, bank) - 1;
    __builtin_memcpy(past_[1], p, 4);
    __builtin_memcpy(past_[0], p + 2, 4);
    __builtin_memcpy(x0_, p + 4, 4);
    __builtin_memcpy(x1_, p + 6, 4);
    return Filter(scratch.stereo, n);
  }

  // Left and right would stay equal for equal input.
  bool SameFilterState() const {
    return bx1_[0] == bx1_[1] && bx2_[0] == bx2_[1] && by1_[0] == by1_[1] &&
           by2_[0] == by2_[1] && sy1_[0] == sy1_[1];
  }

  Frame Filter(int16_t (*frame)[2], uint32_t n) {
    FilterChannels<2>(&frame[0][0], n);
    return Frame::kStereo;
  }

  // `frame` holds n groups of interleaved channels.
  template <int kChannels>
  void FilterChannels(int16_t* const frame, uint32_t n) {
    if (biquad_enabled_) {
      for (uint32_t i = 0; i < n; ++i) {
        int16_t* const sample = frame + kChannels * i;
        for (int c = 0; c < kChannels; ++c) {
          const int64_t acc = int64_t{biquad_[0]} * sample[c] + int64_t{biquad_[1]} * bx1_[c] +
                              int64_t{biquad_[2]} * bx2_[c] + int64_t{biquad_[3]} * by1_[c] +
                              int64_t{biquad_[4]} * by2_[c];
          const int64_t clamped = acc < INT32_MIN ? INT32_MIN : (acc > INT32_MAX ? INT32_MAX : acc);
          const int32_t y = static_cast<int32_t>(clamped) >> 14;
          bx2_[c] = bx1_[c];
          bx1_[c] = sample[c];
          by2_[c] = by1_[c];
          by1_[c] = y;
          sample[c] = Saturate16(y);
        }
      }
    }
    if (simple_enabled_) {
      for (uint32_t i = 0; i < n; ++i) {
        int16_t* const sample = frame + kChannels * i;
        for (int c = 0; c < kChannels; ++c) {
          sample[c] = Saturate16((simple_b0_ * sample[c] + simple_a1_ * sy1_[c]) >> 15);
          sy1_[c] = sample[c];
        }
      }
    }
  }

  bool Audible() const {
    for (int mix = 0; mix < (surround_front_ ? 1 : 3); ++mix) {
      if (gain_[mix][0] | gain_[mix][1] | gain_[mix][2] | gain_[mix][3]) {
        return true;
      }
    }
    return false;
  }

  // Adds the frame into the mix planes with non-zero gain.
  void Mix(Frame kind, const Scratch& scratch, uint32_t n, Quad* mixes, uint16_t* touched) {
    if (kind == Frame::kSilent) {
      return;
    }
    for (int mix = 0; mix < 3; ++mix) {
      if (surround_front_ && mix != 0) {
        continue;
      }
      for (int c = 0; c < 4; ++c) {
        const int32_t g2 = 2 * gain_[mix][c];
        if (!g2) {
          continue;
        }
        *touched |= static_cast<uint16_t>(1u << (4 * mix + c));
        int32_t* plane = mixes[mix][c];
        if (kind == Frame::kMono) {
          MixMono(plane, reinterpret_cast<const Word*>(scratch.mono), g2, n);
        } else if (c & 1) {
          MixWords<true>(plane, reinterpret_cast<const Word*>(scratch.stereo), g2, n);
        } else {
          MixWords<false>(plane, reinterpret_cast<const Word*>(scratch.stereo), g2, n);
        }
      }
    }
  }

  PhysicalReader read_ = nullptr;
  Unsupported unsupported_ = nullptr;

  bool enabled_ = false;
  uint16_t sync_count_ = 0;
  uint32_t rate_ = kUnit;
  uint8_t interpolation_ = kPolyphase;
  uint8_t bank_ = 2;
  uint32_t format_ = kPcm8;
  bool stereo_ = false;
  bool surround_front_ = false;
  int16_t coefficients_[16] = {};
  uint16_t gain_[3][4] = {};

  bool simple_enabled_ = false, biquad_enabled_ = false;
  int32_t simple_b0_ = 1 << 15, simple_a1_ = 0;
  int32_t biquad_[5] = {1 << 14, 0, 0, 0, 0};  // b0 b1 b2 a1 a2
  int16_t sy1_[2] = {}, bx1_[2] = {}, bx2_[2] = {};
  int32_t by1_[2] = {}, by2_[2] = {};

  Buffer queue_[4];
  uint8_t queue_filled_ = 0;
  uint8_t queue_next_ = 0;
  Buffer embedded_;
  bool embedded_pending_ = false;

  Buffer current_;
  bool has_current_ = false;
  bool from_queue_ = false;
  const uint8_t* data_ = nullptr;
  uint32_t position_ = 0;  // next input sample of the current buffer
  int16_t adpcm_[2] = {};  // decoder history y[n-1], y[n-2]

  alignas(4) int16_t past_[2][2] = {};
  alignas(4) int16_t x0_[2] = {}, x1_[2] = {};
  uint32_t fraction_ = 0;
  bool primed_ = false;

  bool buffer_update_ = false;
  uint16_t current_id_ = 0;
  uint16_t last_id_ = 0;
};

// Q7 coefficients and delays in DSP frames. Storage belongs to the core,
// never to the small stack or heap of the DevSound callback thread.
class Effects {
 public:
  void Reset() { delay_.enable = reverb_.enable = 0; }

  bool Active() const { return delay_.enable || reverb_.enable; }

  void Configure(const DelayConfig& cfg, Unsupported unsupported) {
    if (cfg.enable && !Valid(cfg.frame_count, kDelayFrames)) {
      unsupported("audio delay frame count", cfg.frame_count);
      delay_.enable = 0;
      return;
    }
    if (cfg.enable &&
        (!delay_.enable || cfg.frame_count != delay_.frame_count)) {
      delay_line_.Reset();
      delay_filter_[0] = delay_filter_[1] = 0;
    }
    delay_ = cfg;
  }

  void Configure(const ReverbConfig& cfg, Unsupported unsupported) {
    if (cfg.enable) {
      for (uint16_t n : cfg.frame_counts) {
        if (!Valid(n, kReverbFrames)) {
          unsupported("audio reverb frame count", n);
          reverb_.enable = 0;
          return;
        }
      }
      if (!reverb_.enable || std::memcmp(cfg.frame_counts, reverb_.frame_counts,
                                         sizeof(cfg.frame_counts))) {
        for (auto& line : lines_) {
          line.Reset();
        }
        reverb_filter_[0] = reverb_filter_[1] = 0;
      }
    }
    reverb_ = cfg;
  }

  void Process(Quad& buffer, uint32_t n) {
    if (delay_.enable) {
      auto& frame = delay_line_.Next(delay_.frame_count);
      for (size_t i = 0; i < n; ++i) {
        for (int c = 0; c < 2; ++c) {
          const int16_t echo = frame[i][c];
          const int16_t input = Saturate16(buffer[c][i]);
          const int16_t feedback = Saturate16(input + Gain(echo, delay_.g));
          frame[i][c] = Filter(feedback, delay_filter_[c], delay_.a, delay_.b);
          buffer[c][i] = echo;
        }
      }
    }
    if (reverb_.enable) {
      const auto& v = reverb_;
      auto& early = lines_[0].Next(v.frame_counts[0]);
      auto& late = lines_[1].Next(v.frame_counts[1]);
      auto& comb0 = lines_[2].Next(v.frame_counts[2]);
      auto& comb1 = lines_[3].Next(v.frame_counts[3]);
      auto& ap = lines_[4].Next(v.frame_counts[4]);
      for (size_t i = 0; i < n; ++i) {
        for (int c = 0; c < 2; ++c) {
          const int16_t input =
              Filter(Saturate16(buffer[c][i]), reverb_filter_[c], v.a, v.b);
          const int16_t reflection = early[i][c];
          const int16_t feed = late[i][c];
          early[i][c] = late[i][c] = input;
          const int16_t sum = (comb0[i][c] + comb1[i][c]) / 2;
          comb0[i][c] = Saturate16(feed + Gain(comb0[i][c], v.comb_coef[0]));
          comb1[i][c] = Saturate16(feed + Gain(comb1[i][c], v.comb_coef[1]));
          const int16_t diffuse =
              Saturate16(ap[i][c] - Gain(sum, v.all_pass_coef));
          ap[i][c] = Saturate16(sum + Gain(diffuse, v.all_pass_coef));
          buffer[c][i] = Gain(reflection, v.early_g) + Gain(diffuse, v.fused_g);
        }
      }
    }
  }

 private:
  static constexpr unsigned kDelayFrames = 128, kReverbFrames = 32;

  static bool Valid(unsigned count, unsigned limit) {
    return count > 0 && count <= limit;
  }

  template <unsigned N>
  struct Line {
    StereoFrame frames[N];
    unsigned pos;

    void Reset() {
      std::memset(frames, 0, sizeof(frames));
      pos = 0;
    }

    StereoFrame& Next(unsigned count) {
      auto& frame = frames[pos];
      if (++pos == count) {
        pos = 0;
      }
      return frame;
    }
  };

  static int32_t Gain(int16_t x, int16_t g) { return (x * g) / 128; }

  static int16_t Filter(int16_t x, int16_t& y, int16_t a, int16_t b) {
    y = !a && !b ? x : Saturate16(Gain(x, a) + Gain(y, b));
    return y;
  }

  DelayConfig delay_ = {};
  ReverbConfig reverb_ = {};
  Line<kDelayFrames> delay_line_;
  Line<kReverbFrames> lines_[5];
  int16_t delay_filter_[2], reverb_filter_[2];
};

class Mixer {
 public:
  Mixer(Unsupported unsupported, Effects* effects)
      : unsupported_(unsupported), effects_(effects) {}

  void Reset() {
    effects_[0].Reset();
    effects_[1].Reset();
    *this = Mixer(unsupported_, effects_);
  }

  // touched marks the planes of mixes that may be non-zero.
  void Tick(DspConfig& config, uint8_t* aux_samples, Quad* mixes, uint16_t touched,
            uint32_t n, StereoFrame out) {
    bool rear[2] = {};
    for (int bus = 0; bus < 2; ++bus) {
      rear[bus] = Aux(bus, aux_samples + bus * sizeof(Quad), mixes[bus + 1], n,
                      touched >> (4 * (bus + 1)) & 0xC);
    }
    Final(mixes[0], touched & 0xC, rear, n, out);
    ParseConfig(config);
  }

 private:
  bool Active(int bus) const {
    return aux_enable_[bus] || effects_[bus].Active();
  }

  // The aux bus input goes to the application through the intermediate mix
  // samples; with aux_bus_enable it returns, processed, one frame later.
  // Returns whether the rear planes of the bus may be non-zero.
  bool Aux(int bus, uint8_t* shared, const Quad& input, uint32_t n, uint16_t input_rear) {
    Quad& buffer = aux_[bus];
    if (aux_enable_[bus]) {
      for (int c = 0; c < 4; ++c) {
        auto* plane = reinterpret_cast<int32_t*>(shared) + c * kFrameSamples;
        if (n == kFrameSamples) {
          std::memcpy(buffer[c], plane, sizeof(buffer[c]));
        } else {
          for (uint32_t i = 0; i < n; ++i) {
            __builtin_memcpy(&buffer[c][i], plane + 2 * i, 4);
          }
        }
      }
      Store(shared, input, n);
    } else {
      if (!Active(bus)) {
        Store(shared, input, n);
        return false;
      }
      std::memcpy(buffer, input, sizeof(Quad));
    }
    effects_[bus].Process(buffer, n);
    if (aux_volume_[bus] && aux_volume_[bus] != 0x8000) {
      for (auto& plane : buffer) {
        for (uint32_t i = 0; i < n; ++i) {
          plane[i] = static_cast<int32_t>((int64_t{plane[i]} * aux_volume_[bus]) >> 15);
        }
      }
    }
    if (!aux_enable_[bus]) {
      Store(shared, buffer, n);
    }
    return aux_enable_[bus] || input_rear;
  }

  // Writes the planes; lite frames repeat each sample.
  static void Store(uint8_t* shared, const Quad& samples, uint32_t n) {
    if (n == kFrameSamples) {
      std::memcpy(shared, samples, sizeof(Quad));
      return;
    }
    // Word stores: the region is 4-byte aligned, and byte stores that miss
    // the cache each take a write buffer slot.
    for (int c = 0; c < 4; ++c) {
      auto* plane = reinterpret_cast<Word*>(shared) + c * kFrameSamples;
      for (uint32_t i = 0; i < n; ++i) {
        plane[2 * i] = plane[2 * i + 1] = static_cast<uint32_t>(samples[c][i]);
      }
    }
  }

  void Final(const Quad& main, uint16_t main_rear, const bool* aux_rear, uint32_t n,
             StereoFrame out) {
    // Sums wrap as on the DSP.
    alignas(8) uint32_t sum[2][kFrameSamples];
    for (int c = 0; c < 2; ++c) {
      for (uint32_t i = 0; i < n; ++i) {
        sum[c][i] = static_cast<uint32_t>(main[c][i]);
      }
    }
    alignas(8) uint32_t rear[2][kFrameSamples];
    bool has_rear = rear_ratio_ != 0 && main_rear;
    if (has_rear) {
      for (int c = 0; c < 2; ++c) {
        for (uint32_t i = 0; i < n; ++i) {
          rear[c][i] = static_cast<uint32_t>(main[c + 2][i]);
        }
      }
    }
    for (int bus = 0; bus < 2; ++bus) {
      if (!Active(bus) || aux_volume_[bus] == 0) {
        continue;
      }
      const Quad& aux = aux_[bus];
      for (int c = 0; c < 2; ++c) {
        for (uint32_t i = 0; i < n; ++i) {
          sum[c][i] += static_cast<uint32_t>(aux[c][i]);
        }
      }
      if (rear_ratio_ == 0 || !aux_rear[bus]) {
        continue;
      }
      if (!has_rear) {
        has_rear = true;
        std::memset(rear, 0, sizeof(rear));
      }
      for (int c = 0; c < 2; ++c) {
        for (uint32_t i = 0; i < n; ++i) {
          rear[c][i] += static_cast<uint32_t>(aux[c + 2][i]);
        }
      }
    }
    if (has_rear) {
      for (int c = 0; c < 2; ++c) {
        for (uint32_t i = 0; i < n; ++i) {
          sum[c][i] += static_cast<uint32_t>(
              (int64_t{static_cast<int32_t>(rear[c][i])} * rear_ratio_) >> 15);
        }
      }
    }
    int16_t (*dst)[2] = n == kFrameSamples ? out : half_;
    for (uint32_t i = 0; i < n; ++i) {
      if (output_format_ == 0) {
        dst[i][0] = dst[i][1] =
            Sample(static_cast<int32_t>(sum[0][i] + sum[1][i]) >> 1);
      } else {
        dst[i][0] = Sample(static_cast<int32_t>(sum[0][i]));
        dst[i][1] = Sample(static_cast<int32_t>(sum[1][i]));
      }
    }
    if (dst == out) {
      return;
    }
    // Back to the DSP rate with a 4-tap half-band midpoint, which keeps the
    // images of the lite rate far below a linear one; two lite samples late.
    for (int c = 0; c < 2; ++c) {
      int32_t a = history_[c][0], b = history_[c][1], d = history_[c][2];
      for (uint32_t i = 0; i < n; ++i) {
        const int32_t e = half_[i][c];
        out[2 * i][c] = static_cast<int16_t>(b);
        out[2 * i + 1][c] = static_cast<int16_t>(Sat16<4>(9 * (b + d) - a - e + 8));
        a = b;
        b = d;
        d = e;
      }
      history_[c][0] = static_cast<int16_t>(a);
      history_[c][1] = static_cast<int16_t>(b);
      history_[c][2] = static_cast<int16_t>(d);
    }
  }

  // The scaled sample wraps to 24 bits before it saturates.
  int16_t Sample(int32_t v) const {
    const int32_t scaled = master_volume_ == 0x8000
                               ? v
                               : static_cast<int32_t>((int64_t{v} * master_volume_) >> 15);
    const int32_t wrapped = static_cast<int32_t>(static_cast<uint32_t>(scaled) << 8) >> 8;
    return soft_clip_ ? SoftClip(wrapped) : static_cast<int16_t>(Sat16<0>(wrapped));
  }

  void ParseConfig(DspConfig& config) {
    const uint32_t dirty = config.dirty;
    if (!dirty) {
      return;
    }
    for (int bus = 0; bus < 2; ++bus) {
      if (dirty & (1u << (6 + bus))) {
        aux_front_bypass_[bus] = config.aux_front_bypass[bus] != 0;
      }
      if (dirty & (1u << (8 + bus))) {
        aux_enable_[bus] = config.aux_bus_enable[bus] != 0;
      }
      if (dirty & (1u << (10 + bus))) {
        effects_[bus].Configure(config.delay[bus], unsupported_);
      }
      if (dirty & (1u << (12 + bus))) {
        effects_[bus].Configure(config.reverb[bus], unsupported_);
      }
      if (dirty & (1u << (24 + bus))) {
        aux_volume_[bus] = static_cast<uint16_t>(ToFixed(config.aux_return_volume[bus], 15, 0xFFFF));
      }
    }
    if (dirty & (1u << 16)) {
      master_volume_ = static_cast<uint16_t>(ToFixed(config.master_volume, 15, 0xFFFF));
    }
    if (dirty & (1u << 26)) {
      output_format_ = config.output_format;
      if (output_format_ > 1) {
        unsupported_("audio surround output mixed as stereo", output_format_);
      }
    }
    if (dirty & (1u << 27)) {
      soft_clip_ = config.clipping_mode == 1;
      if (config.clipping_mode > 1) {
        unsupported_("audio clipping mode", config.clipping_mode);
      }
    }
    if (dirty & (1u << 31)) {
      rear_ratio_ = config.rear_ratio == 0x8000 ? 0x8000 : static_cast<int16_t>(config.rear_ratio);
    }
    config.dirty = 0;
  }

  Unsupported unsupported_;
  uint16_t master_volume_ = 0;
  uint16_t aux_volume_[2] = {};
  bool aux_enable_[2] = {};
  bool aux_front_bypass_[2] = {};
  Effects* effects_;
  bool soft_clip_ = false;
  uint16_t output_format_ = 1;
  int32_t rear_ratio_ = 0;
  Quad aux_[2] = {};
  int16_t half_[kFrameSamples / 2][2] = {};
  int16_t history_[2][3] = {};  // the last three lite samples per channel
};


// The region with the newer frame counter, allowing for wraparound.
int ReadRegionIndex(const uint8_t* region0, const uint8_t* region1) {
  uint16_t c0, c1;
  __builtin_memcpy(&c0, region0 + kRegionFrameCounter, 2);
  __builtin_memcpy(&c1, region1 + kRegionFrameCounter, 2);
  if (c0 == 0xFFFF && c1 != 0xFFFE) {
    return 1;
  }
  if (c1 == 0xFFFF && c0 != 0xFFFE) {
    return 0;
  }
  return c0 > c1 ? 0 : 1;
}

}  // namespace

struct Core::Impl : OnNativeHeap {
  Impl(PhysicalReader read, Unsupported unsupported)
      : mixer(unsupported, effects) {
    for (Source& s : sources) {
      s.Bind(read, unsupported);
    }
  }

  Source sources[kSources];
  Effects effects[2];
  Mixer mixer;
  Quad mixes[3] = {};
  uint16_t touched = 0;  // planes of mixes written last frame, bit 4 * mix + channel
  bool lite = false;
  Scratch scratch;
};

Core::Core(PhysicalReader read, Unsupported unsupported) : impl_(new Impl(read, unsupported)) {}

Core::~Core() { delete impl_; }

void Core::SetLite(bool lite) { impl_->lite = lite; }

void Core::Reset() {
  for (Source& s : impl_->sources) {
    s.Reset();
  }
  impl_->mixer.Reset();
}

void Core::Tick(uint8_t* region0, uint8_t* region1, StereoFrame out) {
  const bool first = ReadRegionIndex(region0, region1) == 0;
  uint8_t* read = first ? region0 : region1;
  uint8_t* write = first ? region1 : region0;
  for (uint32_t t = impl_->touched; t; t &= t - 1) {
    const int bit = __builtin_ctz(t);
    std::memset(impl_->mixes[bit / 4][bit % 4], 0, sizeof(impl_->mixes[0][0]));
  }
  impl_->touched = 0;
  const uint32_t n = impl_->lite ? kFrameSamples / 2 : kFrameSamples;
  auto* configs = reinterpret_cast<SourceConfig*>(read + kRegionSourceConfigurations);
  auto* coefficients = reinterpret_cast<const int16_t*>(read + kRegionAdpcmCoefficients);
  auto* statuses = reinterpret_cast<SourceStatus*>(write + kRegionSourceStatuses);
  for (size_t i = 0; i < kSources; ++i) {
    impl_->sources[i].Tick(configs[i], coefficients + 16 * i, impl_->mixes, &statuses[i],
                           impl_->scratch, n, &impl_->touched);
  }
  impl_->mixer.Tick(*reinterpret_cast<DspConfig*>(read + kRegionDspConfiguration),
                    write + kRegionIntermediateMix, impl_->mixes, impl_->touched, n, out);
  std::memset(write + kRegionDspStatus, 0, 4);
  std::memcpy(write + kRegionFinalSamples, out, sizeof(StereoFrame));
}

}  // namespace sm3dl::audio
