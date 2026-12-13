#include "audio/dsp_core.h"

#include <cstring>

#include <cmath>

#include "audio/interpolate.h"

namespace oot3d::audio {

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

int16_t Saturate16(int64_t v) {
  return static_cast<int16_t>(v < -32768 ? -32768 : (v > 32767 ? 32767 : v));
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

using Quad = int32_t[kFrameSamples][4];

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

  void Tick(SourceConfig& config, const int16_t* coefficients, Quad* mixes,
            SourceStatus* status) {
    if (enabled_) {
      GenerateFrame();
      Mix(mixes);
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
        const int value = ((nibble * scale) << 11) + 0x400 +
                          coefficients_[2 * index] * adpcm_[0] +
                          coefficients_[2 * index + 1] * adpcm_[1];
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

  // Decode a contiguous mono block without crossing queue or loop boundaries.
  void GenerateMono(uint32_t count) {
    auto* samples = mono_block_;
    samples[0] = past_[1][0];
    samples[1] = past_[0][0];
    samples[2] = x0_[0];
    samples[3] = x1_[0];
    auto* dst = samples + 4;
    if (format_ == kPcm16) {
      std::memcpy(dst, data_ + 2 * position_, count * 2);
    } else if (format_ == kPcm8) {
      for (uint32_t i = 0; i < count; ++i) {
        dst[i] = static_cast<int16_t>(data_[position_ + i] << 8);
      }
    } else {
      int y1 = adpcm_[0], y2 = adpcm_[1];
      uint32_t pos = position_;
      const uint32_t end = pos + count;
      while (pos < end) {
        const auto* block = data_ + pos / 14 * 8;
        const int scale = 1 << (block[0] & 15);
        const auto* coef = coefficients_ + ((block[0] >> 4) & 7) * 2;
        for (uint32_t i = pos % 14; i < 14 && pos < end; ++i, ++pos) {
          const int byte = block[1 + i / 2];
          const int code = i & 1 ? byte & 15 : byte >> 4;
          const int delta = ((code ^ 8) - 8) * scale;
          const int v = (delta << 11) + 0x400 + coef[0] * y1 + coef[1] * y2;
          y2 = y1;
          *dst++ = y1 = Saturate16(v >> 11);
        }
      }
      adpcm_[0] = y1;
      adpcm_[1] = y2;
    }
    position_ += count;
    uint32_t phase = fraction_;
    for (auto& pair : frame_) {
      const auto sample = interpolation_ == kPolyphase
          ? Polyphase(samples[0], samples[1], samples[2], samples[3], phase, bank_)
          : interpolation_ == kNone ? samples[2]
                                    : Interpolate(samples[2], samples[3], phase);
      pair[0] = pair[1] = sample;
      phase += rate_;
      samples += phase >> kFractionBits;
      phase &= kUnit - 1;
    }
    fraction_ = phase;
    past_[1][0] = past_[1][1] = samples[0];
    past_[0][0] = past_[0][1] = samples[1];
    x0_[0] = x0_[1] = samples[2];
    x1_[0] = x1_[1] = samples[3];
  }

  void GenerateFrame() {
    if (!rate_) {
      std::memset(frame_, 0, sizeof(frame_));
      return;  // a zero rate holds the position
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
    if (mono && rate_ <= 2 * kUnit && has_current_ && position_ < current_.length) {
      const uint32_t count = (fraction_ + std::uint64_t{rate_} * kFrameSamples) >> kFractionBits;
      if (count <= current_.length - position_) {
        GenerateMono(count);
        Filter();
        return;
      }
    }
    for (size_t s = 0; s < kFrameSamples; ++s) {
      for (int c = 0; c < (mono ? 1 : 2); ++c) {
        if (interpolation_ == kPolyphase) {
          frame_[s][c] = Polyphase(past_[1][c], past_[0][c], x0_[c], x1_[c],
                                   fraction_, bank_);
        } else {
          frame_[s][c] = interpolation_ == kNone
                             ? x0_[c]
                             : Interpolate(x0_[c], x1_[c], fraction_);
        }
      }
      if (mono) frame_[s][1] = frame_[s][0];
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
    Filter();
  }

  void Filter() {
    if (biquad_enabled_) {
      for (auto& sample : frame_) {
        for (int c = 0; c < 2; ++c) {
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
      for (auto& sample : frame_) {
        for (int c = 0; c < 2; ++c) {
          sample[c] = Saturate16((simple_b0_ * sample[c] + simple_a1_ * sy1_[c]) >> 15);
          sy1_[c] = sample[c];
        }
      }
    }
  }

  void Mix(Quad* mixes) {
    for (int mix = 0; mix < 3; ++mix) {
      if (surround_front_ && mix != 0) {
        continue;
      }
      const uint16_t* g = gain_[mix];
      if (!(g[0] | g[1] | g[2] | g[3])) {
        continue;
      }
      if (!(g[2] | g[3])) {
        for (size_t s = 0; s < kFrameSamples; ++s) {
          mixes[mix][s][0] += (frame_[s][0] * g[0]) >> 15;
          mixes[mix][s][1] += (frame_[s][1] * g[1]) >> 15;
        }
        continue;
      }
      for (size_t s = 0; s < kFrameSamples; ++s) {
        const int32_t l = frame_[s][0];
        const int32_t r = frame_[s][1];
        mixes[mix][s][0] += (l * g[0]) >> 15;
        mixes[mix][s][1] += (r * g[1]) >> 15;
        mixes[mix][s][2] += (l * g[2]) >> 15;
        mixes[mix][s][3] += (r * g[3]) >> 15;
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
  int16_t mono_block_[4 + 2 * kFrameSamples] = {};
  int16_t frame_[kFrameSamples][2] = {};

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

  void Process(Quad& buffer) {
    if (delay_.enable) {
      auto& frame = delay_line_.Next(delay_.frame_count);
      for (size_t i = 0; i < kFrameSamples; ++i) {
        for (int c = 0; c < 2; ++c) {
          const int16_t echo = frame[i][c];
          const int16_t input = Saturate16(buffer[i][c]);
          const int16_t feedback = Saturate16(input + Gain(echo, delay_.g));
          frame[i][c] = Filter(feedback, delay_filter_[c], delay_.a, delay_.b);
          buffer[i][c] = echo;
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
      for (size_t i = 0; i < kFrameSamples; ++i) {
        for (int c = 0; c < 2; ++c) {
          const int16_t input =
              Filter(Saturate16(buffer[i][c]), reverb_filter_[c], v.a, v.b);
          const int16_t reflection = early[i][c];
          const int16_t feed = late[i][c];
          early[i][c] = late[i][c] = input;
          const int16_t sum = (comb0[i][c] + comb1[i][c]) / 2;
          comb0[i][c] = Saturate16(feed + Gain(comb0[i][c], v.comb_coef[0]));
          comb1[i][c] = Saturate16(feed + Gain(comb1[i][c], v.comb_coef[1]));
          const int16_t diffuse =
              Saturate16(ap[i][c] - Gain(sum, v.all_pass_coef));
          ap[i][c] = Saturate16(sum + Gain(diffuse, v.all_pass_coef));
          buffer[i][c] = Gain(reflection, v.early_g) + Gain(diffuse, v.fused_g);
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

  void Tick(DspConfig& config, uint8_t* aux_samples, Quad* mixes, StereoFrame out) {
    for (int bus = 0; bus < 2; ++bus) {
      Aux(bus, aux_samples + bus * sizeof(Quad), mixes[bus + 1]);
    }
    Final(mixes[0], out);
    ParseConfig(config);
  }

 private:
  bool Active(int bus) const {
    return aux_enable_[bus] || effects_[bus].Active();
  }

  // The aux bus input goes to the application through the intermediate mix
  // samples; with aux_bus_enable it returns, processed, one frame later.
  void Aux(int bus, uint8_t* shared, const Quad& input) {
    Quad& buffer = aux_[bus];
    int32_t value;
    if (aux_enable_[bus]) {
      for (size_t s = 0; s < kFrameSamples; ++s) {
        for (int c = 0; c < 4; ++c) {
          uint8_t* p = shared + (c * kFrameSamples + s) * 4;
          __builtin_memcpy(&value, p, 4);
          buffer[s][c] = value;
          __builtin_memcpy(p, &input[s][c], 4);
        }
      }
    } else {
      if (!Active(bus)) {
        Store(shared, input);
        return;
      }
      std::memcpy(buffer, input, sizeof(Quad));
    }
    effects_[bus].Process(buffer);
    if (aux_volume_[bus]) {
      for (auto& sample : buffer) {
        for (auto& v : sample) {
          v = static_cast<int32_t>((int64_t{v} * aux_volume_[bus]) >> 15);
        }
      }
    }
    if (!aux_enable_[bus]) {
      Store(shared, buffer);
    }
  }

  static void Store(uint8_t* shared, const Quad& samples) {
    for (size_t s = 0; s < kFrameSamples; ++s) {
      for (int c = 0; c < 4; ++c) {
        __builtin_memcpy(shared + (c * kFrameSamples + s) * 4, &samples[s][c], 4);
      }
    }
  }

  void Final(const Quad& main, StereoFrame out) {
    bool audible[2];
    for (int bus = 0; bus < 2; ++bus) {
      audible[bus] = Active(bus) && aux_volume_[bus] != 0;
    }
    for (size_t s = 0; s < kFrameSamples; ++s) {
      uint32_t sum[4];
      uint32_t bypass[2] = {0, 0};
      for (int c = 0; c < 4; ++c) {
        sum[c] = static_cast<uint32_t>(main[s][c]);
      }
      for (int bus = 0; bus < 2; ++bus) {
        if (!audible[bus]) {
          continue;
        }
        for (int c = 0; c < 4; ++c) {
          const uint32_t v = static_cast<uint32_t>(aux_[bus][s][c]);
          if (c < 2 && aux_front_bypass_[bus]) {
            bypass[c] += v;
          } else {
            sum[c] += v;
          }
        }
      }
      int32_t mix[2];
      for (int c = 0; c < 2; ++c) {
        const int64_t rear = (int64_t{static_cast<int32_t>(sum[c + 2])} * rear_ratio_) >> 15;
        mix[c] = static_cast<int32_t>(sum[c] + bypass[c] + static_cast<uint32_t>(rear));
      }
      if (output_format_ == 0) {
        out[s][0] = out[s][1] = Sample(static_cast<int32_t>(
            static_cast<uint32_t>(mix[0]) + static_cast<uint32_t>(mix[1])) >> 1);
      } else {
        out[s][0] = Sample(mix[0]);
        out[s][1] = Sample(mix[1]);
      }
    }
  }

  // The scaled sample wraps to 24 bits before it saturates.
  int16_t Sample(int32_t v) const {
    const int64_t scaled = (int64_t{v} * master_volume_) >> 15;
    const int32_t wrapped = static_cast<int32_t>(static_cast<uint32_t>(scaled) << 8) >> 8;
    return soft_clip_ ? SoftClip(wrapped) : Saturate16(wrapped);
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

struct Core::Impl {
  Impl(PhysicalReader read, Unsupported unsupported)
      : mixer(unsupported, effects) {
    for (Source& s : sources) {
      s.Bind(read, unsupported);
    }
  }

  Source sources[kSources];
  Effects effects[2];
  Mixer mixer;
  Quad mixes[3];
};

Core::Core(PhysicalReader read, Unsupported unsupported) : impl_(new Impl(read, unsupported)) {}

Core::~Core() { delete impl_; }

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
  std::memset(impl_->mixes, 0, sizeof(impl_->mixes));
  auto* configs = reinterpret_cast<SourceConfig*>(read + kRegionSourceConfigurations);
  auto* coefficients = reinterpret_cast<const int16_t*>(read + kRegionAdpcmCoefficients);
  auto* statuses = reinterpret_cast<SourceStatus*>(write + kRegionSourceStatuses);
  for (size_t i = 0; i < kSources; ++i) {
    impl_->sources[i].Tick(configs[i], coefficients + 16 * i, impl_->mixes, &statuses[i]);
  }
  impl_->mixer.Tick(*reinterpret_cast<DspConfig*>(read + kRegionDspConfiguration),
                    write + kRegionIntermediateMix, impl_->mixes, out);
  std::memset(write + kRegionDspStatus, 0, 4);
  std::memcpy(write + kRegionFinalSamples, out, sizeof(StereoFrame));
}

}  // namespace oot3d::audio
