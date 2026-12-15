#pragma once

#include <cstdint>
#include <cstring>

#include "gpu/pica_regs.h"
#include "gpu/vertex_cache.h"

namespace oot3d::gpu {

// One aligned slice per dense, single-field loader. Keep the original strides.
struct StreamGroup {
  using Word = std::uint32_t;
  static constexpr Word limit = 8192;
  struct Slice {
    Word start, bytes, offset, stride, location, format, size;
  } slices[12];
  const std::uint8_t* sources[12];
  Word used = 0, bytes = 0, mask = 0;

  bool Plan(const Word* regs, const int* locations, Word vertices) {
    used = bytes = mask = 0;
    if (!vertices || vertices > 1024) return false;
    const Word base = (regs[kRegAttribBufferBase] & 0x1ffffffe) << 3;
    const Word hi = regs[kRegAttribFormatHigh];
    const Word count = (hi >> 28) + 1;
    bool small = false;
    for (Word j = 0; j < 12; ++j) {
      const auto* l = regs + kRegAttribLoader0 + j * 3;
      if (!(l[2] >> 28)) continue;
      if ((l[2] >> 28) != 1) return false;
      const Word attr = l[1] & 15;
      if (attr >= 12 || attr >= count || (hi & (1u << (16 + attr)))) continue;
      const Word shift = 4 * (attr & 7);
      const Word reg = (regs[kRegVsAttribMapLow + attr / 8] >> shift) & 15;
      const int loc = locations[reg];
      if (loc < 0) continue;
      if (loc >= 16 || (mask & (1u << loc))) return false;
      const Word desc = (regs[kRegAttribFormatLow + attr / 8] >> shift) & 15;
      const Word format = desc & 3;
      const Word size = (desc >> 2) + 1;
      const Word stride = (l[2] >> 16) & 255;
      const Word unit = format < 2 ? 1 : format == 2 ? 2 : 4;
      if (stride != size * unit) return false;
      const Word len = vertices * stride;
      const Word start = base + (l[0] & 0xfffffff);
      if (bytes + len > limit || (start & (unit - 1))) return false;
      small |= len < 1024;
      slices[used++] = {start, len, bytes, stride, Word(loc), format, size};
      bytes += (len + 3) & ~3u;
      mask |= 1u << loc;
    }
    return small && used >= 2;
  }

  template <typename Read>
  void Resolve(Read read) {
    for (Word i = 0; i < used; ++i)
      sources[i] = read(slices[i].start, slices[i].bytes);
  }

  // Compare only the bytes used by this layout. Never repack a cache hit.
  VertexSnapshot::Use Observe(VertexSnapshot& snapshot, Word frame,
                              bool uploaded) const {
    using Use = VertexSnapshot::Use;
    const bool next_frame = frame != snapshot.frame;
    snapshot.frame = frame;
    auto& data = snapshot.bytes;
    bool same = data.size() == bytes;
    for (Word i = 0; same && i < used; ++i) {
      const auto& s = slices[i];
      same = VertexSnapshot::EqualRange(data.data() + s.offset, sources[i], s.bytes);
    }
    if (same) {
      if (uploaded) return Use::Reuse;
      return next_frame ? Use::Upload : Use::Client;
    }
    data.resize(bytes);
    for (Word i = 0; i < used; ++i) {
      const auto& s = slices[i];
      auto* out = data.data() + s.offset;
      std::memcpy(out, sources[i], s.bytes);
      for (Word n = s.bytes; n & 3; ++n) out[n] = 0;
    }
    return Use::Client;
  }
};

}  // namespace oot3d::gpu
