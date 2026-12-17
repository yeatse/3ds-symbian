#include "controls.h"

#include <cmath>
#include <cstdlib>

namespace oot3d::input {

namespace {

// A touch this far outside a control's drawn edge still hits it.
constexpr int kSlop = 10;
// Stick travel: no output inside the dead zone, full deflection at kFull.
constexpr float kDead = 3, kFull = 48;

// Controls around the game screen: the stick and the A/B/X/Y diamond sit
// mirrored at mid height. The bottom screen layout keeps its 480 x 360
// picture clear and drops the stick, X and Y.
constexpr int kDiamondX = 640 - kStickHomeX, kDiamondY = kStickHomeY, kDiamondStep = 46;
constexpr Control kAround[] = {
    {A, kDiamondX + kDiamondStep, kDiamondY, 48, 48, kA},
    {B, kDiamondX, kDiamondY + kDiamondStep, 48, 48, kB},
    {X, kDiamondX, kDiamondY - kDiamondStep, 48, 48, kX},
    {Y, kDiamondX - kDiamondStep, kDiamondY, 48, 48, kY},
    {L, 46, 34, 66, 30, kL},       {R, 594, 34, 66, 30, kR},
    {Start, 640 - 36, 342, 50, 24, kStart},
    {Hide, 36, 342, 26, 26, 0},
    {Stick, kStickHomeX, kStickHomeY, 2 * kStickRadius, 2 * kStickRadius, 0},
};
constexpr Control kBesideBottom[] = {
    {A, 606, 144, 48, 48, kA},     {B, 606, 216, 48, 48, kB},
    {L, 42, 34, 60, 28, kL},       {R, 598, 34, 60, 28, kR},
    {Start, 640 - 36, 342, 50, 24, kStart},
    {Hide, 36, 342, 26, 26, 0},
};

template <int N>
bool Find(const Control (&table)[N], Icon icon, Control* out) {
  for (const auto& c : table) {
    if (c.icon == icon) {
      *out = c;
      return true;
    }
  }
  return false;
}

bool Inside(const Control& c, int x, int y, int slop) {
  const int dx = x - c.x, dy = y - c.y;
  if (c.w == c.h) {
    const int r = c.w / 2 + slop;
    return dx * dx + dy * dy <= r * r;
  }
  return std::abs(dx) <= c.w / 2 + slop && std::abs(dy) <= c.h / 2 + slop;
}

}  // namespace

bool Controls::Place(Icon icon, Control* out) const {
  if (hidden_ && icon != Hide) {
    return false;
  }
  const bool found = layout_ == ScreenLayout::Bottom ? Find(kBesideBottom, icon, out)
                                                     : Find(kAround, icon, out);
  if (found && icon == Stick) {
    out->x = stick_x_;
    out->y = stick_y_;
  }
  return found;
}

bool Controls::Hit(int x, int y, Control* out) const {
  int best = 1 << 30;
  bool any = false;
  for (int i = 0; i < Count; ++i) {
    Control c;
    if (i == Stick || !Place(static_cast<Icon>(i), &c) || !Inside(c, x, y, kSlop)) {
      continue;
    }
    const int d = (x - c.x) * (x - c.x) + (y - c.y) * (y - c.y);
    if (d < best) {
      best = d;
      *out = c;
      any = true;
    }
  }
  return any;
}

void Controls::Publish() {
  pad_.buttons = 0;
  for (auto& f : fingers_) {
    pad_.buttons |= f.buttons;
  }
  SetPad(pad_);
}

void Controls::ResetStick() {
  stick_x_ = kStickHomeX;
  stick_y_ = kStickHomeY;
  pad_.x = pad_.y = 0;
}

void Controls::Cancel() {
  for (auto& f : fingers_) {
    f = {};
  }
  pad_ = {};
  ResetStick();
  Publish();
  Touch(false, 0, 0);
}

void Controls::NextLayout() {
  Cancel();
  layout_ = layout_ == ScreenLayout::Top      ? ScreenLayout::Bottom
            : layout_ == ScreenLayout::Bottom ? ScreenLayout::Stacked
                                              : ScreenLayout::Top;
}

void Controls::Pointer(Action action, int id, int x, int y, bool on_lcd, int bx,
                       int by) {
  if (id < 0 || id >= 10) {
    return;
  }
  Finger& f = fingers_[id];
  if (action != Action::Move && f.role != Role::Free) {
    if (f.role == Role::Touch) {
      Touch(false, 0, 0);
    }
    if (f.role == Role::Stick) {
      ResetStick();
    }
    f = {};
    Publish();
  }
  if (action == Action::Up ||
      (action == Action::Move && f.role == Role::Free)) {
    return;
  }
  Control hit{Count, 0, 0, 0, 0, 0};
  const bool hit_any = Hit(x, y, &hit);
  if (action == Action::Down) {
    Control stick;
    if (hit_any && hit.icon == Hide) {
      Cancel();
      hidden_ = !hidden_;
      return;
    }
    if (hit_any && hit.button) {
      f.role = Role::Buttons;
    } else if (on_lcd && ShowsBottom()) {
      f.role = Role::Touch;
    } else if (Place(Stick, &stick) && x < 260 && y > 60) {
      f.role = Role::Stick;
    } else {
      return;
    }
    // One finger each drives the stick and the touch screen.
    if (f.role != Role::Buttons) {
      for (auto& other : fingers_) {
        if (&other != &f && other.role == f.role) {
          f = {};
          return;
        }
      }
    }
    if (f.role == Role::Stick) {
      // Inside the ring the stick stays put; elsewhere it centers under the
      // finger, kept fully on screen.
      const int dx = x - kStickHomeX, dy = y - kStickHomeY;
      const int r = kStickRadius + kSlop;
      if (dx * dx + dy * dy > r * r) {
        constexpr int kLow = kStickRadius + 4, kHigh = 360 - kStickRadius - 4;
        stick_x_ = x < kLow ? kLow : x;
        stick_y_ = y < kLow ? kLow : y > kHigh ? kHigh : y;
      }
    }
  }
  if (f.role == Role::Touch) {
    Touch(on_lcd, bx, by);
    return;
  }
  if (f.role == Role::Stick) {
    const float dx = static_cast<float>(x - stick_x_);
    const float dy = static_cast<float>(stick_y_ - y);
    const float length = std::sqrt(dx * dx + dy * dy);
    const float gain = length <= kDead ? 0
                       : length >= kFull
                           ? kCircleMax / length
                           : kCircleMax * (length - kDead) / (kFull - kDead) / length;
    pad_.x = static_cast<int>(dx * gain);
    pad_.y = static_cast<int>(dy * gain);
  } else {
    // Sliding between buttons follows the finger.
    f.buttons = hit_any ? hit.button : 0;
  }
  Publish();
}

}  // namespace oot3d::input
