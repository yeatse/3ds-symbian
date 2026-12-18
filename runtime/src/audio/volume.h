#pragma once

#include <atomic>

namespace oot3d::audio {

// The game's playback volume in steps, set from the End key menu.
class Volume {
 public:
  static constexpr int kSteps = 10;

  void Set(int level) {
    level_.store(level < 0 ? 0 : level > kSteps ? kSteps : level, std::memory_order_relaxed);
  }

  int Level() const { return level_.load(std::memory_order_relaxed); }

  static int DeviceLevel(int level, int maximum) {
    return (level * maximum + kSteps / 2) / kSteps;
  }

 private:
  std::atomic<int> level_{kSteps / 5};
};

}  // namespace oot3d::audio
