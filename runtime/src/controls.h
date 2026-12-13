// Touch layout in a 640 x 360 landscape viewport.
#pragma once

#include "input.h"

namespace oot3d::input {

enum class Action { Down, Move, Up };

enum Icon {
  A,
  B,
  X,
  Y,
  L,
  R,
  Start,
  Select,
  Screens,
  Hide,
  Stick,
  Cap,
  Cross,
  Count
};

struct Control {
  Icon icon;
  int x, y, radius;
  std::uint32_t button;
};

inline constexpr int kCircleMax = 0x9a;
inline constexpr Control kStickControl{Stick, 94, 257, 69, 0};
inline constexpr Control kCrossControl{Cross, 97, 132, 45, 0};
inline constexpr Control kControls[] = {
    {A, 595, 245, 31, kA},
    {B, 533, 301, 29, kB},
    {X, 535, 186, 26, kX},
    {Y, 477, 241, 26, kY},
    {L, 42, 45, 26, kL},
    {R, 598, 45, 26, kR},
    {Start, 367, 327, 22, kStart},
    {Select, 273, 327, 22, kSelect},
    kStickControl,
    kCrossControl,
    {Screens, 39, 327, 22, 0},
    {Hide, 602, 327, 19, 0},
};

struct Pad {
  std::uint32_t buttons = 0;
  int x = 0, y = 0;
};

class Controls {
 public:
  void Pointer(Action action, int id, int x, int y, bool on_lcd = false,
               int bx = 0, int by = 0);
  void Cancel();
  void Toggle();

  bool Bottom() const { return bottom_; }

  bool Visible(Icon icon) const;
  Control Placement(Control control) const;

  Pad Read() const { return pad_; }

 private:
  enum class Role { Free, Stick, Buttons, Cross, Touch };

  struct Finger {
    Role role = Role::Free;
    std::uint32_t buttons = 0;
  };

  Finger fingers_[10]{};
  Pad pad_{};
  bool bottom_ = false;
  bool hidden_ = false;
  void Publish();
};

void SetPad(Pad pad);
void ReleaseKeys();

}  // namespace oot3d::input
