#include "menu.h"

#include <cassert>

using namespace oot3d::menu;

namespace {

void TapRow(Menu& m, int row, Action expect) {
  const Rect r = RowRect(row);
  assert(m.Tap(r.x + r.w / 2, r.y + r.h / 2) == expect);
}

}  // namespace

int main() {
  Menu m;
  assert(!m.IsOpen() && m.Tap(320, 180) == Action::None);
  m.Open({1, false, false, 2});
  assert(m.IsOpen() && m.selected() == kVolume);

  // Taps cycle the switches.
  TapRow(m, kFps, Action::Changed);
  assert(m.settings().show_fps == 2);
  TapRow(m, kFps, Action::Changed);
  assert(m.settings().show_fps == 0);
  TapRow(m, kPerf, Action::Changed);
  TapRow(m, kProfile, Action::Changed);
  assert(m.settings().perf_log && m.settings().cpu_profile && m.IsOpen());

  // Quitting takes a second tap; anything else in between cancels it.
  TapRow(m, kQuit, Action::None);
  assert(m.confirming_quit() && m.IsOpen());
  TapRow(m, kPerf, Action::Changed);
  assert(!m.confirming_quit());
  TapRow(m, kQuit, Action::None);
  TapRow(m, kQuit, Action::Quit);
  assert(!m.IsOpen());

  // Volume: left of the level lowers, right of it raises, within 0..10.
  m.Open({0, false, false, 2});
  const Rect v = RowRect(kVolume);
  const int vy = v.y + v.h / 2;
  assert(m.Tap(VolumeMinusX(), vy) == Action::Changed && m.settings().volume == 1);
  assert(m.Tap(v.x + 4, vy) == Action::Changed && m.settings().volume == 0);
  assert(m.Tap(VolumeMinusX(), vy) == Action::Changed && m.settings().volume == 0);
  for (int i = 0; i < 12; ++i) m.Tap(VolumePlusX(), vy);
  assert(m.settings().volume == kVolumeSteps && m.IsOpen());
  assert(VolumeMinusX() < VolumeLevelX() && VolumeLevelX() < VolumePlusX());

  // Keys: up and down wrap, the centre key activates, End resumes.
  m.Open({0, false, false, 3});
  const auto before = m.version();
  assert(m.Key(0x11) == Action::None && m.selected() == kQuit && m.version() != before);
  assert(m.Key(0x11) == Action::None && m.selected() == kFps);
  assert(m.Key(0xA7) == Action::Changed && m.settings().show_fps == 1);
  assert(m.Key(0x10) == Action::None && m.selected() == kQuit);
  // Left and right step the volume only on its row; the centre key cycles it.
  assert(m.Key(0x0F) == Action::None && m.settings().volume == 3);
  assert(m.Key(0x10) == Action::None && m.selected() == kVolume);
  assert(m.Key(0x0E) == Action::Changed && m.settings().volume == 2);
  assert(m.Key(0x0F) == Action::Changed && m.settings().volume == 3);
  m.Open({0, false, false, kVolumeSteps});
  assert(m.Key(0xA7) == Action::Changed && m.settings().volume == 0);
  assert(m.Key(0xC5) == Action::Resume && !m.IsOpen());

  // A tap outside the panel resumes.
  m.Open({});
  assert(m.Tap(5, 5) == Action::Resume && !m.IsOpen());
  // Panel fits the screen.
  assert(kPanel.y >= 0 && kPanel.y + kPanelH <= 360);
}
