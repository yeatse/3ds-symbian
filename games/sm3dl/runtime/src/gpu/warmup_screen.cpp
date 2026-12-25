#include "gpu/warmup_screen.h"

#include <e32std.h>
#include <fbs.h>

#include <cstdint>
#include <cstdio>
#include <cstring>

#include "gpu/text_bitmap.h"

namespace sm3dl::gpu {
namespace {

// Centered on the 640 x 360 screen.
constexpr int kW = 480, kH = 160;
constexpr int kBarY = 60, kBarH = 10;
constexpr std::uint8_t kTrack = 0x38, kFill = 0xE0;

}  // namespace

WarmupScreen::~WarmupScreen() {
  if (texture_) glDeleteTextures(1, &texture_);
}

void WarmupScreen::Draw(unsigned done, unsigned total, bool sideways) {
  char digits[32];
  std::snprintf(digits, sizeof(digits), "%u / %u", done, total);
  char16_t count[32];
  for (int i = 0; (count[i] = static_cast<unsigned char>(digits[i])); ++i) {
  }
  const Label labels[] = {
      {u"Preparing shaders", 0, 30},
      {count, kW, 30, Align::Right},
      {u"This makes the game run more smoothly.", kW / 2, 100, Align::Center},
      {u"Please wait, it takes up to half a minute.", kW / 2, 130, Align::Center},
  };
  CFbsBitmap bitmap;
  DrawLabels(bitmap, kW, kH, 22, labels);
  bitmap.BeginDataAccess();
  auto* pixels = reinterpret_cast<std::uint8_t*>(bitmap.DataAddress());
  const int stride = CFbsBitmap::ScanLineLength(kW, EGray256);
  const int filled = total ? static_cast<int>(kW * done / total) : kW;
  for (int y = kBarY; y < kBarY + kBarH; ++y) {
    std::memset(pixels + y * stride, kTrack, kW);
    std::memset(pixels + y * stride, kFill, filled);
  }
  if (!texture_) glGenTextures(1, &texture_);
  glBindTexture(GL_TEXTURE_2D, texture_);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 4);  // as the bitmap's rows
  glTexImage2D(GL_TEXTURE_2D, 0, GL_LUMINANCE, kW, kH, 0, GL_LUMINANCE, GL_UNSIGNED_BYTE,
               pixels);
  bitmap.EndDataAccess(ETrue);

  constexpr float x = kW / 640.f, y = kH / 360.f;
  const GLfloat upright[] = {-x, y, 0, 0, x, y, 1, 0, -x, -y, 0, 1, x, -y, 1, 1};
  const GLfloat turned[] = {y, x, 0, 0, y, -x, 1, 0, -y, x, 0, 1, -y, -x, 1, 1};
  const GLfloat* quad = sideways ? turned : upright;
  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 16, quad);
  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 16, quad + 2);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

}  // namespace sm3dl::gpu
