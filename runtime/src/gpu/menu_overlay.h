// Draws the End key menu: the panel is rendered with the phone's own font
// into a luminance-alpha texture, again only when the menu changes.
#pragma once

#include <GLES2/gl2.h>

#include <cstdint>

#include "menu.h"

namespace oot3d::gpu {

class MenuOverlay {
 public:
  // Draws over the whole window with the presenter's program bound.
  void Draw(const menu::Menu& menu, bool sideways);

 private:
  bool Render(const menu::Menu& menu);

  GLuint texture_ = 0;
  std::uint32_t version_ = ~0u;
  bool failed_ = false;
};

}  // namespace oot3d::gpu
