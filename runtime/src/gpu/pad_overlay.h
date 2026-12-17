#pragma once

#include <GLES2/gl2.h>

#include "controls.h"

namespace oot3d::gpu {

// White translucent touch controls, drawn 1:1 on the 640 x 360 panel from an
// antialiased atlas built once. Vertices go to a buffer object only when the
// controls change.
class PadOverlay {
 public:
  void Init(std::uint16_t* scratch);
  void Draw(const input::Controls& controls, bool sideways);

 private:
  static constexpr int kMaxQuads = 24;
  GLuint atlas_ = 0;
  GLuint buffer_ = 0;
  GLfloat vertices_[kMaxQuads * 6 * 4] = {};
  int count_ = -1;  // floats in the buffer; -1 before the first upload
};

}  // namespace oot3d::gpu
