#include <algorithm>
#include <cassert>
#include <cmath>
#include <vector>

#include "hle/y2r.h"

using namespace oot3d::y2r;

int main() {
  constexpr unsigned w = 400, h = 240, pitch = 512 * 8 * 3;
  Plane plane{0, w * h * 3, w * 24, pitch - w * 24};
  assert(plane.Stride() == pitch);
  assert(plane.Span(w * 24, h / 8) == pitch * 29 + w * 24);
  assert(!plane.Span(w, h) && !plane.Span(w * 24, 0));
  --plane.bytes;
  assert(!plane.Span(w * 24, h / 8));
  constexpr unsigned ys = w + 16, us = w / 2 + 8, vs = w / 2 + 16;
  std::vector<uint8_t> y(ys * h), u(us * h / 2), v(vs * h / 2);
  for (unsigned i = 0; i < y.size(); ++i) y[i] = i * 83;
  for (unsigned i = 0; i < u.size(); ++i) u[i] = i * 61;
  for (unsigned i = 0; i < v.size(); ++i) v[i] = i * 19;
  std::vector<uint8_t> out(pitch * h / 8, 0xaa);
  Convert(y.data(), ys, u.data(), us, v.data(), vs, out.data(), pitch, w, h);
  for (unsigned r = 0; r < h; ++r) {
    for (unsigned x = 0; x < 512; ++x) {
      unsigned offset = (r / 8) * pitch + (x / 8) * 192;
      for (unsigned bit = 0; bit < 3; ++bit) {
        offset += 3 * (((x >> bit) & 1) + 2 * ((r >> bit) & 1)) * (1 << (2 * bit));
      }
      auto* p = out.data() + offset;
      if (x >= w) {
        assert(p[0] == 0xaa && p[1] == 0xaa && p[2] == 0xaa);
        continue;
      }
      const double l = (y[r * ys + x] - 16) * 255.0 / 219;
      const int cb = u[r / 2 * us + x / 2] - 128;
      const int cr = v[r / 2 * vs + x / 2] - 128;
      auto check = [](int actual, double ref) {
        assert(std::abs(actual - std::clamp(std::lround(ref), 0L, 255L)) <= 1);
      };
      check(p[0], l + 2.01723 * cb);
      check(p[1], l - 0.39176 * cb - 0.81297 * cr);
      check(p[2], l + 1.59603 * cr);
    }
  }
}
