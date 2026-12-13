#include "gpu/pad_overlay.h"

#include <cstdlib>
#include <initializer_list>

#include "audio/audio_out.h"
#include "audio/volume.h"

namespace oot3d::gpu {
namespace {

using namespace input;

constexpr int kTile = 48;
constexpr int kSide = kTile * 6;
static_assert(kSide * kSide <= 240 * 400 && Count * 2 + 2 <= 36);

// The pad shares the presenter's texture program. Generate the two atlas
// states once in its upload scratch space, then batch all controls in one draw.
constexpr unsigned char kLetters[][7] = {
    {14, 17, 17, 31, 17, 17, 17}, {30, 17, 17, 30, 17, 17, 30},
    {17, 17, 10, 4, 10, 17, 17},  {17, 17, 10, 4, 4, 4, 4},
    {16, 16, 16, 16, 16, 16, 31}, {30, 17, 17, 30, 20, 18, 17}};

bool Glyph(Icon icon, int x, int y) {
  int ax = std::abs(x), ay = std::abs(y);
  switch (icon) {
    case Start:
      return x >= -7 && x <= 10 && ay * 2 <= 11 - x;
    case Select:
      return ax < 10 && ay < 8 && (ax > 6 || ay > 4 || ax < 2);
    case Screens:
      return ax < 12 && ay > 0 && ay <= 14 && (ax > 8 || ay <= 3 || ay >= 12);
    case Hide:
      return (ax <= 12 && std::abs(ay * 2 + ax - 13) < 3) || x * x + y * y < 12;
    case Cross:
      return (ax < 3 && ay < 4) || (ax + ay <= 17 && (ax > 12 || ay > 12));
    case Stick:
      return (ax < 1 && ay >= 17) || (ay < 1 && ax >= 17);
    case Cap:
      return x * x + y * y < 90;
    default:
      return icon <= R && x >= -7 && x < 8 && y >= -10 && y < 11 &&
             (kLetters[icon][(y + 10) / 3] & (16 >> ((x + 7) / 3)));
  }
}

std::uint16_t Pixel(Icon icon, int x, int y, bool down) {
  const int d = x * x + y * y;
  if (icon == Cross) {
    const int ax = std::abs(x), ay = std::abs(y);
    if (ax > 21 || ay > 21 || (ax > 7 && ay > 7)) {
      return 0;
    }
    if (ax == 21 || ay == 21 || (ax >= 7 && ay >= 7)) {
      return 0xced9;
    }
  } else {
    if (d > 22 * 22) {
      return 0;
    }
    if (d > 20 * 20) {
      return down ? 0xafff : 0xdfeb;
    }
    if (d > 19 * 19) {
      return 0x0128;
    }
  }
  if (Glyph(icon, x, y)) {
    return down ? 0x034f : 0xfffe;
  }
  if (down) {
    return 0x6edd;
  }
  if (icon == Stick) {
    return 0x1234;
  }
  if (icon == A) {
    return 0x184a;
  }
  if (icon == B) {
    return 0x236a;
  }
  return 0x1238;
}
}  // namespace

void PadOverlay::Init(std::uint16_t* scratch) {
  for (int i = 0; i < kSide * kSide; ++i) {
    const int x = i % kSide, y = i / kSide;
    const int tile = x / kTile + (y / kTile) * 6;
    scratch[i] = tile < Count * 2
                     ? Pixel(static_cast<Icon>(tile % Count), x % kTile - 24,
                             y % kTile - 24, tile >= Count)
                 : tile == Count * 2 ? 0x123d
                                     : 0x6edf;
  }
  glGenTextures(1, &atlas_);
  glBindTexture(GL_TEXTURE_2D, atlas_);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, kSide, kSide, 0, GL_RGBA,
               GL_UNSIGNED_SHORT_4_4_4_4, scratch);
}

void PadOverlay::Draw(const Controls& controls, bool sideways) {
  GLfloat vertices[(sizeof(kControls) / sizeof(Control) + 1 +
                    audio::Volume::kSteps) *
                   6 * 4];
  int n = 0;
  auto rectangle = [&](int tile, int x, int y, int rx, int ry) {
    for (int corner : {0, 1, 2, 2, 1, 3}) {
      const int u = corner & 1, v = corner >> 1;
      const float px = (x + (u * 2 - 1) * rx) / 320.f - 1;
      const float py = 1 - (y + (v * 2 - 1) * ry) / 180.f;
      vertices[n++] = sideways ? py : px;
      vertices[n++] = sideways ? -px : py;
      vertices[n++] = (tile % 6 + u) / 6.f;
      vertices[n++] = (tile / 6 + v) / 6.f;
    }
  };
  auto quad = [&](Icon icon, int x, int y, int radius, bool down) {
    rectangle(icon + (down ? Count : 0), x, y, radius, radius);
  };
  const Pad pad = controls.Read();
  for (const auto& control : kControls) {
    const auto c = controls.Placement(control);
    if (!controls.Visible(c.icon)) {
      continue;
    }
    const bool pressed = c.icon == Cross ? (pad.buttons & 0xf0) != 0
                                         : (pad.buttons & c.button) != 0;
    quad(c.icon, c.x, c.y, c.radius,
         pressed || (c.icon == Screens && controls.Bottom()));
    if (c.icon == Stick) {
      quad(Cap, c.x + pad.x * 40 / kCircleMax, c.y - pad.y * 40 / kCircleMax,
           24, pad.x || pad.y);
    }
  }
  const int volume = audio::VolumeIndicator();
  if (volume >= 0) {
    for (int i = 0; i < audio::Volume::kSteps; ++i) {
      rectangle(Count * 2 + (i < volume), 257 + 14 * i, 24, 6, 9);
    }
  }
  glBindTexture(GL_TEXTURE_2D, atlas_);
  glEnable(GL_BLEND);
  glBlendEquation(GL_FUNC_ADD);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 16, vertices);
  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 16, vertices + 2);
  glDrawArrays(GL_TRIANGLES, 0, n / 4);
  glDisable(GL_BLEND);
}

}  // namespace oot3d::gpu
