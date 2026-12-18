#include "menu.h"

namespace oot3d::menu {
namespace {

// EStdKey scan codes (e32keys.h), spelled out so the model builds on a host.
constexpr int kKeyEnter = 0x03, kKeyLeft = 0x0E, kKeyRight = 0x0F, kKeyUp = 0x10,
              kKeyDown = 0x11;
constexpr int kKeySelect = 0xA7;  // navigation key centre
constexpr int kKeyRightSoft = 0xA5, kKeyEnd = 0xC5, kKeyBackspace = 0x01;

}  // namespace

void Menu::Open(const Settings& current) {
  settings_ = current;
  selected_ = kVolume;
  confirm_quit_ = false;
  open_ = true;
  ++version_;
}

void Menu::Select(int row) {
  if (row != selected_) {
    selected_ = row;
    ++version_;
  }
}

Action Menu::StepVolume(int step) {
  Select(kVolume);
  if (confirm_quit_) confirm_quit_ = false;
  const int level = settings_.volume + step;
  settings_.volume = level < 0 ? 0 : level > kVolumeSteps ? kVolumeSteps : level;
  ++version_;
  return Action::Changed;
}

Action Menu::Activate(int row) {
  Select(row);
  if (row != kQuit && confirm_quit_) {
    confirm_quit_ = false;
    ++version_;
  }
  switch (row) {
    case kFps:
      settings_.show_fps = (settings_.show_fps + 1) % 3;
      break;
    case kPerf:
      settings_.perf_log = !settings_.perf_log;
      break;
    case kProfile:
      settings_.cpu_profile = !settings_.cpu_profile;
      break;
    case kVolume:
      // One key cycles through every level.
      settings_.volume = settings_.volume == kVolumeSteps ? 0 : settings_.volume + 1;
      break;
    case kQuit:
      if (!confirm_quit_) {
        confirm_quit_ = true;
        ++version_;
        return Action::None;
      }
      open_ = false;
      return Action::Quit;
    default:
      return Action::None;
  }
  ++version_;
  return Action::Changed;
}

Action Menu::Tap(int x, int y) {
  if (!open_) return Action::None;
  if (!kPanel.Contains(x, y)) {
    open_ = false;
    return Action::Resume;
  }
  for (int row = 0; row < kRows; ++row) {
    const Rect r = RowRect(row);
    if (!r.Contains(x, y)) continue;
    if (row == kVolume) return StepVolume(x < VolumeLevelX() ? -1 : 1);
    return Activate(row);
  }
  return Action::None;
}

Action Menu::Key(int scan_code) {
  if (!open_) return Action::None;
  switch (scan_code) {
    case kKeyUp:
      Select((selected_ + kRows - 1) % kRows);
      return Action::None;
    case kKeyDown:
      Select((selected_ + 1) % kRows);
      return Action::None;
    case kKeyLeft:
    case kKeyRight:
      if (selected_ != kVolume) return Action::None;
      return StepVolume(scan_code == kKeyLeft ? -1 : 1);
    case kKeyEnter:
    case kKeySelect:
      return Activate(selected_);
    case kKeyEnd:
    case kKeyRightSoft:
    case kKeyBackspace:
      open_ = false;
      return Action::Resume;
    default:
      return Action::None;
  }
}

}  // namespace oot3d::menu
