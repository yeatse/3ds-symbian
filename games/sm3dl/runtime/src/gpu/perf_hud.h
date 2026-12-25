// Bitmap font overlay for the optional on-screen FPS/metrics HUD.
#pragma once

#include <GLES2/gl2.h>

#include <cstdint>

#include "gpu/perf_hud_layout.h"

namespace sm3dl::gpu {

class PerfHud {
 public:
  void Init(std::uint16_t* scratch);
  void Draw(const char* line1, const char* line2, bool sideways);

 private:
  GLuint atlas_ = 0;
};

}  // namespace sm3dl::gpu
