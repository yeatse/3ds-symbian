#include "controls.h"

namespace oot3d::input {

namespace {

// Default key map for the EKA2L1 keyboard bindings and Bluetooth keyboards.
// Arrows drive the circle pad at full deflection.
enum ScanCode : int {
  kLeftArrow = 0x0E,
  kRightArrow = 0x0F,
  kUpArrow = 0x10,
  kDownArrow = 0x11,
  kAsterisk = 0x2A,
  kHash = 0x7F,
  kDevice1 = 0xA5,  // right soft key
  kDevice3 = 0xA7,  // select / Enter
  kApplication0 = 0xB4,  // EKA2L1 application shortcut 0
  kApplication1 = 0xB5,  // EKA2L1 application shortcut 1
  kEnter = 0x03,
};

enum Stick : std::uint32_t {
  kStickLeft = 1u << 0,
  kStickRight = 1u << 1,
  kStickUp = 1u << 2,
  kStickDown = 1u << 3,
};

struct Mapping {
  int scan_code;
  std::uint32_t buttons;
  std::uint32_t stick;
};

constexpr Mapping kMap[] = {
    {kDevice3, kA, 0},       {'1', kB, 0},          {'2', kX, 0},
    {'3', kY, 0},            {'4', kL, 0},          {'6', kR, 0},
    {'5', kA, 0},            {'0', kStart, 0},      {kDevice1, kStart, 0},
    {kAsterisk, kSelect, 0}, {kHash, kSelect, 0},   {kEnter, kA, 0},
    {'8', kDUp, 0},          {'7', kDLeft, 0},      {'9', kDRight, 0},
    {kApplication0, kDDown, 0}, {kApplication1, kDUp, 0},
    {kLeftArrow, 0, kStickLeft},   {kRightArrow, 0, kStickRight},
    {kUpArrow, 0, kStickUp},       {kDownArrow, 0, kStickDown},
};

constexpr std::uint32_t kHardButton[] = {kL, kL, kR, kR};
static_assert(sizeof(kHardButton) / sizeof(kHardButton[0]) ==
              static_cast<int>(HardKey::kCount));
// Snapshots a click stays down for: hid:USER samples at 60 Hz.
constexpr std::uint32_t kClickSamples = 4;

std::uint32_t gHardHeld = 0;  // one bit per HardKey
std::uint32_t gHardClicks[static_cast<int>(HardKey::kCount)] = {};

std::uint32_t HardButtons() {
  const std::uint32_t held = __atomic_load_n(&gHardHeld, __ATOMIC_SEQ_CST);
  std::uint32_t buttons = 0;
  for (int i = 0; i < static_cast<int>(HardKey::kCount); ++i) {
    std::uint32_t clicks = __atomic_load_n(&gHardClicks[i], __ATOMIC_SEQ_CST);
    while (clicks &&
           !__atomic_compare_exchange_n(&gHardClicks[i], &clicks, clicks - 1, false,
                                        __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
    }
    if (held >> i & 1 || clicks) buttons |= kHardButton[i];
  }
  return buttons;
}

std::uint32_t gButtons = 0;
std::uint32_t gPad = 0;  // 12 buttons and two biased 10-bit axes
std::uint32_t gStick = 0;
std::uint32_t gTouch = 0;  // bit 31 down, x in bits 0-15, y in 16-30

std::int16_t Axis(std::uint32_t stick, std::uint32_t negative, std::uint32_t positive) {
  const int value = (stick & positive ? kCircleMax : 0) - (stick & negative ? kCircleMax : 0);
  return static_cast<std::int16_t>(value);
}

void Update(std::uint32_t* word, std::uint32_t bits, bool down) {
  if (down) {
    __atomic_or_fetch(word, bits, __ATOMIC_SEQ_CST);
  } else {
    __atomic_and_fetch(word, ~bits, __ATOMIC_SEQ_CST);
  }
}

}  // namespace

bool Key(int scan_code, bool down) {
  bool known = false;
  for (const Mapping& m : kMap) {
    if (m.scan_code == scan_code) {
      Update(&gButtons, m.buttons, down);
      Update(&gStick, m.stick, down);
      known = true;
    }
  }
  return known;
}

void Touch(bool down, int x, int y) {
  x = x < 0 ? 0 : x > 319 ? 319 : x;
  y = y < 0 ? 0 : y > 239 ? 239 : y;
  const std::uint32_t value =
      down ? 1u << 31 | static_cast<std::uint32_t>(y) << 16 | static_cast<std::uint32_t>(x) : 0;
  __atomic_store_n(&gTouch, value, __ATOMIC_SEQ_CST);
}

void SetHardKey(HardKey key, bool down) {
  Update(&gHardHeld, 1u << static_cast<int>(key), down);
}

void ClickHardKey(HardKey key) {
  __atomic_store_n(&gHardClicks[static_cast<int>(key)], kClickSamples, __ATOMIC_SEQ_CST);
}

bool HardKeysHeld() {
  if (__atomic_load_n(&gHardHeld, __ATOMIC_SEQ_CST)) return true;
  for (auto& clicks : gHardClicks) {
    if (__atomic_load_n(&clicks, __ATOMIC_SEQ_CST)) return true;
  }
  return false;
}

namespace {
constexpr std::uint32_t kRemoteLogSize = 16;
// Each slot holds its sequence number above the action, so a reader can tell
// a slot that is not written yet or already reused.
std::uint32_t gRemoteLog[kRemoteLogSize] = {};
std::uint32_t gRemoteNext = 0;
}  // namespace

void RemoteVolumeUp(RemoteAction action) {
  if (action == RemoteAction::kClick) {
    ClickHardKey(HardKey::kVolumeUpRemote);
  } else {
    SetHardKey(HardKey::kVolumeUpRemote, action == RemoteAction::kPress);
  }
  const std::uint32_t seq = __atomic_fetch_add(&gRemoteNext, 1, __ATOMIC_SEQ_CST);
  __atomic_store_n(&gRemoteLog[seq % kRemoteLogSize],
                   (seq + 1) << 4 | static_cast<std::uint32_t>(action), __ATOMIC_SEQ_CST);
}

bool NextRemoteEvent(std::uint32_t* cursor, RemoteAction* action) {
  const std::uint32_t next = __atomic_load_n(&gRemoteNext, __ATOMIC_SEQ_CST);
  if (next - *cursor > kRemoteLogSize) *cursor = next - kRemoteLogSize;
  if (*cursor == next) return false;
  const std::uint32_t slot = __atomic_load_n(&gRemoteLog[*cursor % kRemoteLogSize], __ATOMIC_SEQ_CST);
  if (slot >> 4 != *cursor + 1) return false;  // still being written
  *action = static_cast<RemoteAction>(slot & 15);
  ++*cursor;
  return true;
}

void SetPad(Pad pad) {
  const auto word = pad.buttons |
                    (static_cast<std::uint32_t>(pad.x + 512) << 12) |
                    (static_cast<std::uint32_t>(pad.y + 512) << 22);
  __atomic_store_n(&gPad, word, __ATOMIC_RELEASE);
}

void ReleaseKeys() {
  __atomic_store_n(&gButtons, 0u, __ATOMIC_SEQ_CST);
  __atomic_store_n(&gStick, 0u, __ATOMIC_SEQ_CST);
  __atomic_store_n(&gHardHeld, 0u, __ATOMIC_SEQ_CST);
  for (auto& clicks : gHardClicks) __atomic_store_n(&clicks, 0u, __ATOMIC_SEQ_CST);
}

State Snapshot() {
  State s;
  s.buttons = __atomic_load_n(&gButtons, __ATOMIC_SEQ_CST) | HardButtons();
  const std::uint32_t stick = __atomic_load_n(&gStick, __ATOMIC_SEQ_CST);
  s.circle_x = Axis(stick, kStickLeft, kStickRight);
  s.circle_y = Axis(stick, kStickDown, kStickUp);
  if (s.circle_x && s.circle_y) {  // keep diagonals on the rim
    s.circle_x = static_cast<std::int16_t>(s.circle_x * 181 / 256);
    s.circle_y = static_cast<std::int16_t>(s.circle_y * 181 / 256);
  }
  const auto pad = __atomic_load_n(&gPad, __ATOMIC_ACQUIRE);
  s.buttons |= pad & 0xfff;
  if (pad && !stick) {
    s.circle_x = static_cast<int>((pad >> 12) & 1023) - 512;
    s.circle_y = static_cast<int>(pad >> 22) - 512;
  }
  const std::uint32_t touch = __atomic_load_n(&gTouch, __ATOMIC_SEQ_CST);
  s.touch = touch >> 31;
  s.touch_x = static_cast<std::uint16_t>(touch & 0xFFFF);
  s.touch_y = static_cast<std::uint16_t>(touch >> 16 & 0x7FFF);
  return s;
}

}  // namespace oot3d::input
