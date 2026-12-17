// Touch controls and screen layouts in a 640 x 360 landscape viewport.
#pragma once

#include "input.h"

namespace oot3d::input {

enum class Action { Down, Move, Up };

// The call key cycles through these; Top is the default.
enum class ScreenLayout { Top, Bottom, Stacked };

enum Icon { A, B, X, Y, L, R, Start, Hide, Stick, Count };

struct Control {
  Icon icon;
  int x, y;  // center
  int w, h;  // round controls have w == h == diameter
  std::uint32_t button;
};

inline constexpr int kCircleMax = 0x9a;
inline constexpr int kStickRadius = 62;  // base ring
inline constexpr int kKnobRadius = 28;
inline constexpr int kStickHomeX = 104, kStickHomeY = 240;

struct Pad {
  std::uint32_t buttons = 0;
  int x = 0, y = 0;
};

class Controls {
 public:
  void Pointer(Action action, int id, int x, int y, bool on_lcd = false,
               int bx = 0, int by = 0);
  void Cancel();
  void NextLayout();

  ScreenLayout Layout() const { return layout_; }
  bool ShowsTop() const { return layout_ != ScreenLayout::Bottom; }
  bool ShowsBottom() const { return layout_ != ScreenLayout::Top; }
  bool Hidden() const { return hidden_; }

  // Where `icon` sits in the current layout; false when it is not shown.
  bool Place(Icon icon, Control* out) const;

  // The stick base follows a floating touch until it is released.
  int StickX() const { return stick_x_; }
  int StickY() const { return stick_y_; }

  Pad Read() const { return pad_; }

 private:
  enum class Role { Free, Stick, Buttons, Touch };

  struct Finger {
    Role role = Role::Free;
    std::uint32_t buttons = 0;
  };

  Finger fingers_[10]{};
  Pad pad_{};
  ScreenLayout layout_ = ScreenLayout::Top;
  bool hidden_ = false;
  int stick_x_ = kStickHomeX, stick_y_ = kStickHomeY;
  void Publish();
  void ResetStick();
  bool Hit(int x, int y, Control* out) const;
};

void SetPad(Pad pad);
void ReleaseKeys();

}  // namespace oot3d::input
