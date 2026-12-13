#include "controls.h"

#include <cmath>

namespace oot3d::input {

bool Controls::Visible(Icon icon) const {
  if (icon == Screens) {
    return true;
  }
  if (bottom_) {
    return !hidden_ &&
           (icon == A || icon == B || icon == Start || icon == Select);
  }
  return !hidden_ || icon == Hide;
}

// Leave the entire 480 x 360 touch screen free, including its edges.
Control Controls::Placement(Control control) const {
  if (bottom_) {
    switch (control.icon) {
      case A:
        return {A, 600, 218, 29, kA};
      case B:
        return {B, 600, 292, 29, kB};
      case Start:
        return {Start, 39, 181, 22, kStart};
      case Select:
        return {Select, 39, 251, 22, kSelect};
      default:
        break;
    }
  }
  return control;
}

void Controls::Publish() {
  pad_.buttons = 0;
  for (auto& f : fingers_) {
    pad_.buttons |= f.buttons;
  }
  SetPad(pad_);
}

void Controls::Cancel() {
  for (auto& f : fingers_) {
    f = {};
  }
  pad_ = {};
  Publish();
  Touch(false, 0, 0);
}

void Controls::Toggle() {
  Cancel();
  bottom_ = !bottom_;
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
      pad_.x = pad_.y = 0;
    }
    f = {};
    Publish();
  }
  if (action == Action::Up ||
      (action == Action::Move && f.role == Role::Free)) {
    return;
  }
  Control hit{Count, 0, 0, 0, 0};
  int best = 100000;
  for (const auto& control : kControls) {
    const auto c = Placement(control);
    if (!Visible(c.icon)) {
      continue;
    }
    const int d = (x - c.x) * (x - c.x) + (y - c.y) * (y - c.y);
    const int r = c.radius + 5;
    if (d <= r * r && d < best) {
      hit = c;
      best = d;
    }
  }
  if (action == Action::Down) {
    if (hit.icon == Screens) {
      Toggle();
      return;
    }
    if (hit.icon == Hide) {
      Cancel();
      hidden_ = !hidden_;
      return;
    }
    if (bottom_ && on_lcd) {
      f.role = Role::Touch;
    } else if (hit.icon == Stick) {
      f.role = Role::Stick;
    } else if (hit.icon == Cross) {
      f.role = Role::Cross;
    } else if (hit.button) {
      f.role = Role::Buttons;
    } else {
      return;
    }
    if (f.role != Role::Buttons) {
      for (auto& other : fingers_) {
        if (&other != &f && other.role == f.role) {
          f = {};
          return;
        }
      }
    }
  }
  if (f.role == Role::Touch) {
    Touch(on_lcd, bx, by);
    return;
  }
  if (f.role == Role::Stick) {
    const int dx = x - kStickControl.x, dy = kStickControl.y - y;
    const float length = std::sqrt(static_cast<float>(dx * dx + dy * dy));
    const float gain =
        length <= 8
            ? 0
            : kCircleMax * (length >= 55 ? 1.f : (length - 8) / 47) / length;
    pad_.x = static_cast<int>(dx * gain);
    pad_.y = static_cast<int>(dy * gain);
  } else if (f.role == Role::Cross) {
    const int dx = x - kCrossControl.x, dy = y - kCrossControl.y;
    f.buttons = 0;
    if (dx * dx + dy * dy <= 60 * 60) {
      if (dx < -13) {
        f.buttons |= kDLeft;
      }
      if (dx > 13) {
        f.buttons |= kDRight;
      }
      if (dy < -13) {
        f.buttons |= kDUp;
      }
      if (dy > 13) {
        f.buttons |= kDDown;
      }
    }
  } else {
    f.buttons = hit.button;
  }
  Publish();
}
}  // namespace oot3d::input
