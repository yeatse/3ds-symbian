// Guest vertex and index arrays: buffer objects for those that stay the same,
// bounds for culling, and attribute bindings.

#include "gpu/renderer_internal.h"

#include <algorithm>
#include <bit>
#include <cstdio>

#include "gpu/gpu.h"
#include "gpu/perf_stats.h"
#include "runtime.h"

namespace sm3dl::gpu {

namespace {

GLenum AttribType(uint32_t format) {
  static const GLenum kTypes[] = {GL_BYTE, GL_UNSIGNED_BYTE, GL_SHORT, GL_FLOAT};
  return kTypes[format & 3];
}

uint32_t AttribBytes(uint32_t format) {
  static const uint32_t kBytes[] = {1, 1, 2, 4};
  return kBytes[format & 3];
}

struct VertexBuffer {
  Validation validation;
  VertexSnapshot snapshot;
  GLuint id = 0;
  uint32_t serial = 0;  // unique to each uploaded content
};

constexpr uint32_t kVertexBudget = 8u << 20;

// Whole levels come as one mesh, the largest seen (W7-4) above 256 KB. Without a
// buffer they are neither culled nor kept from being sent in every frame.
constexpr uint32_t kMaxVertexStream = 1u << 20;

constexpr uint32_t kVertexMaxEntries = 1024;

constexpr uint32_t kVertexEvictFrames = 180;

constexpr uint32_t kIndexBudget = 2u << 20;

constexpr uint32_t kIndexMaxEntries = 512;

constexpr uint32_t kIndexEvictFrames = 180;

uint32_t gVertexFrame = 1;

uint32_t gVertexBytes = 0;

std::unordered_map<uint64_t, VertexBuffer> gVertexBuffers;

// Where the last SetAttributes found the input that positions derive from.
struct PositionStream {
  const VertexBuffer* buffer = nullptr;
  uint32_t offset = 0, stride = 0, format = 0, size = 0;
};

PositionStream gPositionStream;

uint32_t gIndexBytes = 0;

std::unordered_map<uint64_t, ElementBuffer> gIndices;

void DropElements(ElementBuffer& entry) {
  if (!entry.id) return;
  if (gGl.element_buffer == entry.id) gGl.BindElements(0);
  glDeleteBuffers(1, &entry.id);
  entry.id = 0;
  entry.clusters = {};
}

uint64_t IndexKey(uintptr_t addr, uint32_t count, bool shorts) {
  return (uint64_t{addr} << 32) | (count << 1) | shorts;
}

}  // namespace

uint32_t IndexLimit(const uint8_t* data, uint32_t count, bool shorts,
                    ElementBuffer** stable, ElementBuffer** tracked) {
  const uint32_t size = count * (shorts ? 2u : 1u);
  const auto addr = reinterpret_cast<uintptr_t>(data);
  const auto it = CacheIndexRange(addr, count, shorts)
                      ? gIndices.find(IndexKey(addr, count, shorts))
                      : gIndices.end();
  if (it == gIndices.end() || !it->second.eligible) {
    return MaxIndex(data, count, shorts);
  }
  auto& entry = it->second;
  *tracked = &entry;
  const bool next_frame = entry.snapshot.frame != gVertexFrame;
  const uint32_t version = gDirtyPages.Version(data, size);
  auto& check = entry.validation;
  bool same;
  if (check.Clean(version, gVertexFrame, gDrawFrame)) {
    entry.snapshot.frame = gVertexFrame;
    same = true;
  } else {
    same = entry.Update(data, count, shorts, gVertexFrame);
    check.Record(version, gVertexFrame, same, size);
  }
  if (same) {
    if (entry.id || next_frame) *stable = &entry;
  } else {
    DropElements(entry);
  }
  return entry.maximum;
}

namespace {

void DropBuffer(VertexBuffer& entry) {
  if (entry.id) {
    for (auto& binding : gGl.bindings) {
      if (binding.kind == AttribBinding::Array && binding.buffer == entry.id) {
        binding.kind = AttribBinding::Empty;
      }
    }
    if (gGl.array_buffer == entry.id) gGl.BindArray(0);
    glDeleteBuffers(1, &entry.id);
    entry.id = 0;
  }
}

const VertexBuffer* BindStaticStream(const uint8_t* data, uint32_t bytes) {
  const auto address = reinterpret_cast<uintptr_t>(data);
  const uint64_t key = (uint64_t{address} << 32) | bytes;
  auto it = gVertexBuffers.find(key);
  if (it == gVertexBuffers.end()) {
    if (gVertexBytes + bytes > kVertexBudget ||
        gVertexBuffers.size() >= kVertexMaxEntries) {
      return nullptr;
    }
    it = gVertexBuffers.try_emplace(key).first;
    gVertexBytes += bytes;
  }
  auto& entry = it->second;
  const auto version = gDirtyPages.Version(data, bytes);
  VertexSnapshot::Use use;
  // Packed (unaligned) streams are always compared.
  if (!(address & 3) &&
      entry.validation.Clean(version, gVertexFrame, gDrawFrame) && entry.id) {
    entry.snapshot.frame = gVertexFrame;
    use = VertexSnapshot::Use::Reuse;
  } else {
    use = entry.snapshot.Observe(data, bytes, gVertexFrame, entry.id != 0);
    // A change no flush announced: mark it so position bounds, which skip
    // the periodic re-read for visible draws, see it too.
    uint32_t seen = version;
    if (entry.snapshot.changed && version == entry.validation.version) {
      gDirtyPages.Mark(address, bytes);
      seen = gDirtyPages.Version(data, bytes);
    }
    entry.validation.Record(seen, gVertexFrame,
                            use != VertexSnapshot::Use::Client, bytes);
  }
  if (use == VertexSnapshot::Use::Client) {
    DropBuffer(entry);
    return nullptr;
  }
  if (use == VertexSnapshot::Use::Upload) {
    static uint32_t serial = 0;
    entry.serial = ++serial;
    glGenBuffers(1, &entry.id);
    if (!entry.id) Fatal("generate vertex buffer", bytes);
    gGl.BindArray(entry.id);
    glBufferData(GL_ARRAY_BUFFER, bytes, entry.snapshot.bytes.data(), GL_STATIC_DRAW);
    if (PerfDetailed()) PerfAccum().vbo_upload_bytes += bytes;
  } else {
    gGl.BindArray(entry.id);
  }
  return &entry;
}

// Position bounds per attribute range, revalidated like the vertex buffers.
struct Bounds {
  Validation validation;
  uint32_t layout = 0;
  float lo[3]{}, hi[3]{};
};

// Open addressing without division: ARMv6 has no divide instruction.
constexpr uint32_t kBoundsBits = 11, kBoundsProbe = 4;

struct BoundsSlot {
  uint64_t key = 0;
  Bounds bounds;
};

BoundsSlot gBounds[1u << kBoundsBits];

Bounds& FindBounds(uint64_t key) {
  const uint32_t mixed = static_cast<uint32_t>(key) ^ static_cast<uint32_t>(key >> 32) * 0x9E3779B1u;
  const uint32_t home = (mixed * 0x85EBCA6Bu) >> (32 - kBoundsBits);
  constexpr uint32_t kMask = (1u << kBoundsBits) - 1;
  for (uint32_t i = 0; i < kBoundsProbe; ++i) {
    BoundsSlot& slot = gBounds[(home + i) & kMask];
    if (slot.key == key) return slot.bounds;
    if (!slot.key) {
      slot.key = key;
      return slot.bounds;
    }
  }
  // Evict the probed slot drawn longest ago.
  BoundsSlot* victim = &gBounds[home];
  for (uint32_t i = 1; i < kBoundsProbe; ++i) {
    BoundsSlot& slot = gBounds[(home + i) & kMask];
    if (static_cast<int32_t>(slot.bounds.validation.last - victim->bounds.validation.last) < 0) {
      victim = &slot;
    }
  }
  victim->key = key;
  victim->bounds = {};
  return victim->bounds;
}

}  // namespace

__attribute__((noinline)) bool AttributeBounds(const Attribute& a, uint32_t vertices,
                                               bool reread, float lo[3], float hi[3],
                                               bool* verified) {
  if (!a.data || !a.stride || a.size > 3 || !vertices || vertices > 0xFFFF) return false;
  const auto addr = reinterpret_cast<uintptr_t>(a.data);
  const uint32_t bytes = (vertices - 1) * a.stride + a.size * AttribBytes(a.type);
  const uint32_t layout = a.type | a.size << 2 | a.stride << 4;
  Bounds& b = FindBounds(uint64_t{addr} << 32 | vertices);
  const uint32_t version = gDirtyPages.Version(a.data, bytes);
  const bool consecutive = b.validation.Touch(gDrawFrame);
  if (b.layout != layout) {
    b = {};
    b.layout = layout;
  } else if (!reread && b.validation.Unchanged(version)) {
    for (int i = 0; i < 3; ++i) lo[i] = b.lo[i], hi[i] = b.hi[i];
    *verified = consecutive && !b.validation.Due(gVertexFrame);
    return true;
  }
  float mn[3] = {0, 0, 0}, mx[3] = {0, 0, 0};
  const uint32_t stride = a.stride, size = a.size;
  if (a.type == 3 && !((addr | stride) & 3)) {
    ScanBounds(a.data, stride, vertices, size, [](const uint8_t* q, uint32_t i) {
      uint32_t w;
      __builtin_memcpy(&w, __builtin_assume_aligned(q + 4 * i, 4), 4);
      return std::bit_cast<float>(w);
    }, mn, mx);
  } else if (a.type == 3) {
    ScanBounds(a.data, stride, vertices, size, [](const uint8_t* q, uint32_t i) {
      q += 4 * i;
      return std::bit_cast<float>(uint32_t{q[0]} | uint32_t{q[1]} << 8 |
                                  uint32_t{q[2]} << 16 | uint32_t{q[3]} << 24);
    }, mn, mx);
  } else if (a.type == 2) {
    ScanBounds(a.data, stride, vertices, size, [](const uint8_t* q, uint32_t i) {
      q += 2 * i;
      return static_cast<int16_t>(q[0] | q[1] << 8);
    }, mn, mx);
  } else if (a.type == 1) {
    ScanBounds(
        a.data, stride, vertices, size,
        [](const uint8_t* q, uint32_t i) { return q[i]; }, mn, mx);
  } else {
    ScanBounds(
        a.data, stride, vertices, size,
        [](const uint8_t* q, uint32_t i) { return static_cast<int8_t>(q[i]); },
        mn, mx);
  }
  bool same = true;
  for (int i = 0; i < 3; ++i) {
    same = same && std::bit_cast<uint32_t>(mn[i]) == std::bit_cast<uint32_t>(b.lo[i]) &&
           std::bit_cast<uint32_t>(mx[i]) == std::bit_cast<uint32_t>(b.hi[i]);
    b.lo[i] = lo[i] = mn[i];
    b.hi[i] = hi[i] = mx[i];
  }
  b.validation.Record(version, gVertexFrame, same, bytes);
  *verified = true;
  return true;
}

__attribute__((noinline)) bool InputArray(const PicaState& state, uint32_t reg,
                                          uint32_t vertex_end, Attribute* out) {
  const uint32_t* regs = state.regs;
  const uint32_t count = Bits(regs[kRegAttribFormatHigh], 28, 4) + 1;
  const uint32_t defaults = Bits(regs[kRegAttribFormatHigh], 16, 12);
  const uint64_t map =
      static_cast<uint64_t>(regs[kRegVsAttribMapHigh]) << 32 | regs[kRegVsAttribMapLow];
  uint32_t attr = 0;
  while (attr < count && ((map >> (4 * attr)) & 15) != reg) ++attr;
  if (attr == count || (defaults & (1u << attr))) return false;
  const uint64_t formats =
      static_cast<uint64_t>(regs[kRegAttribFormatHigh] & 0xFFFF) << 32 |
      regs[kRegAttribFormatLow];
  const uint32_t base = (regs[kRegAttribBufferBase] & 0x1FFFFFFE) << 3;
  for (uint32_t j = 0; j < 12; ++j) {
    const uint32_t* loader = regs + kRegAttribLoader0 + 3 * j;
    const uint32_t components = Bits(loader[2], 28, 4);
    uint32_t offset = 0;
    for (uint32_t k = 0; k < components; ++k) {
      const uint32_t a = k < 8 ? Bits(loader[1], 4 * k, 4) : Bits(loader[2], 4 * (k - 8), 4);
      if (a >= 12) {
        offset = (offset + 3) & ~3u;
        offset += 4 * (a - 11);
        continue;
      }
      const uint32_t format = static_cast<uint32_t>(formats >> (4 * a)) & 3;
      const uint32_t size = (static_cast<uint32_t>(formats >> (4 * a + 2)) & 3) + 1;
      const uint32_t bytes = AttribBytes(format);
      offset = (offset + bytes - 1) & ~(bytes - 1);
      if (a == attr) {
        const uint32_t stride = Bits(loader[2], 16, 8);
        const uint32_t start = base + Bits(loader[0], 0, 28) + offset;
        *out = {PhysicalPointer(start, (vertex_end - 1) * stride + size * bytes), stride, format,
                size};
        return true;
      }
      offset += size * bytes;
    }
  }
  return false;
}

int BoneRows(const PicaState& state, uint32_t end) {
  constexpr int kAll = ConstantReads::kPaletteRows;
  Attribute a;
  if (state.immediate || state.uniforms[ConstantReads::kScaleRow][3] != 3.f ||
      !InputArray(state, ConstantReads::kBoneInput, end, &a) || a.type != 1) {
    return kAll;
  }
  float last = 0;
  while (a.size) {
    Attribute part = a;
    part.size = std::min(a.size, 3u);
    float lo[3], hi[3];
    bool verified = false;
    if (!AttributeBounds(part, end, false, lo, hi, &verified) ||
        (!verified && !AttributeBounds(part, end, true, lo, hi, &verified))) {
      return kAll;
    }
    for (uint32_t i = 0; i < part.size; ++i) last = std::max(last, hi[i]);
    a.data += part.size;
    a.size -= part.size;
  }
  return std::min(3 * (static_cast<int>(last) + 1), kAll);
}

namespace {

// Binds every vertex attribute for vertices [0, vertex_end), or fills `inputs`
// for the geometry stage. True when every array comes from a vertex buffer.
void SetImmediateAttributes(const PicaState& state, const Program& p,
                            Attribute* inputs) {
  const uint32_t* regs = state.regs;
  const uint64_t map =
      static_cast<uint64_t>(regs[kRegVsAttribMapHigh]) << 32 | regs[kRegVsAttribMapLow];
  const uint32_t stride = state.immediate_attributes * 16;
  gGl.BindArray(0);
  uint32_t enabled = 0;
  for (uint32_t attr = 0; attr < state.immediate_attributes; ++attr) {
    const int reg = (map >> (4 * attr)) & 15;
    const float* data = state.immediate + 4 * attr;
    if (inputs) {
      inputs[reg] = {reinterpret_cast<const uint8_t*>(data), stride, 3, 4};
      continue;
    }
    const int location = p.location[reg];
    if (location < 0) continue;
    gGl.EnableAttrib(location);
    glVertexAttribPointer(location, 4, GL_FLOAT, GL_FALSE, stride, data);
    enabled |= 1u << location;
  }
  if (inputs) return;
  for (int location = 0; location < gMaxAttribs; ++location) {
    if (!(enabled & (1u << location))) gGl.DisableAttrib(location);
  }
  gGl.attrib_mask_valid = true;
  gGl.ResetBindings();
}

void SetFixedInput(Program& p, int reg, const float* value) {
  GLint& encoded = p.fixed_location[reg];
  const bool first = !encoded;
  if (first) {
    char name[4];
    std::snprintf(name, sizeof(name), "v%d", reg);
    encoded = glGetUniformLocation(p.id, name) + 2;
  }
  if (encoded > 1 &&
      (first || !AttribBinding::SameVector(p.fixed_value[reg], value))) {
    std::memcpy(p.fixed_value[reg], value, 16);
    glUniform4fv(encoded - 2, 1, value);
  }
}

}  // namespace

bool SetAttributes(const PicaState& state, Program& p,
                   uint32_t vertex_end, Attribute* inputs,
                   int position) {
  gPositionStream = {};
  const uint32_t* regs = state.regs;
  if (state.immediate) {
    SetImmediateAttributes(state, p, inputs);
    return false;
  }
  const uint32_t base = (regs[kRegAttribBufferBase] & 0x1FFFFFFE) << 3;
  const uint64_t formats =
      static_cast<uint64_t>(regs[kRegAttribFormatHigh] & 0xFFFF) << 32 |
      regs[kRegAttribFormatLow];
  const uint32_t defaults = Bits(regs[kRegAttribFormatHigh], 16, 12);
  const uint32_t count = Bits(regs[kRegAttribFormatHigh], 28, 4) + 1;
  const uint64_t map =
      static_cast<uint64_t>(regs[kRegVsAttribMapHigh]) << 32 | regs[kRegVsAttribMapLow];
  bool buffered = true;
  bool bound[16] = {};
  for (uint32_t j = 0; j < 12; ++j) {
    const uint32_t* loader = regs + kRegAttribLoader0 + 3 * j;
    const uint32_t components = Bits(loader[2], 28, 4);
    const uint32_t stride = Bits(loader[2], 16, 8);
    const uint32_t start = base + Bits(loader[0], 0, 28);
    uint32_t offset = 0;
    bool loader_used = false;
    // Stage the live fields so the upload ends exactly at the last field.
    struct Field {
      int location, reg;
      uint32_t size, format, offset;
    } fields[15];
    unsigned used = 0;
    uint32_t extent = 0;
    for (uint32_t k = 0; k < components; ++k) {
      const uint32_t attr = k < 8 ? Bits(loader[1], 4 * k, 4) : Bits(loader[2], 4 * (k - 8), 4);
      if (attr >= 12) {  // 4, 8, 12 or 16 bytes of padding
        offset = (offset + 3) & ~3u;
        offset += 4 * (attr - 11);
        continue;
      }
      const uint32_t format = static_cast<uint32_t>(formats >> (4 * attr)) & 3;
      const uint32_t size = (static_cast<uint32_t>(formats >> (4 * attr + 2)) & 3) + 1;
      const uint32_t bytes = AttribBytes(format);
      offset = (offset + bytes - 1) & ~(bytes - 1);
      if (attr < count && !(defaults & (1u << attr))) {
        const int reg = (map >> (4 * attr)) & 15;
        const int location = inputs ? reg : p.location[reg];
        if (location >= 0 && vertex_end) {
          if (inputs) {
            const uint8_t* data = PhysicalPointer(
                start + offset, (vertex_end - 1) * stride + size * bytes);
            inputs[location] = {data, stride, format, size};
          } else {
            fields[used++] = {location, reg, size, format, offset};
            extent = offset + size * bytes;
            loader_used = true;
          }
          bound[location] = true;
        }
      }
      offset += size * bytes;
    }
    if (!loader_used) continue;
    const uint32_t length = (vertex_end - 1) * stride + extent;
    const uint8_t* stream = PhysicalPointer(start, length);
    const VertexBuffer* cached = nullptr;
    // Byte triples may start anywhere; other streams must be word aligned.
    const bool packed = stride == 3 && extent == 3 && used == 1 &&
                        fields[0].format <= 1 && fields[0].size == 3;
    if (stride >= extent && (!(start & 3) || packed) &&
        length >= 1024 && length <= kMaxVertexStream) {
      cached = BindStaticStream(stream, length);
    }
    const GLuint buffer = cached ? cached->id : 0;
    if (!buffer) {
      buffered = false;
      gGl.BindArray(0);
    }
    for (unsigned i = 0; i < used; ++i) {
      const auto& field = fields[i];
      if (field.reg == position) {
        gPositionStream = {cached, field.offset, stride, field.format, field.size};
      }
      gGl.EnableAttrib(field.location);
      const void* ptr = buffer ? reinterpret_cast<const void*>(field.offset)
                               : stream + field.offset;
      if (!gGl.bindings[field.location].ReuseArray(
              buffer, ptr, field.format, field.size, stride)) {
        glVertexAttribPointer(field.location, field.size, AttribType(field.format),
                              GL_FALSE, stride, ptr);
      }
    }
  }
  for (uint32_t attr = 0; attr < count; ++attr) {
    const int reg = (map >> (4 * attr)) & 15;
    const int location = inputs ? reg : p.location[reg];
    if (!inputs && p.fixed_mask & (1u << reg)) {
      SetFixedInput(p, reg, state.fixed[attr]);
      continue;
    }
    if (location >= 0 && !bound[location]) {
      if (inputs) {
        inputs[location] = {reinterpret_cast<const uint8_t*>(state.fixed[attr]),
                            0, 3, 4};
        continue;
      }
      gGl.DisableAttrib(location);
      if (!gGl.bindings[location].ReuseFixed(state.fixed[attr])) {
        glVertexAttrib4fv(location, state.fixed[attr]);
      }
      bound[location] = true;
    }
  }
  if (inputs) return false;
  for (int location = 0; location < gMaxAttribs; ++location) {
    if (!bound[location]) {
      gGl.DisableAttrib(location);
    }
  }
  gGl.attrib_mask_valid = true;
  return buffered;
}

namespace {

// Divides a new element buffer's triangles if that may allow culling some.
void BuildClusters(ElementBuffer& entry, uint32_t count) {
  const auto& stream = gPositionStream;
  // Several vertex buffers taking turns would rebuild it on every draw.
  if (count < IndexClusters::kMinIndices || count % 3 || !stream.buffer ||
      stream.size != 3 || entry.cluster_builds == 8) {
    return;
  }
  ++entry.cluster_builds;
  const uint8_t* data = stream.buffer->snapshot.bytes.data() + stream.offset;
  std::vector<float> positions(3 * (entry.maximum + 1));
  Attribute source{data, stream.stride, stream.format, stream.size};
  for (uint32_t v = 0; v <= entry.maximum; ++v) {
    const Vec4 value = LoadAttribute(source, v);
    for (int i = 0; i < 3; ++i) positions[3 * v + i] = value.v[i];
  }
  entry.clusters.Build(entry.snapshot.bytes.data(), count, entry.shorts, positions,
                       !entry.ordered);
  entry.cluster_source = stream.buffer->serial;
}

}  // namespace

void EvictBuffers() {
  gPerfGauges.vbo_bytes = gVertexBytes;
  gPerfGauges.ebo_bytes = gIndexBytes;
  ++gVertexFrame;
  if ((gVertexFrame & 7u) == 0 || gIndexBytes > (kIndexBudget * 3) / 4 ||
      gVertexBytes > (kVertexBudget * 3) / 4) {
    const uint32_t index_age =
        gIndexBytes > (kIndexBudget * 3) / 4 ? 30u : kIndexEvictFrames;
    for (auto it = gIndices.begin(); it != gIndices.end();) {
      const auto& snapshot = it->second.snapshot;
      if (gVertexFrame - snapshot.frame > index_age) {
        DropElements(it->second);
        gIndexBytes -= snapshot.bytes.size();
        it = gIndices.erase(it);
      } else {
        ++it;
      }
    }
    const uint32_t vertex_age =
        gVertexBytes > (kVertexBudget * 3) / 4 ? 30u : kVertexEvictFrames;
    for (auto it = gVertexBuffers.begin(); it != gVertexBuffers.end();) {
      auto& entry = it->second;
      if (gVertexFrame - entry.snapshot.frame > vertex_age) {
        DropBuffer(entry);
        gVertexBytes -= entry.snapshot.bytes.size();
        it = gVertexBuffers.erase(it);
      } else {
        ++it;
      }
    }
  }
}

void AddBufferCacheSize(GlFailureInfo& info) {
  info.vertex_bytes = gVertexBytes;
  info.vertex_buffers = static_cast<uint32_t>(gVertexBuffers.size());
  info.index_bytes = gIndexBytes;
}

void TrackElements(ElementBuffer* tracked, bool buffered, const uint8_t* indices, uint32_t count,
                   bool shorts, uint32_t max) {
  const auto addr = reinterpret_cast<uintptr_t>(indices);
  if (tracked) {
    if (buffered) {
      tracked->buffered_frame = gVertexFrame;
    } else if (gVertexFrame - tracked->buffered_frame > 1) {
      tracked->eligible = false;
      DropElements(*tracked);
    }
  } else if (buffered && CacheIndexRange(addr, count, shorts)) {
    const uint32_t size = count * (shorts ? 2u : 1u);
    const uint64_t key = IndexKey(addr, count, shorts);
    auto it = gIndices.find(key);
    if (it == gIndices.end() && gIndexBytes + size <= kIndexBudget &&
        gIndices.size() < kIndexMaxEntries) {
      it = gIndices.try_emplace(key).first;
      gIndexBytes += size;
    }
    if (it != gIndices.end()) {
      auto& entry = it->second;
      entry.eligible = true;
      entry.buffered_frame = gVertexFrame;
      entry.shorts = shorts;
      entry.maximum = max;
      entry.snapshot.frame = gVertexFrame;
      if (!entry.snapshot.Matches(indices, size)) {
        entry.snapshot.bytes.assign(indices, indices + size);
        DropElements(entry);
      }
    }
  }
}

uint32_t BindClusters(ElementBuffer& entry, const PicaState& state, const DrawPlan& plan,
                      bool triangles, IndexClusters::Range* ranges) {
      auto& clusters = entry.clusters;
  const bool cullable = triangles && plan.position;
  if (!entry.ordered && !OrderIndependent(state.regs)) {
    entry.ordered = true;
    if (!clusters.regrouped.empty()) DropElements(entry);
  }
  const uint32_t serial = gPositionStream.buffer ? gPositionStream.buffer->serial : 0;
  if (cullable && !clusters.boxes.empty() && entry.cluster_source != serial) {
    DropElements(entry);
  }
  const bool upload = !entry.id;
  if (upload) {
    if (cullable) BuildClusters(entry, plan.count);
    glGenBuffers(1, &entry.id);
  }
  if (!entry.id) Fatal("generate element buffer", plan.count);
  gGl.BindElements(entry.id);
  if (upload) {
    const auto& original = entry.snapshot.bytes;
    const uint32_t extra = clusters.indices.size();
    const uint32_t bytes = original.size() + extra;
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, bytes, extra ? nullptr : original.data(),
                 GL_STATIC_DRAW);
    if (extra) {
      glBufferSubData(GL_ELEMENT_ARRAY_BUFFER, 0, original.size(), original.data());
      glBufferSubData(GL_ELEMENT_ARRAY_BUFFER, original.size(), extra,
                      clusters.indices.data());
    }
    clusters.indices = {};
    if (PerfDetailed()) PerfAccum().ebo_upload_bytes += bytes;
  }
  if (cullable && !clusters.boxes.empty()) {
    static constexpr float kOrigin[3] = {0, 0, 0}, kUnit[3] = {1, 1, 1};
    float clip[4][4];
    if (plan.clip_rows[0]
            ? ClipOfRows(plan.clip_rows, kOrigin, kUnit, clip)
            : ClipOfBox(*plan.position, state.uniforms, kOrigin, kUnit, clip)) {
      return clusters.Select(clip, ranges);
    }
  }
  return 1;
}

}  // namespace sm3dl::gpu
