#include "gpu/text_bitmap.h"

#include <bitdev.h>
#include <bitstd.h>
#include <openfont.h>

#include <cstring>
#include <new>

#include "runtime.h"

namespace sm3dl::gpu {
namespace {

TPtrC16 Text(const char16_t* s) { return TPtrC16(reinterpret_cast<const TUint16*>(s)); }

void DrawLabelsL(CFbsBitmap& bitmap, int font_px, std::span<const Label> labels) {
  CFbsBitmapDevice* device = CFbsBitmapDevice::NewL(&bitmap);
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
  spec.iHeight = font_px;
  spec.iFontStyle.SetBitmapType(EAntiAliasedGlyphBitmap);
  CFont* any_font = nullptr;
  User::LeaveIfError(device->GetNearestFontToDesignHeightInPixels(any_font, spec));
  auto* font = static_cast<CFbsFont*>(any_font);
  TOpenFontMetrics metrics;
  if (!font->GetFontMetrics(metrics)) metrics.SetAscent(font_px * 3 / 4);
  gc->SetBrushStyle(CGraphicsContext::ESolidBrush);
  gc->SetBrushColor(TRgb(0, 0, 0));
  gc->Clear();
  gc->SetBrushStyle(CGraphicsContext::ENullBrush);
  gc->SetPenColor(TRgb(255, 255, 255));
  gc->UseFont(font);
  const int centre = (metrics.Ascent() - metrics.Descent()) / 2;
  for (const Label& label : labels) {
    int x = label.x;
    if (label.align != Align::Left) {
      const int width = font->TextWidthInPixels(Text(label.text));
      x -= label.align == Align::Center ? width / 2 : width;
    }
    gc->DrawText(Text(label.text), TPoint(x, label.y + centre));
  }
  gc->DiscardFont();
  device->ReleaseFont(font);
  CleanupStack::PopAndDestroy(2, device);  // gc, device
}

}  // namespace

void DrawLabels(CFbsBitmap& bitmap, int width, int height, int font_px,
                std::span<const Label> labels) {
  if (!RFbsSession::GetSession()) {
    const TInt err = RFbsSession::Connect();
    if (err != KErrNone) Fatal("font server", err);
  }
  TInt err = bitmap.Create(TSize(width, height), EGray256);
  if (err == KErrNone) {
    TRAP(err, DrawLabelsL(bitmap, font_px, labels));
  }
  if (err != KErrNone) Fatal("text labels", err);
}

}  // namespace sm3dl::gpu
