#include "menu.h"

namespace oot3d::menu {
namespace {

// EStdKey scan codes (e32keys.h), spelled out so the model builds on a host.
constexpr int kKeyEnter = 0x03, kKeyUp = 0x10, kKeyDown = 0x11;
constexpr int kKeySelect = 0xA7;  // navigation key centre
constexpr int kKeyRightSoft = 0xA5, kKeyEnd = 0xC5, kKeyBackspace = 0x01;

}  // namespace

void Menu::Open(const Settings& current) {
  settings_ = current;
  selected_ = kResume;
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
    case kResume:
      open_ = false;
      return Action::Resume;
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
    if (RowRect(row).Contains(x, y)) return Activate(row);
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
