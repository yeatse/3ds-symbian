#include "gpu/frame_skip.h"

#include <cassert>

int main() {
  oot3d::gpu::FrameSkip s;
  // The first present never starts a skip.
  assert(s.Present(100) && !s.Skipping());
  // On time at 30 FPS: everything drawn.
  assert(s.Present(102) && !s.Skipping());
  assert(s.Present(104) && !s.Skipping());
  // A late frame is shown, the next one is not.
  assert(s.Present(107) && s.Skipping());
  assert(!s.Present(109) && !s.Skipping());
  // A skipped frame never starts another skip, even when late.
  assert(s.Present(112) && s.Skipping());
  assert(!s.Present(115) && !s.Skipping());
  assert(s.Present(117) && !s.Skipping());
  // A late frame right after a skip starts the next one.
  assert(s.Present(120) && s.Skipping());
  assert(!s.Present(122) && !s.Skipping());
  // 60 Hz presents are not late.
  assert(s.Present(123) && !s.Skipping());
  // VBlank counter wrap.
  oot3d::gpu::FrameSkip w;
  assert(w.Present(0xFFFFFFFFu) && w.Present(1) && !w.Skipping());
  assert(w.Present(4) && w.Skipping());
  return 0;
}
