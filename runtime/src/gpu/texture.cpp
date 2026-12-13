// PICA texture decoding (8x8 Morton tiles, ETC1/ETC1A4) into GL textures,
// cached by address and re-validated against guest memory once per frame.
// Memory row 0 is the top row; GL rows count from the bottom.

#include <cstring>
#include <vector>

#include <e32debug.h>

#include "gpu/gpu.h"
#include "gpu/lookup.h"
#include "gpu/renderer.h"
#include "runtime.h"

namespace oot3d::gpu {

namespace {

using std::uint32_t;

enum TextureFormat : uint32_t {
  kTexRgba8 = 0,
  kTexRgb8 = 1,
  kTexRgb5a1 = 2,
  kTexRgb565 = 3,
  kTexRgba4 = 4,
  kTexIa8 = 5,
  kTexHilo8 = 6,
  kTexI8 = 7,
  kTexA8 = 8,
  kTexIa4 = 9,
  kTexI4 = 10,
  kTexA4 = 11,
  kTexEtc1 = 12,
  kTexEtc1a4 = 13,
};

constexpr uint32_t kBitsPerPixel[14] = {32, 24, 16, 16, 16, 16, 16, 8, 8, 8, 4, 4, 4, 8};

uint32_t Bits(uint32_t v, uint32_t pos, uint32_t len) {
  return (v >> pos) & ((1u << len) - 1);
}

uint32_t Morton(uint32_t x, uint32_t y) {
  uint32_t i = (x & 7) | (y & 7) << 8;
  i = (i ^ (i << 2)) & 0x1313;
  i = (i ^ (i << 1)) & 0x1515;
  return (i | (i >> 7)) & 0x3F;
}

uint32_t Pack(uint32_t r, uint32_t g, uint32_t b, uint32_t a) {
  return r | g << 8 | b << 16 | a << 24;  // GL_RGBA bytes
}

uint32_t Expand4(uint32_t v) { return v * 17; }
uint32_t Expand5(uint32_t v) { return (v << 3) | (v >> 2); }
uint32_t Expand6(uint32_t v) { return (v << 2) | (v >> 4); }

uint32_t Texel(uint32_t format, const uint8_t* tile, uint32_t m) {
  switch (format) {
    case kTexRgba8: {
      const uint8_t* p = tile + 4 * m;
      return Pack(p[3], p[2], p[1], p[0]);
    }
    case kTexRgb8: {
      const uint8_t* p = tile + 3 * m;
      return Pack(p[2], p[1], p[0], 255);
    }
    case kTexRgb5a1: {
      const uint32_t v = tile[2 * m] | tile[2 * m + 1] << 8;
      return Pack(Expand5(v >> 11), Expand5(Bits(v, 6, 5)), Expand5(Bits(v, 1, 5)),
                  (v & 1) * 255);
    }
    case kTexRgb565: {
      const uint32_t v = tile[2 * m] | tile[2 * m + 1] << 8;
      return Pack(Expand5(v >> 11), Expand6(Bits(v, 5, 6)), Expand5(v & 31), 255);
    }
    case kTexRgba4: {
      const uint32_t v = tile[2 * m] | tile[2 * m + 1] << 8;
      return Pack(Expand4(v >> 12), Expand4(Bits(v, 8, 4)), Expand4(Bits(v, 4, 4)),
                  Expand4(v & 15));
    }
    case kTexIa8: {
      const uint8_t* p = tile + 2 * m;
      return Pack(p[1], p[1], p[1], p[0]);
    }
    case kTexHilo8: {
      const uint8_t* p = tile + 2 * m;
      return Pack(p[1], p[0], 0, 255);
    }
    case kTexI8:
      return Pack(tile[m], tile[m], tile[m], 255);
    case kTexA8:
      return Pack(0, 0, 0, tile[m]);
    case kTexIa4: {
      const uint32_t i = Expand4(tile[m] >> 4);
      return Pack(i, i, i, Expand4(tile[m] & 15));
    }
    case kTexI4: {
      const uint32_t i = Expand4(m & 1 ? tile[m / 2] >> 4 : tile[m / 2] & 15);
      return Pack(i, i, i, 255);
    }
    case kTexA4:
      return Pack(0, 0, 0, Expand4(m & 1 ? tile[m / 2] >> 4 : tile[m / 2] & 15));
    default:
      Fatal("unknown texture format", format);
  }
}

uint32_t Clamp255(int v) { return v < 0 ? 0 : v > 255 ? 255 : static_cast<uint32_t>(v); }

// One 4x4 ETC1 block (little-endian 64-bit word); x, y with y = 0 on top.
void Etc1Block(uint64_t block, const uint8_t* alpha, uint32_t* out, uint32_t stride) {
  static const int kModifiers[8][2] = {{2, 8},   {5, 17},  {9, 29},   {13, 42},
                                       {18, 60}, {24, 80}, {33, 106}, {47, 183}};
  const uint32_t hi = static_cast<uint32_t>(block >> 32);
  const uint32_t lo = static_cast<uint32_t>(block);
  const bool diff = hi & 2;
  const bool flip = hi & 1;
  int base[2][3];
  for (int c = 0; c < 3; ++c) {
    const uint32_t shift = 27 - 8 * c;  // R at 59, G at 51, B at 43
    if (diff) {
      const int b = Bits(hi, shift, 5);
      const int d = static_cast<int>(Bits(hi, shift - 3, 3) << 29) >> 29;
      base[0][c] = Expand5(b);
      base[1][c] = Expand5((b + d) & 31);
    } else {
      base[0][c] = Expand4(Bits(hi, shift + 1, 4));
      base[1][c] = Expand4(Bits(hi, shift - 3, 4));
    }
  }
  const uint32_t table[2] = {Bits(hi, 5, 3), Bits(hi, 2, 3)};
  for (uint32_t x = 0; x < 4; ++x) {
    for (uint32_t y = 0; y < 4; ++y) {
      const uint32_t i = x * 4 + y;
      const uint32_t sub = flip ? (y >= 2) : (x >= 2);
      const uint32_t index = Bits(lo, 16 + i, 1) << 1 | Bits(lo, i, 1);
      int mod = kModifiers[table[sub]][index & 1];
      if (index & 2) {
        mod = -mod;
      }
      uint32_t a = 255;
      if (alpha) {
        a = Expand4((alpha[i / 2] >> (4 * (i & 1))) & 15);
      }
      out[y * stride + x] = Pack(Clamp255(base[sub][0] + mod), Clamp255(base[sub][1] + mod),
                                 Clamp255(base[sub][2] + mod), a);
    }
  }
}

// Decodes into `out` with row 0 on top (memory order).
void Decode(uint32_t format, const uint8_t* src, uint32_t width, uint32_t height,
            uint32_t* out) {
  const uint32_t tile_bytes = kBitsPerPixel[format] * 64 / 8;
  for (uint32_t ty = 0; ty < height / 8; ++ty) {
    for (uint32_t tx = 0; tx < width / 8; ++tx) {
      const uint8_t* tile = src + (ty * (width / 8) + tx) * tile_bytes;
      uint32_t* dst = out + ty * 8 * width + tx * 8;
      if (format == kTexEtc1 || format == kTexEtc1a4) {
        const uint32_t block_bytes = format == kTexEtc1a4 ? 16 : 8;
        for (uint32_t s = 0; s < 4; ++s) {
          const uint8_t* b = tile + s * block_bytes;
          const uint8_t* alpha = nullptr;
          if (format == kTexEtc1a4) {
            alpha = b;
            b += 8;
          }
          uint64_t block;
          std::memcpy(&block, b, 8);
          Etc1Block(block, alpha, dst + (s / 2) * 4 * width + (s % 2) * 4, width);
        }
        continue;
      }
      for (uint32_t y = 0; y < 8; ++y) {
        for (uint32_t x = 0; x < 8; ++x) {
          dst[y * width + x] = Texel(format, tile, Morton(x, y));
        }
      }
    }
  }
}

uint64_t Hash(const uint8_t* data, uint32_t size) {
  uint64_t h = 1469598103934665603ull;
  uint32_t i = 0;
  for (; i + 8 <= size; i += 8) {
    uint64_t w;
    std::memcpy(&w, data + i, 8);
    h = (h ^ w) * 1099511628211ull;
    h ^= h >> 29;
  }
  for (; i < size; ++i) {
    h = (h ^ data[i]) * 1099511628211ull;
  }
  return h;
}

struct Entry {
  const uint8_t* addr[6];
  uint32_t format;
  uint32_t width;
  uint32_t height;
  GLuint texture;
  uint64_t hash[6];
  uint32_t checked_frame;
  uint32_t sampler = ~0u;
};

std::vector<Entry> gTextures;
std::vector<uint32_t> gPixels;
std::vector<uint32_t> gFlipped;
uint32_t gFrame = 1;

void Upload(Entry& e, uint32_t face, GLenum target) {
  gPixels.resize(e.width * e.height);
  gFlipped.resize(e.width * e.height);
  Decode(e.format, e.addr[face], e.width, e.height, gPixels.data());
  for (uint32_t y = 0; y < e.height; ++y) {
    std::memcpy(&gFlipped[(e.height - 1 - y) * e.width], &gPixels[y * e.width], e.width * 4);
  }
  glTexImage2D(
      target == GL_TEXTURE_2D ? target : GL_TEXTURE_CUBE_MAP_POSITIVE_X + face,
      0, GL_RGBA, e.width, e.height, 0, GL_RGBA, GL_UNSIGNED_BYTE,
      gFlipped.data());
}

GLenum Wrap(uint32_t mode, bool pot) {
  if (!pot) {
    return GL_CLAMP_TO_EDGE;
  }
  switch (mode) {
    case 2:
      return GL_REPEAT;
    case 3:
      return GL_MIRRORED_REPEAT;
    default:
      return GL_CLAMP_TO_EDGE;  // edge, and border until it is emulated
  }
}

}  // namespace

void EndFrame() { ++gFrame; }

void BindTexture(uint32_t unit, const uint32_t* regs) {
  const uint32_t* r = regs + kTexUnitBase[unit];  // border, dim, param, lod, addr
  const uint32_t height = Bits(r[1], 0, 11);
  const uint32_t width = Bits(r[1], 16, 11);
  const uint32_t param = r[2];
  const uint32_t format = Bits(regs[kTexUnitFormat[unit]], 0, 4);
  if (format > kTexEtc1a4 || !width || !height || (width | height) & 7) {
    RDebug::Printf("OOT3D gpu texture unit %u format %u %ux%u", unit, format, width, height);
    Fatal("unsupported texture", format);
  }
  const uint32_t bytes = width * height * kBitsPerPixel[format] / 8;
  const bool cube = unit == 0 && Bits(param, 28, 3) == 1;
  const GLenum target = cube ? GL_TEXTURE_CUBE_MAP : GL_TEXTURE_2D;
  if (cube && width != height) {
    Fatal("non-square cube map", r[1]);
  }
  const uint8_t* addr[6] = {};
  const uint32_t faces = cube ? 6 : 1;
  for (uint32_t i = 0; i < faces; ++i) {
    const uint32_t word = i ? CubeFaceWord(r[4], r[4 + i]) : r[4];
    addr[i] = PhysicalPointer(word << 3, bytes);
  }
  Entry* entry = nullptr;
  for (Entry& e : gTextures) {
    if (std::memcmp(e.addr, addr, sizeof(addr)) == 0 && e.format == format &&
        e.width == width && e.height == height) {
      entry = &e;
      break;
    }
  }
  if (!entry) {
    Entry e{{}, format, width, height, 0, {}, 0};
    std::memcpy(e.addr, addr, sizeof(addr));
    glGenTextures(1, &e.texture);
    gTextures.push_back(e);
    entry = &gTextures.back();
  }
  glActiveTexture(GL_TEXTURE0 + unit);
  glBindTexture(target, entry->texture);
  if (entry->checked_frame != gFrame) {
    entry->checked_frame = gFrame;
    for (uint32_t face = 0; face < faces; ++face) {
      const uint64_t hash = Hash(addr[face], bytes);
      if (hash != entry->hash[face] || !hash) {
        entry->hash[face] = hash;
        Upload(*entry, face, target);
      }
    }
  }
  const uint32_t sampler = param & 0x7706u;
  if (entry->sampler == sampler) return;
  entry->sampler = sampler;
  const bool pot = !(width & (width - 1)) && !(height & (height - 1));
  glTexParameteri(target, GL_TEXTURE_MAG_FILTER,
                  param & 2 ? GL_LINEAR : GL_NEAREST);
  glTexParameteri(target, GL_TEXTURE_MIN_FILTER,
                  param & 4 ? GL_LINEAR : GL_NEAREST);
  glTexParameteri(target, GL_TEXTURE_WRAP_S, Wrap(Bits(param, 12, 3), pot));
  glTexParameteri(target, GL_TEXTURE_WRAP_T, Wrap(Bits(param, 8, 3), pot));
}

}  // namespace oot3d::gpu
