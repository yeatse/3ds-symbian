// The progress screen shown while programs are prepared at startup.
#pragma once

#include <GLES2/gl2.h>

namespace sm3dl::gpu {

class WarmupScreen {
 public:
  ~WarmupScreen();
  // Draws over a cleared window with the presenter's program bound.
  void Draw(unsigned done, unsigned total, bool sideways);

 private:
  GLuint texture_ = 0;
};

}  // namespace sm3dl::gpu
