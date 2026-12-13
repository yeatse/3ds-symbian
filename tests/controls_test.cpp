#include "controls.h"

#include <cassert>

#include <cmath>

using namespace oot3d::input;

int main() {
  Controls c;
  auto press = [&](int id, int x, int y) {
    c.Pointer(Action::Down, id, x, y);
  };
  auto release = [&](int id) {
    c.Pointer(Action::Up, id, 0, 0);
  };
  assert(!Snapshot().buttons && !Snapshot().circle_x);
  press(0, 100, 257);
  assert(!Snapshot().circle_x);
  c.Pointer(Action::Move, 0, 125, 257);
  assert(Snapshot().circle_x > 65 && Snapshot().circle_x < 90);
  c.Pointer(Action::Move, 0, 494, -143);
  assert(Snapshot().circle_x == 108 && Snapshot().circle_y == 108);
  press(1, 595, 245);
  press(2, 42, 45);
  assert(Snapshot().buttons == (kA | kL));
  c.Pointer(Action::Move, 1, 533, 301);
  assert(Snapshot().buttons == (kB | kL));
  press(3, 94, 255);
  release(3);
  assert(Snapshot().circle_x == 108);
  release(0);
  assert(!Snapshot().circle_x && Snapshot().buttons == (kB | kL));
  Key('1', true);
  release(1);
  release(2);
  assert(Snapshot().buttons == kB);
  ReleaseKeys();
  press(0, 119, 112);
  assert(Snapshot().buttons == (kDRight | kDUp));
  press(2, 39, 327);
  assert(!Snapshot().buttons && c.Bottom() && c.Visible(A) &&
         !c.Visible(Stick));
  c.Pointer(Action::Down, 3, 180, 220, true, 33, 80);
  c.Pointer(Action::Down, 4, 180, 220, true, 123, 21);
  assert(Snapshot().touch && Snapshot().touch_x == 33);
  release(4);
  assert(Snapshot().touch);
  press(1, 600, 218);
  assert(Snapshot().buttons == kA && Snapshot().touch);
  c.Pointer(Action::Move, 3, 40, 180);
  assert(!Snapshot().touch && Snapshot().buttons == kA);
  c.Pointer(Action::Move, 3, 100, 180, true, 10, 120);
  assert(Snapshot().touch_x == 10);
  c.Toggle();
  assert(!Snapshot().buttons);
  assert(!Snapshot().touch);
  press(0, 602, 327);
  press(1, 595, 245);
  assert(!Snapshot().buttons && c.Visible(Hide) && !c.Visible(A));
  press(0, 602, 327);
  press(0, 595, 245);
  assert(Snapshot().buttons == kA);
  c.Cancel();
  assert(!Snapshot().buttons);
}
