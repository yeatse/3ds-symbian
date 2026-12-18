// The in-game menu opened by the End key: runtime diagnostics switches and
// quitting. Logical 640 x 360 landscape coordinates, like the controls.
#pragma once

#include <cstdint>

namespace oot3d::menu {

struct Settings {
  int show_fps = 0;  // 0 off, 1 FPS, 2 with the breakdown line
  bool perf_log = false;
  bool cpu_profile = false;
};

enum Row { kFps, kPerf, kProfile, kResume, kQuit, kRows };

enum class Action { None, Changed, Resume, Quit };

struct Rect {
  int x, y, w, h;
  bool Contains(int px, int py) const {
    return px >= x && px < x + w && py >= y && py < y + h;
  }
};

inline constexpr int kPanelW = 360, kRowH = 48, kPad = 8;
inline constexpr int kPanelH = kPad + kRows * kRowH + kPad;
inline constexpr Rect kPanel{(640 - kPanelW) / 2, (360 - kPanelH) / 2, kPanelW, kPanelH};

inline Rect RowRect(int row) {
  return {kPanel.x + kPad, kPanel.y + kPad + row * kRowH + 2, kPanelW - 2 * kPad, kRowH - 4};
}

class Menu {
 public:
  bool IsOpen() const { return open_; }
  void Open(const Settings& current);
  void Close() { open_ = false; }

  // A finger lifted at (x, y); taps outside the panel resume the game.
  Action Tap(int x, int y);
  // Key down with its EStdKey scan code.
  Action Key(int scan_code);

  const Settings& settings() const { return settings_; }
  int selected() const { return selected_; }
  // Quit waits for a second confirmation.
  bool confirming_quit() const { return confirm_quit_; }
  // Changes whenever the panel would look different.
  std::uint32_t version() const { return version_; }

 private:
  Action Activate(int row);
  void Select(int row);

  Settings settings_;
  int selected_ = kResume;
  bool open_ = false;
  bool confirm_quit_ = false;
  std::uint32_t version_ = 0;
};

}  // namespace oot3d::menu
