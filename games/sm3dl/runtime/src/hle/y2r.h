#pragma once

#include <cstdint>

namespace sm3dl::y2r {

// AQEW writes only the low halfwords of the DMA unit and gap fields.
struct Plane {
  uint32_t addr, bytes;
  uint16_t unit, gap;

  uint32_t Stride() const { return uint32_t{unit} + gap; }

  uint32_t Span(uint32_t row, uint32_t rows) const {
    if (!rows || rows > 1024 || !row || unit != row || bytes != row * rows) {
      return 0;
    }
    return (rows - 1) * Stride() + row;
  }
};

inline uint8_t Channel(int value) {
  value = (value + 128) >> 8;
  return value < 0 ? 0 : value > 255 ? 255 : value;
}

// Limited-range BT.601, planar 4:2:0 to PICA RGB8 (BGR in memory).
// One chroma pair covers four consecutive Morton texels.
inline void Convert(const uint8_t* y, unsigned ys, const uint8_t* u,
                    unsigned us, const uint8_t* v, unsigned vs, uint8_t* dst,
                    unsigned ds, unsigned width, unsigned height) {
  constexpr unsigned spread[] = {0, 4, 16, 20};
  for (unsigned row = 0; row < height; row += 2) {
    auto* out = dst + (row / 8) * ds + 6 * spread[(row & 7) / 2];
    for (unsigned x = 0; x < width; x += 2) {
      const int cb = u[x / 2] - 128, cr = v[x / 2] - 128;
      const int blue = 516 * cb, green = -100 * cb - 208 * cr, red = 409 * cr;
      auto* p = out + 3 * (64 * (x / 8) + spread[(x & 7) / 2]);
      const auto pixel = [&](unsigned i, int luma) {
        const int l = 298 * (luma - 16);
        p[i] = Channel(l + blue);
        p[i + 1] = Channel(l + green);
        p[i + 2] = Channel(l + red);
      };
      pixel(0, y[x]);
      pixel(3, y[x + 1]);
      pixel(6, y[ys + x]);
      pixel(9, y[ys + x + 1]);
    }
    if (row + 2 < height) {
      y += 2 * ys;
      u += us;
      v += vs;
    }
  }
}

}  // namespace sm3dl::y2r
