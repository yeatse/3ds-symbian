#include "gpu/perf_hud.h"

#include <cstring>

namespace sm3dl::gpu {

namespace {

constexpr int kAtlasW = 256;
constexpr int kAtlasH = 32;
constexpr int kHudMaxQuads = 96;

// Minimal 5x7 monochrome font bitmaps (row 0 = top, bit 4 = leftmost column).
struct FontRow {
  std::uint8_t rows[7];
};

const FontRow* FontForCell(int cell) {
  static constexpr FontRow kDigits[10] = {
      {{0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E}},  // 0
      {{0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E}},  // 1
      {{0x0E, 0x11, 0x01, 0x06, 0x08, 0x10, 0x1F}},  // 2
      {{0x1E, 0x01, 0x01, 0x0E, 0x01, 0x01, 0x1E}},  // 3
      {{0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02}},  // 4
      {{0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E}},  // 5
      {{0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E}},  // 6
      {{0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08}},  // 7
      {{0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E}},  // 8
      {{0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C}},  // 9
  };
  static constexpr FontRow kLetters[26] = {
      {{0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}},  // A
      {{0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E}},  // B
      {{0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E}},  // C
      {{0x1E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x1E}},  // D
      {{0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F}},  // E
      {{0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10}},  // F
      {{0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F}},  // G
      {{0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}},  // H
      {{0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E}},  // I
      {{0x07, 0x02, 0x02, 0x02, 0x12, 0x12, 0x0C}},  // J
      {{0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11}},  // K
      {{0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F}},  // L
      {{0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11}},  // M
      {{0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11}},  // N
      {{0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}},  // O
      {{0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10}},  // P
      {{0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D}},  // Q
      {{0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11}},  // R
      {{0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E}},  // S
      {{0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04}},  // T
      {{0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}},  // U
      {{0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04}},  // V
      {{0x11, 0x11, 0x11, 0x15, 0x15, 0x1B, 0x11}},  // W
      {{0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11}},  // X
      {{0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04}},  // Y
      {{0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F}},  // Z
  };
  static constexpr FontRow kPunct[6] = {
      {{0x00, 0x00, 0x00, 0x00, 0x00, 0x06, 0x06}},  // . (37)
      {{0x00, 0x06, 0x06, 0x00, 0x06, 0x06, 0x00}},  // : (38)
      {{0x18, 0x19, 0x02, 0x04, 0x08, 0x13, 0x03}},  // % (39)
      {{0x01, 0x01, 0x02, 0x04, 0x08, 0x10, 0x10}},  // / (40)
      {{0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00}},  // - (41)
      {{0x00, 0x04, 0x04, 0x1F, 0x04, 0x04, 0x00}},  // + (42)
  };
  if (cell >= 1 && cell <= 10) return &kDigits[cell - 1];
  if (cell >= 11 && cell <= 36) return &kLetters[cell - 11];
  if (cell >= 37 && cell <= 42) return &kPunct[cell - 37];
  return nullptr;
}

bool HasGlyphPixel(const FontRow* f, int gx, int gy) {
  return gx >= 0 && gx < 5 && gy >= 0 && gy < 7 &&
         (f->rows[gy] & (16 >> gx)) != 0;
}

}  // namespace

void PerfHud::Init(std::uint16_t* scratch) {
  std::memset(scratch, 0, kAtlasW * kAtlasH * sizeof(std::uint16_t));
  // Cell 0: translucent dark pill backdrop.
  for (int y = 0; y < 16; ++y) {
    for (int x = 0; x < 8; ++x) {
      scratch[y * kAtlasW + x] = 0x000Au;
    }
  }
  for (int cell = 1; cell <= 42; ++cell) {
    const FontRow* f = FontForCell(cell);
    if (!f) continue;
    const int cx0 = (cell & 31) * 8;
    const int cy0 = (cell >> 5) * 16;
    for (int y = 2; y <= 10; ++y) {
      for (int x = 0; x <= 6; ++x) {
        const int gx = x - 1;
        const int gy = y - 3;
        if (HasGlyphPixel(f, gx, gy)) {
          scratch[(cy0 + y) * kAtlasW + cx0 + x] = 0xFFFEu;
          continue;
        }
        bool edge = false;
        for (int dy = -1; dy <= 1 && !edge; ++dy) {
          for (int dx = -1; dx <= 1; ++dx) {
            if (HasGlyphPixel(f, gx + dx, gy + dy)) {
              edge = true;
              break;
            }
          }
        }
        if (edge) {
          scratch[(cy0 + y) * kAtlasW + cx0 + x] = 0x000Eu;
        }
      }
    }
  }
  glGenTextures(1, &atlas_);
  glBindTexture(GL_TEXTURE_2D, atlas_);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, kAtlasW, kAtlasH, 0, GL_RGBA,
               GL_UNSIGNED_SHORT_4_4_4_4, scratch);
}

void PerfHud::Draw(const char* line1, const char* line2, bool sideways) {
  if (!atlas_) {
    return;
  }
  // The text changes a few times per second at most.
  static GLfloat vertices[kHudMaxQuads * 6 * 4];
  static char shown[2][kHudMaxQuads + 1];
  static int vert_count = 0;
  static bool shown_sideways = false;
  if (!vert_count || shown_sideways != sideways ||
      std::strncmp(shown[0], line1, kHudMaxQuads) ||
      std::strncmp(shown[1], line2, kHudMaxQuads)) {
    std::strncpy(shown[0], line1, kHudMaxQuads);
    std::strncpy(shown[1], line2, kHudMaxQuads);
    shown_sideways = sideways;
    vert_count = BuildHudVertices(line1, line2, sideways, vertices, kHudMaxQuads);
  }
  if (vert_count <= 0) {
    return;
  }
  glBindTexture(GL_TEXTURE_2D, atlas_);
  glEnable(GL_BLEND);
  glBlendEquation(GL_FUNC_ADD);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 16, vertices);
  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 16, vertices + 2);
  glDrawArrays(GL_TRIANGLES, 0, vert_count);
  glDisable(GL_BLEND);
}

}  // namespace sm3dl::gpu
