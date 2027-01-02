#include "game_patches.h"

#include "gpu/renderer.h"
#include "runtime.h"

namespace ctr {

namespace {

// sead's frame procedure at 0x001CF14C runs one step of the game, then draws the
// left eye, the right eye and the bottom screen, and waits (0x001CF484) until
// two VBlanks have passed since the last picture. A step is 1/30 s.
constexpr uint32_t kDrawRightEye = 0x001CFAD8;  // ldr r0, [r4, #0xd8]
constexpr uint32_t kDrawBottom = 0x001CFB0C;    // ldr r0, [r4, #0xdc]
constexpr uint32_t kDrawDone = 0x001CFB40;

// A course freezes its pictures during changes of scene. Bytes 4 to 6 of that
// object ask for a copy of the left, right and bottom picture, which the next
// draw takes; bytes 7 to 9 say that the copy is there and covers the picture.
// Two places end that with strb rN, [r0, #7], then #8 and #9; rN is 0.
constexpr uint32_t kEndFreeze1 = 0x00163828;  // r5
constexpr uint32_t kEndFreeze2 = 0x00256914;  // r1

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

  // A bottom screen that was hidden has not taken its copy. Drop the request with
  // the rest, or the copy is made when the screen is shown, and covers it for good.
  Replace(kEndFreeze1, 0xE5C05007, 0xE1C050B6);      // strh r5, [r0, #6]
  Replace(kEndFreeze1 + 4, 0xE5C05008, 0xE1C050B8);  // strh r5, [r0, #8]
  Replace(kEndFreeze2, 0xE5C01007, 0xE1C010B6);      // strh r1, [r0, #6]
  Replace(kEndFreeze2 + 4, 0xE5C01008, 0xE1C010B8);  // strh r1, [r0, #8]
}

}  // namespace ctr
