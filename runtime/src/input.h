// Host input shared between the GPU thread, which owns the window and feeds
// events in, and the hid:USER sampler, which reads a consistent snapshot.
#pragma once

#include <cstdint>

namespace oot3d::input {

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

// Phone keys held as 3DS buttons: volume up is L, the camera key R. Each
// source is tracked apart, so releasing one leaves the others held.
enum class HardKey { kVolumeUp, kVolumeUpRemote, kCameraFocus, kCameraShutter, kCount };
void SetHardKey(HardKey key, bool down);
// RemCon may report a short press as one click: it holds for a few samples.
void ClickHardKey(HardKey key);
// True while any hard key holds its button.
bool HardKeysHeld();

// Volume up as RemCon reports it, from the audio thread: press and release
// hold L, a click taps it. Each report is queued for events.log.
enum class RemoteAction { kRelease, kPress, kClick };
void RemoteVolumeUp(RemoteAction action);
// The next queued report after *cursor, which starts at 0. Reports older
// than the last 16 are dropped.
bool NextRemoteEvent(std::uint32_t* cursor, RemoteAction* action);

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

}  // namespace oot3d::input
