#include "gpu/menu_overlay.h"

#include <bitdev.h>
#include <bitstd.h>
#include <e32debug.h>
#include <fbs.h>
#include <openfont.h>

#include <cmath>
#include <cstring>
#include <new>
#include <vector>

#include "runtime.h"

namespace oot3d::gpu {
namespace {

using namespace menu;

// The panel, then a strip whose texels dim the game behind it.
constexpr int kTexW = kPanelW, kTexH = kPanelH + 4;
constexpr int kCorner = 12;
constexpr float kPanelAlpha = 0.80f, kDimAlpha = 0.40f, kSelectAlpha = 0.18f;
constexpr int kFontPx = 22;

TPtrC16 Text(const char16_t* s) { return TPtrC16(reinterpret_cast<const TUint16*>(s)); }

const char16_t* RowLabel(const Menu& m, int row) {
  switch (row) {
    case kFps: return u"FPS overlay";
    case kPerf: return u"Perf log";
    case kProfile: return u"CPU profile";
    case kVolume: return u"Volume";
    default: return m.confirming_quit() ? u"Tap again to quit" : u"Quit game";
  }
}

const char16_t* RowValue(const Menu& m, int row) {
  const Settings& s = m.settings();
  switch (row) {
    case kFps: return s.show_fps == 0 ? u"Off" : s.show_fps == 1 ? u"FPS" : u"Detail";
    case kPerf: return s.perf_log ? u"On" : u"Off";
    case kProfile: return s.cpu_profile ? u"On" : u"Off";
    default: return nullptr;
  }
}

// Inside the rounded panel, antialiased over one pixel.
float PanelCover(int x, int y) {
  const float px = x + 0.5f, py = y + 0.5f;
  const float dx = std::fmax(std::fmax(kCorner - px, px - (kPanelW - kCorner)), 0.f);
  const float dy = std::fmax(std::fmax(kCorner - py, py - (kPanelH - kCorner)), 0.f);
  const float d = std::sqrt(dx * dx + dy * dy) - kCorner;
  return std::fmin(std::fmax(0.5f - d, 0.f), 1.f);
}

// Renders the labels in white on black with the phone's antialiased font.
TInt DrawLabelsL(const Menu& m, CFbsBitmap* bitmap) {
  CFbsBitmapDevice* device = CFbsBitmapDevice::NewL(bitmap);
  CleanupStack::PushL(device);
  CFbsBitGc* gc = nullptr;
  User::LeaveIfError(device->CreateContext(gc));
  CleanupStack::PushL(gc);
  // gdi.dll would be one DLL too many for the SDK's E32 writer, so its
  // constructors and CFont's wrappers are avoided: a zeroed spec is what
  // TFontSpec() makes, and CFbsFont measures for itself.
  alignas(TFontSpec) unsigned char storage[sizeof(TFontSpec)];
  std::memset(storage, 0, sizeof(storage));
  auto& spec = *reinterpret_cast<TFontSpec*>(storage);
  new (&spec.iTypeface.iName) TBufC<KMaxTypefaceNameLength>(_L("Series 60 Sans"));
  spec.iHeight = kFontPx;
  spec.iFontStyle.SetBitmapType(EAntiAliasedGlyphBitmap);
  CFont* any_font = nullptr;
  User::LeaveIfError(device->GetNearestFontToDesignHeightInPixels(any_font, spec));
  auto* font = static_cast<CFbsFont*>(any_font);
  TOpenFontMetrics metrics;
  if (!font->GetFontMetrics(metrics)) metrics.SetAscent(kFontPx * 3 / 4);
  gc->SetBrushStyle(CGraphicsContext::ESolidBrush);
  gc->SetBrushColor(TRgb(0, 0, 0));
  gc->Clear();
  gc->SetBrushStyle(CGraphicsContext::ENullBrush);
  gc->SetPenColor(TRgb(255, 255, 255));
  gc->UseFont(font);
  const int centre = (metrics.Ascent() - metrics.Descent()) / 2;
  for (int row = 0; row < kRows; ++row) {
    const Rect r = RowRect(row);
    const int x = r.x - kPanel.x, y = r.y - kPanel.y + r.h / 2 + centre;
    gc->DrawText(Text(RowLabel(m, row)), TPoint(x + 12, y));
    if (row == kVolume) {
      static const char16_t* const kLevels[] = {u"0", u"1", u"2", u"3", u"4", u"5",
                                                u"6", u"7", u"8", u"9", u"10"};
      static_assert(sizeof(kLevels) / sizeof(kLevels[0]) == kVolumeSteps + 1);
      const struct {
        const char16_t* text;
        int centre;
      } parts[] = {{u"-", VolumeMinusX()},
                   {kLevels[m.settings().volume], VolumeLevelX()},
                   {u"+", VolumePlusX()}};
      for (const auto& part : parts) {
        const int w = font->TextWidthInPixels(Text(part.text));
        gc->DrawText(Text(part.text), TPoint(part.centre - kPanel.x - w / 2, y));
      }
    } else if (const char16_t* value = RowValue(m, row)) {
      const int w = font->TextWidthInPixels(Text(value));
      gc->DrawText(Text(value), TPoint(x + r.w - 12 - w, y));
    }
  }
  gc->DiscardFont();
  device->ReleaseFont(font);
  CleanupStack::PopAndDestroy(2, device);  // gc, device
  return KErrNone;
}

}  // namespace

bool MenuOverlay::Render(const Menu& m) {
  if (!RFbsSession::GetSession()) {
    const TInt err = RFbsSession::Connect();
    if (err != KErrNone) Fatal("menu font server", err);
  }
  CFbsBitmap bitmap;
  TInt err = bitmap.Create(TSize(kTexW, kTexH), EGray256);
  if (err == KErrNone) {
    TRAP(err, DrawLabelsL(m, &bitmap));
  }
  if (err != KErrNone) Fatal("menu labels", err);

  const Rect sel = RowRect(m.selected());
  std::vector<std::uint8_t> la(kTexW * kTexH * 2);
  bitmap.BeginDataAccess();
  const auto* coverage = reinterpret_cast<const std::uint8_t*>(bitmap.DataAddress());
  const int stride = CFbsBitmap::ScanLineLength(kTexW, EGray256);
  for (int y = 0; y < kTexH; ++y) {
    for (int x = 0; x < kTexW; ++x) {
      float lum = 0, alpha;
      if (y >= kPanelH) {
        alpha = kDimAlpha;
      } else {
        alpha = kPanelAlpha * PanelCover(x, y);
        if (sel.Contains(x + kPanel.x, y + kPanel.y)) {
          // A white wash over the selected row.
          const float a = kSelectAlpha + alpha * (1 - kSelectAlpha);
          lum = kSelectAlpha / a;
          alpha = a;
        }
        const float c = coverage[y * stride + x] / 255.f;
        const float a = c + alpha * (1 - c);
        lum = a > 0 ? (c + lum * alpha * (1 - c)) / a : 0;
        alpha = a;
      }
      la[(y * kTexW + x) * 2] = static_cast<std::uint8_t>(lum * 255 + 0.5f);
      la[(y * kTexW + x) * 2 + 1] = static_cast<std::uint8_t>(alpha * 255 + 0.5f);
    }
  }
  bitmap.EndDataAccess(ETrue);

  if (!texture_) {
    glGenTextures(1, &texture_);
    glBindTexture(GL_TEXTURE_2D, texture_);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  } else {
    glBindTexture(GL_TEXTURE_2D, texture_);
  }
  glPixelStorei(GL_UNPACK_ALIGNMENT, 2);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_LUMINANCE_ALPHA, kTexW, kTexH, 0, GL_LUMINANCE_ALPHA,
               GL_UNSIGNED_BYTE, la.data());
  return true;
}

void MenuOverlay::Draw(const Menu& m, bool sideways) {
  if (!m.IsOpen()) return;
  if (m.version() != version_) {
    Render(m);
    version_ = m.version();
  }
  GLfloat v[2 * 6 * 4];
  int n = 0;
  // A screen rectangle in logical pixels, textured from a texel rectangle.
  auto quad = [&](int x, int y, int w, int h, float u0, float v0, float u1, float v1) {
    for (int corner : {0, 1, 2, 2, 1, 3}) {
      const int u = corner & 1, k = corner >> 1;
      const float px = (x + u * w) / 320.f - 1;
      const float py = 1 - (y + k * h) / 180.f;
      v[n++] = sideways ? py : px;
      v[n++] = sideways ? -px : py;
      v[n++] = u ? u1 : u0;
      v[n++] = k ? v1 : v0;
    }
  };
  const float dim_v = (kPanelH + 2.f) / kTexH, dim_u = 0.5f;
  quad(0, 0, 640, 360, dim_u, dim_v, dim_u, dim_v);
  quad(kPanel.x, kPanel.y, kPanelW, kPanelH, 0, 0, 1, static_cast<float>(kPanelH) / kTexH);
  glBindTexture(GL_TEXTURE_2D, texture_);
  glEnable(GL_BLEND);
  glBlendEquation(GL_FUNC_ADD);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 16, v);
  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 16, v + 2);
  glDrawArrays(GL_TRIANGLES, 0, n / 4);
  glDisable(GL_BLEND);
}

}  // namespace oot3d::gpu
