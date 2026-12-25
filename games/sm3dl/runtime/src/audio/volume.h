#pragma once

#include <atomic>
#include <cstdint>

namespace sm3dl::audio {

// The same handset press may arrive via both WSERV and RemCon.
class Volume {
 public:
  static constexpr int kSteps = 10;

  enum Source { Window, Remote };

  void Focus(bool focused) {
    focused_.store(focused);
    if (!focused) {
      state_.fetch_and(15u);
    }
  }

  bool Change(int direction, Source source, std::uint32_t ms) {
    if (!focused_.load() || (direction != 1 && direction != -1)) {
      return false;
    }
    auto old = state_.load();
    for (;;) {
      const auto elapsed = (ms - (old >> 7)) & kTimeMask;
      if ((old & 64) && ((old >> 4) & 1) != source &&
          bool(old & 32) == (direction > 0) && elapsed < 120) {
        return false;
      }
      int next = static_cast<int>(old & 15) + direction;
      next = next < 0 ? 0 : next > kSteps ? kSteps : next;
      const auto value = ((ms & kTimeMask) << 7) | 64u |
                         (direction > 0 ? 32u : 0u) | (source << 4) | next;
      if (state_.compare_exchange_weak(old, value)) {
        return true;
      }
    }
  }

  int Level() const { return state_.load() & 15; }

  static int DeviceLevel(int level, int maximum) {
    return (level * maximum + kSteps / 2) / kSteps;
  }

  int Indicator(std::uint32_t now) {
    auto word = state_.load();
    if (!(word & 64)) {
      return -1;
    }
    if (((now - (word >> 7)) & kTimeMask) < 1400) {
      return word & 15;
    }
    state_.compare_exchange_strong(word, word & 15);
    return -1;
  }

 private:
  static constexpr std::uint32_t kTimeMask = 0x01ffffff;
  // Bits 0..3 level, 4 source, 5 direction, 6 visible, 7..31 ms.
  std::atomic<std::uint32_t> state_{kSteps / 5};
  std::atomic<bool> focused_{true};
};
}  // namespace sm3dl::audio
