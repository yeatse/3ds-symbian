// White text on black in an 8-bit grayscale bitmap, with the phone's own
// antialiased font.
#pragma once

#include <fbs.h>

#include <span>

namespace sm3dl::gpu {

enum class Align { Left, Center, Right };

struct Label {
  const char16_t* text;
  int x, y;  // y is the vertical center of the text
  Align align = Align::Left;
};

// Creates the bitmap and draws the labels.
void DrawLabels(CFbsBitmap& bitmap, int width, int height, int font_px,
                std::span<const Label> labels);

}  // namespace sm3dl::gpu
