// PICA texture decoding (8x8 Morton tiles, ETC1/ETC1A4) into GL textures,
// cached by address and re-validated against guest memory once per frame.
// Memory row 0 is the top row; GL rows count from the bottom, so decoders
// write bottom-to-top directly into one scratch buffer.

#include <cstdint>
#include <cstring>
#include <unordered_map>
#include <vector>

#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include <e32debug.h>

#ifndef GL_ETC1_RGB8_OES
#define GL_ETC1_RGB8_OES 0x8D64
#endif

#include "game.h"
#include "gpu/dirty_pages.h"
#include "gpu/etc1.h"
#include "gpu/gpu.h"
#include "gpu/lookup.h"
#include "gpu/perf_stats.h"
#include "gpu/renderer.h"
#include "gpu/texture_hash.h"
#include "runtime.h"

namespace ctr::gpu {

namespace {

using std::uint16_t;
using std::uint32_t;
using std::uint64_t;
using std::uint8_t;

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

constexpr uint32_t kBitsPerPixel[14] = {32, 24, 16, 16, 16, 16, 16,
                                        8,  8,  8,  4,  4,  4,  8};
constexpr uint32_t kMaxTexBudgetBytes = 12u << 20;
constexpr uint32_t kEvictStaleFrames = 180;

constexpr uint8_t kMorton[8][8] = {
    {0, 1, 4, 5, 16, 17, 20, 21},     {2, 3, 6, 7, 18, 19, 22, 23},
    {8, 9, 12, 13, 24, 25, 28, 29},   {10, 11, 14, 15, 26, 27, 30, 31},
    {32, 33, 36, 37, 48, 49, 52, 53}, {34, 35, 38, 39, 50, 51, 54, 55},
    {40, 41, 44, 45, 56, 57, 60, 61}, {42, 43, 46, 47, 58, 59, 62, 63},
};

uint32_t Bits(uint32_t v, uint32_t pos, uint32_t len) {
  return (v >> pos) & ((1u << len) - 1);
}

uint32_t Pack(uint32_t r, uint32_t g, uint32_t b, uint32_t a) {
  return r | g << 8 | b << 16 | a << 24;  // GL_RGBA bytes
}

uint32_t Expand4(uint32_t v) { return v * 17; }
uint32_t Expand5(uint32_t v) { return (v << 3) | (v >> 2); }
uint32_t Clamp255(int v) {
  return v < 0 ? 0 : v > 255 ? 255 : static_cast<uint32_t>(v);
}

// One 4x4 ETC1 block (little-endian 64-bit word); negative stride writes flipped
// GL row order directly.
void Etc1BlockRgb565(uint64_t block, uint16_t* out, int stride) {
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
      const uint32_t r = Clamp255(base[sub][0] + mod);
      const uint32_t g = Clamp255(base[sub][1] + mod);
      const uint32_t b = Clamp255(base[sub][2] + mod);
      out[static_cast<int>(y) * stride + static_cast<int>(x)] =
          static_cast<uint16_t>((r >> 3) << 11 | (g >> 2) << 5 | (b >> 3));
    }
  }
}

void Etc1BlockRgba8(uint64_t block, const uint8_t* alpha, uint32_t* out,
                    int stride) {
  static const int kModifiers[8][2] = {{2, 8},   {5, 17},  {9, 29},   {13, 42},
                                       {18, 60}, {24, 80}, {33, 106}, {47, 183}};
  const uint32_t hi = static_cast<uint32_t>(block >> 32);
  const uint32_t lo = static_cast<uint32_t>(block);
  const bool diff = hi & 2;
  const bool flip = hi & 1;
  int base[2][3];
  for (int c = 0; c < 3; ++c) {
    const uint32_t shift = 27 - 8 * c;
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
      const uint32_t a = Expand4((alpha[i / 2] >> (4 * (i & 1))) & 15);
      out[static_cast<int>(y) * stride + static_cast<int>(x)] =
          Pack(Clamp255(base[sub][0] + mod), Clamp255(base[sub][1] + mod),
               Clamp255(base[sub][2] + mod), a);
    }
  }
}

struct GlFormatInfo {
  GLenum gl_format;
  GLenum gl_type;
  uint32_t gl_bpp;
};

GlFormatInfo GlFormatFor(uint32_t format) {
  switch (format) {
    case kTexRgb565:
    case kTexEtc1:
      return {GL_RGB, GL_UNSIGNED_SHORT_5_6_5, 2};
    case kTexRgb5a1:
      return {GL_RGBA, GL_UNSIGNED_SHORT_5_5_5_1, 2};
    case kTexRgba4:
      return {GL_RGBA, GL_UNSIGNED_SHORT_4_4_4_4, 2};
    case kTexIa8:
    case kTexIa4:
      return {GL_LUMINANCE_ALPHA, GL_UNSIGNED_BYTE, 2};
    case kTexI8:
    case kTexI4:
      return {GL_LUMINANCE, GL_UNSIGNED_BYTE, 1};
    case kTexA8:
    case kTexA4:
      return {GL_ALPHA, GL_UNSIGNED_BYTE, 1};
    case kTexRgba8:
    case kTexRgb8:
    case kTexHilo8:
    case kTexEtc1a4:
      return {GL_RGBA, GL_UNSIGNED_BYTE, 4};
    default:
      Fatal("unknown texture format", format);
  }
}

// Decodes bottom-to-top directly (GL texture row 0 is at the bottom).
void DecodeFlipped(uint32_t format, const uint8_t* src, uint32_t width,
                   uint32_t height, uint8_t* out) {
  const uint32_t tile_bytes = kBitsPerPixel[format] * 64 / 8;
  const uint32_t tiles_x = width / 8;
  const uint32_t tiles_y = height / 8;
  const int stride = -static_cast<int>(width);

  if (format == kTexEtc1) {
    auto* dst16 = reinterpret_cast<uint16_t*>(out);
    for (uint32_t ty = 0; ty < tiles_y; ++ty) {
      for (uint32_t tx = 0; tx < tiles_x; ++tx) {
        const uint8_t* tile = src + (ty * tiles_x + tx) * tile_bytes;
        for (uint32_t s = 0; s < 4; ++s) {
          uint64_t block;
          __builtin_memcpy(&block, tile + s * 8, 8);
          const uint32_t row = height - 1 - ty * 8 - (s / 2) * 4;
          Etc1BlockRgb565(block, dst16 + row * width + tx * 8 + (s % 2) * 4,
                          stride);
        }
      }
    }
    return;
  }
  if (format == kTexEtc1a4) {
    auto* dst32 = reinterpret_cast<uint32_t*>(out);
    for (uint32_t ty = 0; ty < tiles_y; ++ty) {
      for (uint32_t tx = 0; tx < tiles_x; ++tx) {
        const uint8_t* tile = src + (ty * tiles_x + tx) * tile_bytes;
        for (uint32_t s = 0; s < 4; ++s) {
          const uint8_t* b = tile + s * 16;
          uint64_t block;
          __builtin_memcpy(&block, b + 8, 8);
          const uint32_t row = height - 1 - ty * 8 - (s / 2) * 4;
          Etc1BlockRgba8(block, b, dst32 + row * width + tx * 8 + (s % 2) * 4,
                         stride);
        }
      }
    }
    return;
  }

  for (uint32_t ty = 0; ty < tiles_y; ++ty) {
    const uint32_t base_row = height - 1 - ty * 8;
    for (uint32_t tx = 0; tx < tiles_x; ++tx) {
      const uint8_t* tile = src + (ty * tiles_x + tx) * tile_bytes;
      const uint32_t base_idx = base_row * width + tx * 8;
      switch (format) {
        case kTexRgb565:
        case kTexRgb5a1:
        case kTexRgba4: {
          auto* dst = reinterpret_cast<uint16_t*>(out) + base_idx;
          for (uint32_t y = 0; y < 8; ++y, dst -= width) {
            for (uint32_t x = 0; x < 8; ++x) {
              const uint32_t m = kMorton[y][x];
              dst[x] = static_cast<uint16_t>(tile[2 * m] | tile[2 * m + 1] << 8);
            }
          }
          break;
        }
        case kTexIa8: {
          auto* dst = reinterpret_cast<uint16_t*>(out) + base_idx;
          for (uint32_t y = 0; y < 8; ++y, dst -= width) {
            for (uint32_t x = 0; x < 8; ++x) {
              const uint8_t* p = tile + 2 * kMorton[y][x];
              dst[x] = static_cast<uint16_t>(p[1] | p[0] << 8);
            }
          }
          break;
        }
        case kTexIa4: {
          auto* dst = reinterpret_cast<uint16_t*>(out) + base_idx;
          for (uint32_t y = 0; y < 8; ++y, dst -= width) {
            for (uint32_t x = 0; x < 8; ++x) {
              const uint8_t v = tile[kMorton[y][x]];
              dst[x] = static_cast<uint16_t>(Expand4(v >> 4) |
                                             (Expand4(v & 15) << 8));
            }
          }
          break;
        }
        case kTexI8:
        case kTexA8: {
          uint8_t* dst = out + base_idx;
          for (uint32_t y = 0; y < 8; ++y, dst -= width) {
            for (uint32_t x = 0; x < 8; ++x) {
              dst[x] = tile[kMorton[y][x]];
            }
          }
          break;
        }
        case kTexI4:
        case kTexA4: {
          uint8_t* dst = out + base_idx;
          for (uint32_t y = 0; y < 8; ++y, dst -= width) {
            for (uint32_t x = 0; x < 8; ++x) {
              const uint32_t m = kMorton[y][x];
              dst[x] = static_cast<uint8_t>(
                  Expand4(m & 1 ? tile[m / 2] >> 4 : tile[m / 2] & 15));
            }
          }
          break;
        }
        case kTexRgba8: {
          auto* dst = reinterpret_cast<uint32_t*>(out) + base_idx;
          for (uint32_t y = 0; y < 8; ++y, dst -= width) {
            for (uint32_t x = 0; x < 8; ++x) {
              const uint8_t* p = tile + 4 * kMorton[y][x];
              dst[x] = Pack(p[3], p[2], p[1], p[0]);
            }
          }
          break;
        }
        case kTexRgb8: {
          auto* dst = reinterpret_cast<uint32_t*>(out) + base_idx;
          for (uint32_t y = 0; y < 8; ++y, dst -= width) {
            for (uint32_t x = 0; x < 8; ++x) {
              const uint8_t* p = tile + 3 * kMorton[y][x];
              dst[x] = Pack(p[2], p[1], p[0], 255);
            }
          }
          break;
        }
        case kTexHilo8: {
          auto* dst = reinterpret_cast<uint32_t*>(out) + base_idx;
          for (uint32_t y = 0; y < 8; ++y, dst -= width) {
            for (uint32_t x = 0; x < 8; ++x) {
              const uint8_t* p = tile + 2 * kMorton[y][x];
              dst[x] = Pack(p[1], p[0], 0, 255);
            }
          }
          break;
        }
        default:
          Fatal("unknown texture format", format);
      }
    }
  }
}

struct TexKey {
  const uint8_t* addr[6];
  uint32_t format;
  uint32_t width;
  uint32_t height;

  bool operator==(const TexKey& other) const {
    return format == other.format && width == other.width &&
           height == other.height &&
           std::memcmp(addr, other.addr, sizeof(addr)) == 0;
  }
};

struct TexKeyHash {
  size_t operator()(const TexKey& k) const {
    uint32_t h = 2166136261u ^ k.format ^ (k.width << 8) ^ (k.height << 20);
    for (const uint8_t* p : k.addr) {
      const uintptr_t v = reinterpret_cast<uintptr_t>(p);
      h = (h ^ static_cast<uint32_t>(v)) * 16777619u;
    }
    return h;
  }
};

struct Entry {
  TexKey key;
  GLuint texture = 0;
  uint64_t hash[6] = {};
  Validation validation[6];
  bool allocated[6] = {};
  uint32_t checked_frame = 0;
  uint32_t sampler = ~0u;
  uint32_t gpu_bytes = 0;
};

std::unordered_map<TexKey, Entry, TexKeyHash> gTextures;
std::vector<uint8_t> gScratch;
uint32_t gFrame = 1;
uint32_t gTotalTexBytes = 0;
bool gHasEtc1 = false;

bool IsPowerOfTwo(uint32_t v) { return v && !(v & (v - 1)); }

void Upload(Entry& e, uint32_t face, GLenum target) {
  const GLenum face_target =
      target == GL_TEXTURE_2D ? target : GL_TEXTURE_CUBE_MAP_POSITIVE_X + face;
  uint32_t face_bytes = 0;
  if (gHasEtc1 && e.key.format == kTexEtc1 && target == GL_TEXTURE_2D &&
      IsPowerOfTwo(e.key.width) && IsPowerOfTwo(e.key.height)) {
    face_bytes = (e.key.width * e.key.height) / 2;
    gScratch.resize(face_bytes);
    DetileEtc1Flipped(e.key.addr[face], e.key.width, e.key.height,
                      gScratch.data());
    // OES_compressed_ETC1_RGB8_texture forbids glCompressedTexSubImage2D.
    glCompressedTexImage2D(face_target, 0, GL_ETC1_RGB8_OES, e.key.width,
                           e.key.height, 0, face_bytes, gScratch.data());
    if (!e.allocated[face]) {
      RecordGlAlloc("texture allocate", e.key.width, e.key.height, e.key.format,
                    face_bytes);
      e.allocated[face] = true;
      e.gpu_bytes += face_bytes;
      gTotalTexBytes += face_bytes;
    }
  } else {
    const GlFormatInfo info = GlFormatFor(e.key.format);
    face_bytes = e.key.width * e.key.height * info.gl_bpp;
    gScratch.resize(face_bytes);
    DecodeFlipped(e.key.format, e.key.addr[face], e.key.width, e.key.height,
                  gScratch.data());
    if (e.allocated[face]) {
      glTexSubImage2D(face_target, 0, 0, 0, e.key.width, e.key.height,
                      info.gl_format, info.gl_type, gScratch.data());
    } else {
      glTexImage2D(face_target, 0, info.gl_format, e.key.width, e.key.height, 0,
                   info.gl_format, info.gl_type, gScratch.data());
      RecordGlAlloc("texture allocate", e.key.width, e.key.height, e.key.format,
                    face_bytes);
      e.allocated[face] = true;
      e.gpu_bytes += face_bytes;
      gTotalTexBytes += face_bytes;
    }
  }
  if (PerfDetailed()) {
    auto& acc = PerfAccum();
    ++acc.tex_uploads;
    acc.tex_upload_bytes += face_bytes;
  }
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

void SetEtc1Supported(bool supported) { gHasEtc1 = supported; }

void TextureCacheSize(uint32_t* count, uint32_t* bytes) {
  *count = static_cast<uint32_t>(gTextures.size());
  *bytes = gTotalTexBytes;
}

void EndTextureFrame() {
  if (gTotalTexBytes > kMaxTexBudgetBytes) {
    for (auto it = gTextures.begin(); it != gTextures.end();) {
      if (gFrame - it->second.checked_frame > kEvictStaleFrames) {
        InvalidateBoundTexture(it->second.texture);
        glDeleteTextures(1, &it->second.texture);
        gTotalTexBytes -= it->second.gpu_bytes;
        it = gTextures.erase(it);
        if (PerfDetailed()) {
          ++PerfAccum().tex_evictions;
        }
      } else {
        ++it;
      }
    }
  }
  if (PerfDetailed()) {
    gPerfGauges.tex_count = gTextures.size();
    gPerfGauges.tex_vram_bytes = gTotalTexBytes;
  }
  ++gFrame;
}

void BindTexture(uint32_t unit, const uint32_t* regs) {
  const uint32_t* r = regs + kTexUnitBase[unit];  // border, dim, param, lod, addr
  const uint32_t height = Bits(r[1], 0, 11);
  const uint32_t width = Bits(r[1], 16, 11);
  const uint32_t param = r[2];
  const uint32_t format = Bits(regs[kTexUnitFormat[unit]], 0, 4);
  if (format > kTexEtc1a4 || !width || !height || (width | height) & 7) {
    RDebug::Printf(GAME_TAG " gpu texture unit %u format %u %ux%u", unit, format,
                   width, height);
    Fatal("unsupported texture", format);
  }
  const uint32_t bytes = width * height * kBitsPerPixel[format] / 8;
  const bool cube = unit == 0 && Bits(param, 28, 3) == 1;
  const GLenum target = cube ? GL_TEXTURE_CUBE_MAP : GL_TEXTURE_2D;
  if (cube && width != height) {
    Fatal("non-square cube map", r[1]);
  }
  TexKey key{{}, format, width, height};
  const uint32_t faces = cube ? 6 : 1;
  for (uint32_t i = 0; i < faces; ++i) {
    const uint32_t word = i ? CubeFaceWord(r[4], r[4 + i]) : r[4];
    key.addr[i] = PhysicalPointer(word << 3, bytes);
  }
  auto [it, inserted] = gTextures.try_emplace(key);
  Entry& entry = it->second;
  if (inserted) {
    entry.key = key;
    glGenTextures(1, &entry.texture);
  }
  BindCachedTexture(unit, cube, entry.texture);
  if (entry.checked_frame != gFrame) {
    entry.checked_frame = gFrame;
    for (uint32_t face = 0; face < faces; ++face) {
      auto& check = entry.validation[face];
      const auto addr = reinterpret_cast<uintptr_t>(key.addr[face]);
      const auto version = gDirtyPages.Version(addr, bytes);
      if (check.Clean(version, gFrame, gDrawFrame)) continue;
      const uint64_t hash = FastHash(key.addr[face], bytes);
      const bool same = hash == entry.hash[face];
      check.Record(version, gFrame, same, bytes);
      if (!same) {
        entry.hash[face] = hash;
        SelectTextureUnit(unit);
        Upload(entry, face, target);
      }
    }
  }
  const uint32_t sampler = param & 0x7706u;
  if (entry.sampler == sampler) {
    return;
  }
  entry.sampler = sampler;
  const bool pot = !(width & (width - 1)) && !(height & (height - 1));
  SelectTextureUnit(unit);
  glTexParameteri(target, GL_TEXTURE_MAG_FILTER,
                  param & 2 ? GL_LINEAR : GL_NEAREST);
  glTexParameteri(target, GL_TEXTURE_MIN_FILTER,
                  param & 4 ? GL_LINEAR : GL_NEAREST);
  glTexParameteri(target, GL_TEXTURE_WRAP_S, Wrap(Bits(param, 12, 3), pot));
  glTexParameteri(target, GL_TEXTURE_WRAP_T, Wrap(Bits(param, 8, 3), pot));
}

}  // namespace ctr::gpu
