#include "controls.h"

#include <cassert>

using namespace oot3d::input;

int main() {
  Controls c;
  auto press = [&](int id, int x, int y) {
    c.Pointer(Action::Down, id, x, y);
  };
  auto release = [&](int id) {
    c.Pointer(Action::Up, id, 0, 0);
  };
  assert(c.Layout() == ScreenLayout::Top && c.ShowsTop() && !c.ShowsBottom());
  assert(!Snapshot().buttons && !Snapshot().circle_x);

  // Stick: dead zone, proportional travel, full deflection on the rim.
  press(0, kStickHomeX, kStickHomeY);
  assert(!Snapshot().circle_x);
  c.Pointer(Action::Move, 0, kStickHomeX + 27, kStickHomeY);
  assert(Snapshot().circle_x > 65 && Snapshot().circle_x < 90);
  c.Pointer(Action::Move, 0, kStickHomeX + 400, kStickHomeY - 400);
  assert(Snapshot().circle_x == 108 && Snapshot().circle_y == 108);

  // Buttons alongside the stick, and sliding from A to B.
  press(1, 592, 230);
  press(2, 46, 34);
  assert(Snapshot().buttons == (kA | kL));
  c.Pointer(Action::Move, 1, 546, 276);
  assert(Snapshot().buttons == (kB | kL));
  // A second stick finger is ignored.
  press(3, kStickHomeX, kStickHomeY);
  release(3);
  assert(Snapshot().circle_x == 108);
  release(0);
  assert(!Snapshot().circle_x && Snapshot().buttons == (kB | kL));
  Key('1', true);
  release(1);
  release(2);
  assert(Snapshot().buttons == kB);
  ReleaseKeys();

  // A touch away from the ring floats the stick under the finger.
  press(0, 200, 180);
  assert(c.StickX() == 200 && c.StickY() == 180 && !Snapshot().circle_x);
  c.Pointer(Action::Move, 0, 200, 130);
  assert(Snapshot().circle_y == kCircleMax && !Snapshot().circle_x);
  release(0);
  assert(c.StickX() == kStickHomeX && !Snapshot().circle_y);
  // Select, the cross and the screen switch are gone.
  press(0, 97, 132);
  press(1, 273, 327);
  assert(!Snapshot().buttons);
  c.Cancel();

  // Bottom screen: touches on it reach the game, A and B sit beside it.
  c.NextLayout();
  assert(c.Layout() == ScreenLayout::Bottom && !c.ShowsTop() && c.ShowsBottom());
  Control placed;
  assert(c.Place(A, &placed) && !c.Place(X, &placed) && !c.Place(Stick, &placed));
  c.Pointer(Action::Down, 3, 180, 220, true, 33, 80);
  c.Pointer(Action::Down, 4, 180, 220, true, 123, 21);
  assert(Snapshot().touch && Snapshot().touch_x == 33);
  release(4);
  assert(Snapshot().touch);
  press(1, 606, 196);
  assert(Snapshot().buttons == kA && Snapshot().touch);
  c.Pointer(Action::Move, 3, 40, 180);
  assert(!Snapshot().touch && Snapshot().buttons == kA);
  c.Pointer(Action::Move, 3, 100, 180, true, 10, 120);
  assert(Snapshot().touch_x == 10);

  // Stacked: both screens, the full control set around them.
  c.NextLayout();
  assert(c.Layout() == ScreenLayout::Stacked && c.ShowsTop() && c.ShowsBottom());
  assert(!Snapshot().buttons && !Snapshot().touch);
  assert(c.Place(X, &placed) && c.Place(Stick, &placed));
  c.Pointer(Action::Down, 2, 320, 270, true, 160, 120);
  assert(Snapshot().touch && Snapshot().touch_x == 160);
  press(0, kStickHomeX + 50, kStickHomeY);
  assert(Snapshot().circle_x == kCircleMax);
  c.Cancel();
  c.NextLayout();
  assert(c.Layout() == ScreenLayout::Top);

  // The eye hides everything but itself.
  press(0, 22, 340);
  press(1, 592, 230);
  assert(c.Hidden() && !Snapshot().buttons && c.Place(Hide, &placed) &&
         !c.Place(A, &placed));
  press(0, 22, 340);
  press(0, 592, 230);
  assert(Snapshot().buttons == kA);
  c.Cancel();
  assert(!Snapshot().buttons);
}
