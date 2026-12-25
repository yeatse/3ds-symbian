#include "gpu/pad_overlay.h"

#include <cmath>
#include <cstring>
#include <initializer_list>

#include "audio/audio_out.h"
#include "audio/volume.h"

namespace sm3dl::gpu {
namespace {

using namespace input;

// Atlas texels are luminance + alpha: white strokes over a faint dark rim,
// so the controls read on bright and dark scenes alike.
constexpr int kAtlasW = 256, kAtlasH = 310;
static_assert(kAtlasW * kAtlasH <= 240 * 400);

struct Sprite {
  int x, y, w, h;
};

enum SpriteId {
  kSpriteBase, kSpriteKnob, kSpriteKnobDown,
  kSpriteBtn, kSpriteBtnDown = kSpriteBtn + 4,  // A, B, X, Y
  kSpriteL = kSpriteBtnDown + 4, kSpriteLDown, kSpriteR, kSpriteRDown, kSpriteStart, kSpriteStartDown,
  kSpriteEye, kSpriteEyeOff, kSpriteVolOn, kSpriteVolOff, kSpriteCount
};

constexpr Sprite kSprites[kSpriteCount] = {
    {0, 0, 130, 130},   {130, 0, 62, 62},  {192, 0, 62, 62},
    {0, 130, 54, 54},   {54, 130, 54, 54}, {108, 130, 54, 54}, {162, 130, 54, 54},
    {0, 184, 54, 54},   {54, 184, 54, 54}, {108, 184, 54, 54}, {162, 184, 54, 54},
    {0, 238, 72, 36},   {72, 238, 72, 36}, {144, 238, 72, 36}, {0, 274, 72, 36},
    {72, 274, 56, 30},  {128, 274, 56, 30},
    {216, 130, 32, 32}, {216, 162, 32, 32},
    {184, 274, 8, 18},  {192, 274, 8, 18},
};

struct V2 {
  float x, y;
};

float Length(float x, float y) { return std::sqrt(x * x + y * y); }

float Clamp01(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }

// Pixel coverage of a shape from its signed distance (negative inside).
float Cover(float d) { return Clamp01(0.5f - d); }

float Segment(V2 p, V2 a, V2 b) {
  const float bx = b.x - a.x, by = b.y - a.y;
  const float px = p.x - a.x, py = p.y - a.y;
  const float t = Clamp01((px * bx + py * by) / (bx * bx + by * by));
  return Length(px - bx * t, py - by * t);
}

float RoundBox(V2 p, float hw, float hh, float r) {
  const float qx = std::fabs(p.x) - hw + r, qy = std::fabs(p.y) - hh + r;
  const float ox = qx > 0 ? qx : 0, oy = qy > 0 ? qy : 0;
  const float in = qx > qy ? qx : qy;
  return Length(ox, oy) + (in < 0 ? in : 0) - r;
}

// Glyph strokes as polylines in an 18 px tall box centered on the origin;
// a {99, 99} point starts a new line.
constexpr V2 kBreak{99, 99};
constexpr V2 kGlyphA[] = {{-6.5f, 9}, {0, -9}, {6.5f, 9}, kBreak, {-4, 3.5f}, {4, 3.5f}};
constexpr V2 kGlyphB[] = {{-5, 0}, {1.5f, 0}, {4.5f, -2}, {4.5f, -7}, {1.5f, -9},
                          {-5, -9}, {-5, 9}, {2, 9}, {5.5f, 6.5f}, {5.5f, 2.5f}, {2, 0}};
constexpr V2 kGlyphX[] = {{-6, -9}, {6, 9}, kBreak, {6, -9}, {-6, 9}};
constexpr V2 kGlyphY[] = {{-6.5f, -9}, {0, 0}, {6.5f, -9}, kBreak, {0, 0}, {0, 9}};
constexpr V2 kGlyphL[] = {{-4.5f, -9}, {-4.5f, 9}, {5, 9}};
constexpr V2 kGlyphR[] = {{-5, 9}, {-5, -9}, {1.5f, -9}, {5, -6.5f}, {5, -2.5f},
                          {1.5f, 0}, {-5, 0}, kBreak, {0, 0}, {5.5f, 9}};

template <int N>
float Strokes(V2 p, const V2 (&points)[N], float scale) {
  float best = 1e9f;
  for (int i = 0; i + 1 < N; ++i) {
    if (points[i].x == kBreak.x || points[i + 1].x == kBreak.x) continue;
    const V2 a{points[i].x * scale, points[i].y * scale};
    const V2 b{points[i + 1].x * scale, points[i + 1].y * scale};
    const float d = Segment(p, a, b);
    if (d < best) best = d;
  }
  return best;
}

float Glyph(int sprite, V2 p) {
  constexpr float kStroke = 1.3f;  // half width
  switch (sprite) {
    case kSpriteBtn + 0: case kSpriteBtnDown + 0: return Strokes(p, kGlyphA, 1) - kStroke;
    case kSpriteBtn + 1: case kSpriteBtnDown + 1: return Strokes(p, kGlyphB, 1) - kStroke;
    case kSpriteBtn + 2: case kSpriteBtnDown + 2: return Strokes(p, kGlyphX, 1) - kStroke;
    case kSpriteBtn + 3: case kSpriteBtnDown + 3: return Strokes(p, kGlyphY, 1) - kStroke;
    case kSpriteL: case kSpriteLDown: return Strokes(p, kGlyphL, 0.8f) - kStroke;
    case kSpriteR: case kSpriteRDown: return Strokes(p, kGlyphR, 0.8f) - kStroke;
    case kSpriteStart: case kSpriteStartDown: {
      // Right-pointing play triangle.
      const float a = -(p.x + 4.5f);
      const float b = (p.x * 0.5f + std::fabs(p.y) * 0.866f) - 2.6f;
      return (a > b ? a : b);
    }
    case kSpriteEye: case kSpriteEyeOff: {
      // Almond outline from two arcs, a pupil, and a slash when hidden.
      const float upper = std::fabs(Length(p.x, p.y + 9) - 13.5f);
      const float lower = std::fabs(Length(p.x, p.y - 9) - 13.5f);
      float d = (std::fabs(p.x) <= 9.5f ? (upper < lower ? upper : lower) : 1e9f) - 1.1f;
      const float pupil = Length(p.x, p.y) - 2.8f;
      if (pupil < d) d = pupil;
      if (sprite == kSpriteEyeOff) {
        const float slash = Segment(p, {-9, 9}, {9, -9}) - 1.1f;
        if (slash < d) d = slash;
      }
      return d;
    }
    default:
      return 1e9f;
  }
}

struct Texel {
  float l = 0, a = 0;
  void Over(float sl, float sa) {
    const float out = sa + a * (1 - sa);
    if (out > 0) l = (sl * sa + l * a * (1 - sa)) / out;
    a = out;
  }
};

Texel Shade(int sprite, V2 p, float w, float h) {
  Texel t;
  const bool down = sprite == kSpriteKnobDown || (sprite >= kSpriteBtnDown && sprite < kSpriteBtnDown + 4) ||
                    sprite == kSpriteLDown || sprite == kSpriteRDown || sprite == kSpriteStartDown;
  float edge;  // signed distance of the control's outline
  switch (sprite) {
    case kSpriteVolOn:
    case kSpriteVolOff:
      t.Over(0, 0.3f * Cover(RoundBox(p, 4, 9, 2) - 1));
      t.Over(1, (sprite == kSpriteVolOn ? 0.9f : 0.3f) * Cover(RoundBox(p, 3, 8, 1.5f)));
      return t;
    case kSpriteL: case kSpriteLDown: case kSpriteR: case kSpriteRDown: case kSpriteStart: case kSpriteStartDown:
      edge = RoundBox(p, w / 2 - 3, h / 2 - 3, h / 2 - 3);
      break;
    default:
      edge = Length(p.x, p.y) - (w / 2 - 3);
  }
  const float fill = sprite == kSpriteBase ? 0.06f : sprite == kSpriteKnob ? 0.28f : down ? 0.42f : 0.12f;
  const float ring = sprite == kSpriteBase ? 0.5f : down ? 0.95f : 0.7f;
  t.Over(0, 0.28f * Cover(std::fabs(edge - 0.8f) - 1.6f));
  t.Over(1, fill * Cover(edge));
  t.Over(1, ring * Cover(std::fabs(edge + 1) - 1));
  const float g = Glyph(sprite, p);
  if (g < 1e8f) {
    t.Over(0, 0.35f * Cover(g - 1.2f));
    t.Over(1, (down ? 1.f : 0.88f) * Cover(g));
  }
  return t;
}

}  // namespace

void PadOverlay::Init(std::uint16_t* scratch) {
  auto* texels = reinterpret_cast<std::uint8_t*>(scratch);
  std::memset(texels, 0, kAtlasW * kAtlasH * 2);
  for (int s = 0; s < kSpriteCount; ++s) {
    const Sprite& sp = kSprites[s];
    for (int y = 0; y < sp.h; ++y) {
      for (int x = 0; x < sp.w; ++x) {
        const V2 p{x + 0.5f - sp.w / 2.f, y + 0.5f - sp.h / 2.f};
        const Texel t = Shade(s, p, static_cast<float>(sp.w), static_cast<float>(sp.h));
        std::uint8_t* out = texels + 2 * ((sp.y + y) * kAtlasW + sp.x + x);
        out[0] = static_cast<std::uint8_t>(t.l * 255 + 0.5f);
        out[1] = static_cast<std::uint8_t>(t.a * 255 + 0.5f);
      }
    }
  }
  glGenTextures(1, &atlas_);
  glBindTexture(GL_TEXTURE_2D, atlas_);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 2);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_LUMINANCE_ALPHA, kAtlasW, kAtlasH, 0,
               GL_LUMINANCE_ALPHA, GL_UNSIGNED_BYTE, texels);
  glGenBuffers(1, &buffer_);
}

void PadOverlay::Draw(const Controls& controls, bool sideways) {
  GLfloat v[kMaxQuads * 6 * 4];
  int n = 0;
  auto quad = [&](int sprite, int cx, int cy) {
    const Sprite& sp = kSprites[sprite];
    for (int corner : {0, 1, 2, 2, 1, 3}) {
      const int u = corner & 1, w = corner >> 1;
      const float px = (cx - sp.w / 2 + u * sp.w) / 320.f - 1;
      const float py = 1 - (cy - sp.h / 2 + w * sp.h) / 180.f;
      v[n++] = sideways ? py : px;
      v[n++] = sideways ? -px : py;
      v[n++] = static_cast<float>(sp.x + u * sp.w) / kAtlasW;
      v[n++] = static_cast<float>(sp.y + w * sp.h) / kAtlasH;
    }
  };
  const Pad pad = controls.Read();
  Control c;
  if (controls.Place(Stick, &c)) {
    quad(kSpriteBase, c.x, c.y);
    const bool moved = pad.x || pad.y;
    const int reach = kStickRadius - kKnobRadius;
    quad(moved ? kSpriteKnobDown : kSpriteKnob, c.x + pad.x * reach / kCircleMax,
         c.y - pad.y * reach / kCircleMax);
  }
  for (int i = A; i <= Y; ++i) {
    if (controls.Place(static_cast<Icon>(i), &c)) {
      quad((pad.buttons & c.button ? kSpriteBtnDown : kSpriteBtn) + i, c.x, c.y);
    }
  }
  if (controls.Place(L, &c)) quad(pad.buttons & c.button ? kSpriteLDown : kSpriteL, c.x, c.y);
  if (controls.Place(R, &c)) quad(pad.buttons & c.button ? kSpriteRDown : kSpriteR, c.x, c.y);
  if (controls.Place(Start, &c)) {
    quad(pad.buttons & c.button ? kSpriteStartDown : kSpriteStart, c.x, c.y);
  }
  if (controls.Place(Hide, &c)) quad(controls.Hidden() ? kSpriteEyeOff : kSpriteEye, c.x, c.y);
  const int volume = audio::VolumeIndicator();
  if (volume >= 0) {
    for (int i = 0; i < audio::Volume::kSteps; ++i) {
      quad(i < volume ? kSpriteVolOn : kSpriteVolOff, 266 + 12 * i, 48);  // below the HUD
    }
  }
  glBindBuffer(GL_ARRAY_BUFFER, buffer_);
  if (n != count_ || std::memcmp(v, vertices_, n * sizeof(GLfloat)) != 0) {
    std::memcpy(vertices_, v, n * sizeof(GLfloat));
    count_ = n;
    glBufferData(GL_ARRAY_BUFFER, n * sizeof(GLfloat), vertices_, GL_DYNAMIC_DRAW);
  }
  if (n) {
    glBindTexture(GL_TEXTURE_2D, atlas_);
    glEnable(GL_BLEND);
    glBlendEquation(GL_FUNC_ADD);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 16, nullptr);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 16, reinterpret_cast<const void*>(8));
    glDrawArrays(GL_TRIANGLES, 0, n / 4);
    glDisable(GL_BLEND);
  }
  glBindBuffer(GL_ARRAY_BUFFER, 0);
}

}  // namespace sm3dl::gpu
