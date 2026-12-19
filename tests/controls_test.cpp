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
  assert(c.Layout() == ScreenLayout::Top && !c.ShowsBottom());
  assert(!Snapshot().buttons && !Snapshot().circle_x);

  // Stick: dead zone, proportional travel, full deflection on the rim.
  press(0, kStickHomeX, kStickHomeY);
  assert(!Snapshot().circle_x);
  c.Pointer(Action::Move, 0, kStickHomeX + 27, kStickHomeY);
  assert(Snapshot().circle_x > 65 && Snapshot().circle_x < 90);
  c.Pointer(Action::Move, 0, kStickHomeX + 400, kStickHomeY - 400);
  assert(Snapshot().circle_x == 108 && Snapshot().circle_y == 108);

  // Buttons alongside the stick, and sliding from A to B.
  press(1, 582, 240);
  press(2, 46, 34);
  assert(Snapshot().buttons == (kA | kL));
  c.Pointer(Action::Move, 1, 536, 286);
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
  press(0, 220, 110);
  assert(c.StickX() == 220 && c.StickY() == 110 && !Snapshot().circle_x);
  c.Pointer(Action::Move, 0, 220, 60);
  assert(Snapshot().circle_y == kCircleMax && !Snapshot().circle_x);
  release(0);
  assert(c.StickX() == kStickHomeX && !Snapshot().circle_y);
  // Select, the cross and the screen switch are gone.
  press(0, 97, 132);
  press(1, 273, 327);
  assert(!Snapshot().buttons);
  c.Cancel();

  // Stacked: both screens, the full control set around them. Touches on
  // the bottom screen reach the game, one finger at a time.
  c.NextLayout();
  assert(c.Layout() == ScreenLayout::Stacked && c.ShowsBottom());
  assert(!Snapshot().buttons && !Snapshot().touch);
  Control placed;
  assert(c.Place(X, &placed) && c.Place(Stick, &placed));
  c.Pointer(Action::Down, 3, 320, 270, true, 160, 120);
  c.Pointer(Action::Down, 4, 330, 280, true, 170, 130);
  assert(Snapshot().touch && Snapshot().touch_x == 160);
  release(4);
  assert(Snapshot().touch);
  press(1, 582, 240);
  assert(Snapshot().buttons == kA && Snapshot().touch);
  c.Pointer(Action::Move, 3, 40, 180);
  assert(!Snapshot().touch && Snapshot().buttons == kA);
  c.Pointer(Action::Move, 3, 300, 260, true, 10, 120);
  assert(Snapshot().touch_x == 10);
  c.Cancel();
  press(0, kStickHomeX + 50, kStickHomeY);
  assert(Snapshot().circle_x == kCircleMax);
  c.Cancel();
  c.NextLayout();
  assert(c.Layout() == ScreenLayout::Top);

  // The eye hides everything but itself.
  press(0, 36, 342);
  press(1, 582, 240);
  assert(c.Hidden() && !Snapshot().buttons && c.Place(Hide, &placed) &&
         !c.Place(A, &placed));
  press(0, 36, 342);
  press(0, 582, 240);
  assert(Snapshot().buttons == kA);
  c.Cancel();
  assert(!Snapshot().buttons);

  // Phone keys: each source holds its button on its own; a click lasts four
  // samples.
  SetHardKey(HardKey::kVolumeUp, true);
  SetHardKey(HardKey::kVolumeUpRemote, true);
  SetHardKey(HardKey::kVolumeUp, false);
  assert(Snapshot().buttons == kL);
  SetHardKey(HardKey::kVolumeUpRemote, false);
  SetHardKey(HardKey::kCameraFocus, true);
  SetHardKey(HardKey::kCameraShutter, true);
  SetHardKey(HardKey::kCameraShutter, false);
  assert(Snapshot().buttons == kR);
  SetHardKey(HardKey::kCameraFocus, false);
  assert(!Snapshot().buttons);
  ClickHardKey(HardKey::kVolumeUpRemote);
  for (int i = 0; i < 4; ++i) assert(Snapshot().buttons == kL);
  assert(!Snapshot().buttons);
  SetHardKey(HardKey::kCameraShutter, true);
  ClickHardKey(HardKey::kVolumeUpRemote);
  ReleaseKeys();
  assert(!Snapshot().buttons);

  // RemCon reports hold L and queue up for events.log; a reader that falls
  // behind keeps the last sixteen.
  std::uint32_t cursor = 0;
  RemoteAction action;
  assert(!NextRemoteEvent(&cursor, &action));
  RemoteVolumeUp(RemoteAction::kPress);
  assert(HardKeysHeld() && Snapshot().buttons == kL);
  RemoteVolumeUp(RemoteAction::kRelease);
  assert(!HardKeysHeld());
  assert(NextRemoteEvent(&cursor, &action) && action == RemoteAction::kPress);
  assert(NextRemoteEvent(&cursor, &action) && action == RemoteAction::kRelease);
  assert(!NextRemoteEvent(&cursor, &action));
  for (int i = 0; i < 20; ++i) RemoteVolumeUp(RemoteAction::kClick);
  int queued = 0;
  while (NextRemoteEvent(&cursor, &action)) {
    assert(action == RemoteAction::kClick);
    ++queued;
  }
  assert(queued == 16 && HardKeysHeld());
  ReleaseKeys();
}
