// Host input shared between the GPU thread, which owns the window and feeds
// events in, and the hid:USER sampler, which reads a consistent snapshot.
#pragma once

#include <cstdint>

namespace sm3dl::input {

// 3DS PAD bits (3dbrew "HID Shared Memory").
enum Button : std::uint32_t {
  kA = 1u << 0,
  kB = 1u << 1,
  kSelect = 1u << 2,
  kStart = 1u << 3,
  kDRight = 1u << 4,
  kDLeft = 1u << 5,
  kDUp = 1u << 6,
  kDDown = 1u << 7,
  kR = 1u << 8,
  kL = 1u << 9,
  kX = 1u << 10,
  kY = 1u << 11,
};

// A native EStdKey scan code went down or up. Returns false for keys the
// game does not see.
bool Key(int scan_code, bool down);

// The camera key held as L, half pressed (focus) or fully. Each stage is
// tracked apart, so releasing one leaves the other held.
enum class HardKey { kCameraFocus, kCameraShutter, kCount };
void SetHardKey(HardKey key, bool down);

// A bottom-screen touch in its 320x240 pixels; `down` false lifts it.
void Touch(bool down, int x, int y);

struct State {
  std::uint32_t buttons;  // without circle pad direction bits
  std::int16_t circle_x;  // -0x9A..0x9A, right positive
  std::int16_t circle_y;  // up positive
  bool touch;
  std::uint16_t touch_x;
  std::uint16_t touch_y;
};

State Snapshot();

}  // namespace sm3dl::input
