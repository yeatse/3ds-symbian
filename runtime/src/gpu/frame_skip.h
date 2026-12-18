// Auto frame skip. Host testable.
#pragma once

#include <cstdint>

namespace oot3d::gpu {

// The game advances one step per frame, so a late frame slows the game down.
// A frame that latched later than the second VBlank after the previous one
// leaves the next frame undrawn: its command lists still run for their state,
// but draws, clears and the present are skipped, so the game keeps full speed
// at the cost of a shown frame. Never two in a row.
class FrameSkip {
 public:
  // Called at each present with the VBlank it latched on. Returns whether
  // the frame that just ended was drawn and should be shown.
  bool Present(std::uint32_t vblank) {
    const bool drawn = !skipping_;
    const std::uint32_t gap = vblank - last_vblank_;
    skipping_ = drawn && started_ && gap > 2;
    started_ = true;
    last_vblank_ = vblank;
    return drawn;
  }

  // Whether draws of the frame in progress are skipped.
  bool Skipping() const { return skipping_; }

 private:
  bool skipping_ = false;
  bool started_ = false;
  std::uint32_t last_vblank_ = 0;
};

}  // namespace oot3d::gpu
