#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <span>

#include "audio/interpolate.h"

namespace sm3dl::audio {

constexpr std::uint32_t kRingFrames = 1u << 15;  // 1 s at the DSP rate
constexpr std::uint32_t kRingMask = kRingFrames - 1;
// The DSP clock and the device clock drift apart; the resampler steers the
// ring towards one device buffer plus this margin, changing the step by at
// most 0.5%.
constexpr std::uint32_t kFillMargin = 4096;
// Leave burst capacity for slow device startup without raising steady latency.
constexpr std::uint32_t kHighWater = 6 * kFillMargin;

class Ring {
 public:
  void Push(const std::int16_t (*frames)[2], std::size_t count) {
    const std::uint32_t head = head_.load(std::memory_order_relaxed);
    const std::uint32_t tail = tail_.load(std::memory_order_acquire);
    if (head - tail + count > kRingFrames) {
      ++overruns_;
      return;
    }
    for (std::size_t i = 0; i < count; ++i) {
      samples_[(head + i) & kRingMask][0] = frames[i][0];
      samples_[(head + i) & kRingMask][1] = frames[i][1];
    }
    head_.store(head + static_cast<std::uint32_t>(count),
                std::memory_order_release);
  }

  std::uint32_t Fill() const {
    return head_.load(std::memory_order_acquire) -
           tail_.load(std::memory_order_relaxed);
  }

  // Producer only.
  bool Ahead() const {
    const auto limit = high_water_.load(std::memory_order_relaxed);
    return Fill() >= limit;
  }

  // Reserve one more request for a late producer, within the ring capacity.
  static std::uint32_t RefillTarget(std::size_t frames, double ratio) {
    const auto request = static_cast<std::uint32_t>(frames * ratio) + 2;
    return std::min(request * 2, kRingFrames - 512);
  }

  std::uint32_t Missing(std::size_t frames, double ratio) const {
    if (!started_) return 0;
    const auto needed = RefillTarget(frames, ratio);
    const auto fill = Fill();
    return needed > fill ? needed - fill : 0;
  }

  std::uint32_t Overruns() const {
    return overruns_.load(std::memory_order_relaxed);
  }

  void Render(std::span<std::int16_t> out, int channels, double ratio) {
    const auto frames = out.size() / channels;
    const auto fill = Fill();
    const double target = frames * ratio + kFillMargin;
    if (!started_) {
      const auto limit = std::max(
          kHighWater, static_cast<std::uint32_t>(target + kFillMargin));
      high_water_.store(std::min(limit, kRingFrames - 512),
                        std::memory_order_relaxed);
    }
    if (!started_ && fill < target) {
      ++priming_;
      std::fill(out.begin(), out.end(), 0);
      return;
    }
    started_ = true;
    double steer = (fill - target) / target * 0.005;
    steer = steer > 0.005 ? 0.005 : (steer < -0.005 ? -0.005 : steer);
    const auto step =
        static_cast<std::uint32_t>(ratio * (1.0 + steer) * kUnit + 0.5);
    auto tail = tail_.load(std::memory_order_relaxed);
    auto available = fill;
    std::size_t written = 0;
    for (; written < frames; ++written) {
      // Linear interpolation between ring frames 0 and 1, then advance.
      const auto next = phase_ + step;
      const auto advance = next >> kFractionBits;
      if (available < 2 || advance > available) {
        available = head_.load(std::memory_order_acquire) - tail;
        if (available < 2 || advance > available) {
          ++underruns_;
          break;
        }
      }
      const auto* a = samples_[tail & kRingMask];
      const auto* b = samples_[(tail + 1) & kRingMask];
      std::int16_t mixed[2];
      for (int c = 0; c < 2; ++c) {
        mixed[c] = Interpolate(a[c], b[c], phase_);
      }
      if (channels == 2) {
        out[2 * written] = mixed[0];
        out[2 * written + 1] = mixed[1];
      } else {
        out[written] = static_cast<std::int16_t>((mixed[0] + mixed[1]) >> 1);
      }
      phase_ = next & (kUnit - 1);
      tail += advance;
      available -= advance;
      // Publish groups of samples, avoiding a barrier on every audio frame.
      if ((written & 127) == 127) {
        tail_.store(tail, std::memory_order_release);
      }
    }
    tail_.store(tail, std::memory_order_release);
    for (std::size_t i = 0; i < written && fade_in_; ++i, --fade_in_) {
      for (int c = 0; c < channels; ++c) {
        auto& sample = out[i * channels + c];
        sample = sample * (64 - fade_in_) / 64;
      }
    }
    if (written < frames) {
      const auto ramp = std::min<std::size_t>(written, 64);
      for (std::size_t i = 0; i < ramp; ++i) {
        for (int c = 0; c < channels; ++c) {
          auto& sample = out[(written - 1 - i) * channels + c];
          sample = sample * static_cast<int>(i) / static_cast<int>(ramp);
        }
      }
      fade_in_ = 64;
      std::fill(out.begin() + written * channels, out.end(), 0);
    }
  }

  std::uint32_t Underruns() const { return underruns_; }

  std::uint32_t Priming() const { return priming_; }

 private:
  std::atomic<std::uint32_t> high_water_{kHighWater};
  int fade_in_ = 0;
  bool started_ = false;
  std::uint32_t phase_ = 0;
  std::uint32_t priming_ = 0;
  std::uint32_t underruns_ = 0;
  std::int16_t samples_[kRingFrames][2] = {};
  std::atomic<std::uint32_t> head_{0};
  std::atomic<std::uint32_t> tail_{0};
  std::atomic<std::uint32_t> overruns_{0};
};

}  // namespace sm3dl::audio
