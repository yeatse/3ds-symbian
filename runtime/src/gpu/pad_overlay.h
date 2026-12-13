#pragma once

#include <GLES2/gl2.h>

#include "controls.h"

namespace oot3d::gpu {

class PadOverlay {
 public:
  void Init(std::uint16_t* scratch);
  void Draw(const input::Controls& controls, bool sideways);

 private:
  GLuint atlas_ = 0;
};

}  // namespace oot3d::gpu
