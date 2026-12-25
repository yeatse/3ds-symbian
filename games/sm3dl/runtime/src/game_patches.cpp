#include "game_patches.h"

#include "gpu/renderer.h"
#include "runtime.h"

namespace sm3dl {

namespace {

// sead's frame procedure at 0x001CF14C runs one step of the game, then draws the
// left eye, the right eye and the bottom screen, and waits (0x001CF484) until
// two VBlanks have passed since the last picture. A step is 1/30 s.
constexpr uint32_t kDrawRightEye = 0x001CFAD8;  // ldr r0, [r4, #0xd8]
constexpr uint32_t kDrawBottom = 0x001CFB0C;    // ldr r0, [r4, #0xdc]
constexpr uint32_t kDrawDone = 0x001CFB40;

uint32_t EncodeBranch(uint32_t site, uint32_t target) {
  const auto offset = static_cast<std::int32_t>(target - site - 8);
  if ((offset & 3) || offset < -(1 << 25) || offset >= (1 << 25)) {
    Fatal("game patch out of range", site);
  }
  return 0xEA000000u | ((static_cast<uint32_t>(offset) >> 2) & 0xFFFFFF);
}

void Replace(uint32_t orig, uint32_t expected, uint32_t word) {
  auto* site = reinterpret_cast<uint32_t*>(OrigToHost(orig));
  if (*site != expected) {
    Fatal("game patch does not match the image", orig);
  }
  *site = word;
}

}  // namespace

void ApplyGamePatches(uint32_t* stubs) {
  Replace(
      kDrawRightEye, 0xE59400D8,
      EncodeBranch(OrigToHost(kDrawRightEye), OrigToHost(kDrawBottom)));

  // Skip the bottom screen while the layout hides it. r0 is free at both ends.
  uint32_t* bottom = stubs;
  bottom[0] = 0xE59F0014;  // ldr r0, [pc, #20]    bottom[7]
  bottom[1] = 0xE5D00000;  // ldrb r0, [r0]
  bottom[2] = 0xE3500000;  // cmp r0, #0
  bottom[3] = 0x059FF00C;  // ldreq pc, [pc, #12]  bottom[8]
  bottom[4] = 0xE59400DC;  // ldr r0, [r4, #0xdc]
  bottom[5] = 0xE59FF008;  // ldr pc, [pc, #8]     bottom[9]
  bottom[6] = 0;
  bottom[7] = reinterpret_cast<uint32_t>(&gpu::gBottomVisible);
  bottom[8] = OrigToHost(kDrawDone);
  bottom[9] = OrigToHost(kDrawBottom + 4);
  static_assert(sizeof(gpu::gBottomVisible) == 1);
  Replace(kDrawBottom, 0xE59400DC,
          EncodeBranch(OrigToHost(kDrawBottom),
                       reinterpret_cast<uint32_t>(bottom)));
}

}  // namespace sm3dl
