// What the End key does in the game. Host testable.
#pragma once

#include <cstdint>

namespace oot3d::input {

// The phone application owns the End key. With SwEvent the game captures
// its key down; Avkon may also send its End key close request for the same
// press. Each press toggles the menu once.
class EndKeyPolicy {
 public:
  // An End key down or close request at now_ms. True when it toggles.
  bool Signal(std::int64_t now_ms) {
    const bool toggle = now_ms - last_signal_ms_ > kSamePressMs;
    last_signal_ms_ = now_ms;
    return toggle;
  }

 private:
  static constexpr std::int64_t kSamePressMs = 500;
  std::int64_t last_signal_ms_ = -(std::int64_t{1} << 40);
};

}  // namespace oot3d::input
