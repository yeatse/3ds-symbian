// Software transfer engine (MemoryFill, DisplayTransfer, TextureCopy) and
// GPU address translation.

#include <e32debug.h>
#include <e32std.h>

#include <cstring>

#include "gpu/dirty_pages.h"
#include "gpu/gpu.h"
#include "gpu/trace.h"
#include "hle/memory.h"
#include "patch_format.h"
#include "runtime.h"

#include "gpu/trace_memory.h"

namespace oot3d::gpu {
namespace trace {
Reads commands, resources;
uint8_t* Read(Reads& reads, uint8_t* source, unsigned size) {
  if (mode == Capture) {
    if (!reads.Save(source, size)) Fatal("trace exceeds capacity", size);
    return source;
  }
  auto* p = reads.Next(source, size);
  if (!p) Fatal("trace read mismatch", size);
  return p;
}
}  // namespace trace

namespace {

uint32_t gLinearBase = 0;
uint32_t gVramBase = 0;

void EnsureBases() {
  if (!gLinearBase) {
    gLinearBase = RegionBase(REGION_LINEAR);
    gVramBase = RegionBase(REGION_VRAM);
  }
}

bool Inside(uint32_t base, uint32_t region_size, uint32_t addr, uint32_t size) {
  return addr >= base && size <= region_size &&
         addr - base <= region_size - size;
}

// The game converts addresses with the 3DS offsets (linear 0x14000000 ->
// 0x20000000, VRAM 0x1F000000 -> 0x18000000) applied to host addresses
// (decisions D13), so these are the offsets back.
constexpr uint32_t kLinearToPhys = 0x0C000000;
constexpr uint32_t kVramToPhys = 0x07000000;

constexpr uint8_t kMorton[8][8] = {
    {0, 1, 4, 5, 16, 17, 20, 21},     {2, 3, 6, 7, 18, 19, 22, 23},
    {8, 9, 12, 13, 24, 25, 28, 29},   {10, 11, 14, 15, 26, 27, 30, 31},
    {32, 33, 36, 37, 48, 49, 52, 53}, {34, 35, 38, 39, 50, 51, 54, 55},
    {40, 41, 44, 45, 56, 57, 60, 61}, {42, 43, 46, 47, 58, 59, 62, 63},
};

// Byte offset of (x, y) in a tiled image `width` pixels wide.
uint32_t TiledOffset(uint32_t x, uint32_t y, uint32_t width, uint32_t bpp) {
  return ((x & ~7u) * 8 + kMorton[y & 7u][x & 7u]) * bpp +
         (y & ~7u) * width * bpp;
}

struct Rgba {
  uint8_t r, g, b, a;
};

uint8_t Expand5(uint32_t v) { return static_cast<uint8_t>((v << 3) | (v >> 2)); }
uint8_t Expand6(uint32_t v) { return static_cast<uint8_t>((v << 2) | (v >> 4)); }

Rgba Decode(uint32_t format, const uint8_t* p) {
  switch (format) {
    case kRgba8:
      return {p[3], p[2], p[1], p[0]};
    case kRgb8:
      return {p[2], p[1], p[0], 0xFF};
    case kRgb565: {
      const uint32_t v = p[0] | p[1] << 8;
      return {Expand5(v >> 11), Expand6((v >> 5) & 63), Expand5(v & 31),
              0xFF};
    }
    case kRgb5a1: {
      const uint32_t v = p[0] | p[1] << 8;
      return {Expand5(v >> 11), Expand5((v >> 6) & 31), Expand5((v >> 1) & 31),
              static_cast<uint8_t>((v & 1) * 255)};
    }
    case kRgba4: {
      const uint32_t v = p[0] | p[1] << 8;
      return {static_cast<uint8_t>((v >> 12) * 17),
              static_cast<uint8_t>(((v >> 8) & 15) * 17),
              static_cast<uint8_t>(((v >> 4) & 15) * 17),
              static_cast<uint8_t>((v & 15) * 17)};
    }
    default:
      Fatal("unknown pixel format", format);
  }
}

void Encode(uint32_t format, Rgba c, uint8_t* p) {
  uint32_t v;
  switch (format) {
    case kRgba8:
      p[0] = c.a;
      p[1] = c.b;
      p[2] = c.g;
      p[3] = c.r;
      return;
    case kRgb8:
      p[0] = c.b;
      p[1] = c.g;
      p[2] = c.r;
      return;
    case kRgb565:
      v = (c.r >> 3) << 11 | (c.g >> 2) << 5 | c.b >> 3;
      break;
    case kRgb5a1:
      v = (c.r >> 3) << 11 | (c.g >> 3) << 6 | (c.b >> 3) << 1 | c.a >> 7;
      break;
    case kRgba4:
      v = (c.r >> 4) << 12 | (c.g >> 4) << 8 | (c.b >> 4) << 4 | c.a >> 4;
      break;
    default:
      Fatal("unknown pixel format", format);
  }
  p[0] = static_cast<uint8_t>(v);
  p[1] = static_cast<uint8_t>(v >> 8);
}

Rgba Average(const Rgba* c, uint32_t n) {
  uint32_t r = 0, g = 0, b = 0, a = 0;
  for (uint32_t i = 0; i < n; ++i) {
    r += c[i].r;
    g += c[i].g;
    b += c[i].b;
    a += c[i].a;
  }
  return {static_cast<uint8_t>(r / n), static_cast<uint8_t>(g / n),
          static_cast<uint8_t>(b / n), static_cast<uint8_t>(a / n)};
}

}  // namespace

void DecodePixel(uint32_t format, const uint8_t* pixel, uint8_t* rgba) {
  const Rgba c = Decode(format, pixel);
  rgba[0] = c.r;
  rgba[1] = c.g;
  rgba[2] = c.b;
  rgba[3] = c.a;
}

uint32_t BytesPerPixel(uint32_t format) {
  switch (format) {
    case kRgba8:
      return 4;
    case kRgb8:
      return 3;
    case kRgb565:
    case kRgb5a1:
    case kRgba4:
      return 2;
    default:
      Fatal("unknown pixel format", format);
  }
}

uint8_t* GuestPointer(uint32_t addr, uint32_t size) {
  EnsureBases();
  if (Inside(gLinearBase, kRegionOrigSize[REGION_LINEAR], addr, size) ||
      Inside(gVramBase, kRegionOrigSize[REGION_VRAM], addr, size)) {
    auto* p = reinterpret_cast<uint8_t*>(addr);
    return trace::Counting() ? trace::Read(trace::commands, p, size) : p;
  }
  RDebug::Printf("OOT3D gpu guest range 0x%08x size 0x%x", addr, size);
  Fatal("GPU access outside linear memory and VRAM", addr);
}

uint8_t* RawPhysicalPointer(uint32_t paddr, uint32_t size) {
  EnsureBases();
  const uint32_t from_linear = paddr - kLinearToPhys;
  const uint32_t from_vram = paddr + kVramToPhys;
  const bool linear =
      Inside(gLinearBase, kRegionOrigSize[REGION_LINEAR], from_linear, size);
  const bool vram =
      Inside(gVramBase, kRegionOrigSize[REGION_VRAM], from_vram, size);
  if (linear != vram) {
    auto* p = reinterpret_cast<uint8_t*>(linear ? from_linear : from_vram);
    return p;
  }
  RDebug::Printf("OOT3D gpu physical range 0x%08x size 0x%x (linear %d, vram %d)", paddr,
                 size, linear, vram);
  Fatal("PICA address outside GPU memory or ambiguous", paddr);
}

uint8_t* PhysicalPointer(uint32_t addr, uint32_t size) {
  auto* p = RawPhysicalPointer(addr, size);
  if (!trace::Counting()) return p;
  return trace::Read(trace::command_read ? trace::commands : trace::resources, p, size);
}

void MemoryFill(uint32_t start, uint32_t value, uint32_t end,
                uint32_t control) {
  if (end <= start) {
    Fatal("MemoryFill with an empty range", start);
  }
  gDirtyPages.Mark(start, end - start);
  uint8_t* p = GuestPointer(start, end - start);
  uint8_t* const stop = p + (end - start);
  if (control & 0x100) {  // 24-bit
    for (; p + 3 <= stop; p += 3) {
      p[0] = static_cast<uint8_t>(value);
      p[1] = static_cast<uint8_t>(value >> 8);
      p[2] = static_cast<uint8_t>(value >> 16);
    }
  } else if (control & 0x200) {  // 32-bit
    for (; p + 4 <= stop; p += 4) {
      std::memcpy(p, &value, 4);
    }
  } else {
    const uint16_t v16 = static_cast<uint16_t>(value);
    for (; p + 2 <= stop; p += 2) {
      std::memcpy(p, &v16, 2);
    }
  }
}

// command: in, out, in size (w | h << 16), out size, flags.
void DisplayTransfer(const uint32_t* command) {
  const uint32_t in_w = command[3] & 0xFFFF;
  const uint32_t in_h = command[3] >> 16;
  uint32_t out_w = command[4] & 0xFFFF;
  uint32_t out_h = command[4] >> 16;
  const uint32_t flags = command[5];
  const bool flip = flags & 1;
  const bool input_linear = flags & 2;
  const bool crop = flags & 4;
  const bool dont_swizzle = flags & 0x20;
  const uint32_t in_format = (flags >> 8) & 7;
  const uint32_t out_format = (flags >> 12) & 7;
  const uint32_t scaling = (flags >> 24) & 3;
  if (flags & 8) {
    Fatal("DisplayTransfer with the texture copy flag", flags);
  }
  if (!in_w || !in_h || !out_w || !out_h || scaling == 3 ||
      (input_linear && scaling)) {
    RDebug::Printf("OOT3D gpu transfer %08x %08x %08x %08x flags %08x",
                   command[1], command[2], command[3], command[4], flags);
    Fatal("unsupported DisplayTransfer", flags);
  }
  const uint32_t in_bpp = BytesPerPixel(in_format);
  const uint32_t out_bpp = BytesPerPixel(out_format);
  const uint32_t sx = scaling ? 1 : 0;
  const uint32_t sy = scaling == 2 ? 1 : 0;
  out_w >>= sx;
  out_h >>= sy;
  uint32_t out_addr = command[2];
  if (flip && crop) {
    out_addr += (in_w - (out_w << sx)) * ((out_h << sy) - 1) * out_bpp;
  }
  const uint8_t* src = GuestPointer(command[1], in_w * in_h * in_bpp);
  gDirtyPages.Mark(out_addr, out_w * out_h * out_bpp);
  uint8_t* dst = GuestPointer(out_addr, out_w * out_h * out_bpp);
  for (uint32_t y = 0; y < out_h; ++y) {
    const uint32_t oy = flip ? out_h - 1 - y : y;
    for (uint32_t x = 0; x < out_w; ++x) {
      const uint32_t ix = x << sx;
      const uint32_t iy = y << sy;
      uint32_t src_off;
      uint32_t dst_off;
      if (input_linear) {
        src_off = (ix + iy * in_w) * in_bpp;
        dst_off = dont_swizzle ? (x + oy * out_w) * out_bpp
                               : TiledOffset(x, oy, out_w, out_bpp);
      } else {
        src_off = TiledOffset(ix, iy, in_w, in_bpp);
        dst_off = dont_swizzle ? TiledOffset(x, oy, out_w, out_bpp)
                               : (x + oy * out_w) * out_bpp;
      }
      const uint8_t* s = src + src_off;
      Rgba c[4] = {Decode(in_format, s)};
      // Within a tile the 2x2 neighbours are the next Morton positions.
      if (scaling == 1) {
        c[1] = Decode(in_format, s + in_bpp);
        c[0] = Average(c, 2);
      } else if (scaling == 2) {
        for (uint32_t i = 1; i < 4; ++i) {
          c[i] = Decode(in_format, s + i * in_bpp);
        }
        c[0] = Average(c, 4);
      }
      Encode(out_format, c[0], dst + dst_off);
    }
  }
}

// command: in, out, size, in width | gap << 16, out width | gap << 16, flags;
// widths and gaps in 16-byte units.
void TextureCopy(const uint32_t* command) {
  uint32_t remaining = command[3] & ~15u;
  const uint32_t in_gap = (command[4] >> 16) * 16;
  const uint32_t out_gap = (command[5] >> 16) * 16;
  const uint32_t in_width = in_gap ? (command[4] & 0xFFFF) * 16 : remaining;
  const uint32_t out_width = out_gap ? (command[5] & 0xFFFF) * 16 : remaining;
  if (!remaining || !in_width || !out_width) {
    Fatal("TextureCopy with zero size", command[3]);
  }
  const uint32_t in_span = remaining / in_width * (in_width + in_gap);
  const uint32_t out_span = remaining / out_width * (out_width + out_gap);
  const uint8_t* src = GuestPointer(command[1], in_span);
  uint8_t* dst = GuestPointer(command[2], out_span);
  uint32_t in_left = in_width;
  uint32_t out_left = out_width;
  while (remaining) {
    uint32_t n = in_left < out_left ? in_left : out_left;
    if (n > remaining) {
      n = remaining;
    }
    gDirtyPages.Mark(reinterpret_cast<uintptr_t>(dst), n);
    std::memcpy(dst, src, n);
    src += n;
    dst += n;
    in_left -= n;
    out_left -= n;
    remaining -= n;
    if (!in_left) {
      in_left = in_width;
      src += in_gap;
    }
    if (!out_left) {
      out_left = out_width;
      dst += out_gap;
    }
  }
}

}  // namespace oot3d::gpu
