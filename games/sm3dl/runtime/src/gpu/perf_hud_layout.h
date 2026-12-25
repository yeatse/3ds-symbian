// Pure-C++ bitmap font cell mapping and vertex builder for the FPS/perf HUD.
#pragma once

#include <cstring>

namespace sm3dl::gpu {

inline int HudGlyphCell(char ch) {
  if (ch >= '0' && ch <= '9') return 1 + (ch - '0');
  if (ch >= 'A' && ch <= 'Z') return 11 + (ch - 'A');
  if (ch >= 'a' && ch <= 'z') return 11 + (ch - 'a');
  switch (ch) {
    case '.':
      return 37;
    case ':':
      return 38;
    case '%':
      return 39;
    case '/':
      return 40;
    case '-':
      return 41;
    case '+':
      return 42;
    default:
      return -1;
  }
}

// Emits 640x360 landscape quads (rotating identically to PadOverlay when
// sideways) into `out` as interleaved (x, y, u, v). Returns vertex count.
inline int BuildHudVertices(const char* line1, const char* line2, bool sideways,
                            float* out, int max_quads) {
  if (!out || max_quads <= 0) {
    return 0;
  }
  const int len1 = line1 ? static_cast<int>(std::strlen(line1)) : 0;
  const int len2 = line2 ? static_cast<int>(std::strlen(line2)) : 0;
  if (len1 == 0 && len2 == 0) {
    return 0;
  }

  int quads = 0;
  int floats = 0;
  auto emit_quad = [&](float x0, float y0, float x1, float y1, float u0,
                       float v0, float u1, float v1) {
    if (quads >= max_quads) {
      return;
    }
    ++quads;
    const float xs[2] = {x0 / 320.f - 1.f, x1 / 320.f - 1.f};
    const float ys[2] = {1.f - y0 / 180.f, 1.f - y1 / 180.f};
    const float us[2] = {u0, u1};
    const float vs[2] = {v0, v1};
    static constexpr int kCorners[6] = {0, 1, 2, 2, 1, 3};
    for (int corner : kCorners) {
      const int u = corner & 1;
      const int v = corner >> 1;
      const float px = xs[u];
      const float py = ys[v];
      out[floats++] = sideways ? py : px;
      out[floats++] = sideways ? -px : py;
      out[floats++] = us[u];
      out[floats++] = vs[v];
    }
  };

  constexpr float kStepX = 9.0f;
  constexpr float kCharW = 10.0f;
  constexpr float kCharH = 14.0f;
  constexpr float kLineStepY = 15.0f;
  constexpr float kTopY = 5.0f;

  const char* lines[2] = {line1 ? line1 : "", line2 ? line2 : ""};
  const int lens[2] = {len1, len2};
  for (int row = 0; row < 2; ++row) {
    const int n = lens[row];
    if (n <= 0) {
      continue;
    }
    const float text_w = static_cast<float>(n - 1) * kStepX + kCharW;
    const float x_start = 320.f - text_w * 0.5f;
    const float y0 = kTopY + static_cast<float>(row) * kLineStepY;
    // Solid pill cell 0 in atlas center (4, 8).
    emit_quad(x_start - 4.0f, y0 - 1.0f, x_start + text_w + 4.0f,
              y0 + kCharH + 1.0f, 4.f / 256.f, 8.f / 32.f, 4.f / 256.f,
              8.f / 32.f);
    for (int i = 0; i < n; ++i) {
      const int cell = HudGlyphCell(lines[row][i]);
      if (cell < 0) {
        continue;
      }
      const int cx = (cell & 31) * 8;
      const int cy = (cell >> 5) * 16;
      const float qx = x_start + static_cast<float>(i) * kStepX;
      emit_quad(qx, y0, qx + kCharW, y0 + kCharH,
                static_cast<float>(cx) / 256.f,
                static_cast<float>(cy + 2) / 32.f,
                static_cast<float>(cx + 8) / 256.f,
                static_cast<float>(cy + 13) / 32.f);
    }
  }
  return quads * 6;
}

}  // namespace sm3dl::gpu
