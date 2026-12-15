#include "gpu/block_stats.h"

#include <e32debug.h>

#include <bitset>
#include <unordered_map>

#include "gpu/perf_stats.h"
#include "gpu/pica_regs.h"

namespace oot3d::gpu {

namespace {

// Entry state in groups: 48 x 16 registers, 12 x 8 uniform rows, the fixed
// attributes, and the LUT/program generations.
constexpr int kRegGroups = kRegCount / 16;
constexpr int kUniformGroups = 12;
constexpr int kGroups = kRegGroups + kUniformGroups + 2;
constexpr std::size_t kMaxBlocks = 8192;

std::uint64_t Fnv(const void* data, std::uint32_t bytes) {
  const auto* w = static_cast<const std::uint32_t*>(data);
  std::uint64_t h = 1469598103934665603ull;
  for (std::uint32_t i = 0; i < bytes / 4; ++i) h = (h ^ w[i]) * 1099511628211ull;
  return h;
}

struct Seen {
  std::uint64_t groups[kGroups];
};

// Registers whose last written value never affects a draw (data ports and
// triggers); they are ignored when comparing entry state.
bool Transient(std::uint32_t r) {
  return (r >= 0x0E8 && r <= 0x0EF) || (r >= 0x1C8 && r <= 0x1CF) || r == 0x22E ||
         r == 0x22F || (r >= 0x233 && r <= 0x235) || (r >= 0x291 && r <= 0x298) ||
         (r >= 0x29C && r <= 0x2A3) || (r >= 0x2A6 && r <= 0x2AD) ||
         (r >= 0x2C1 && r <= 0x2C8) || (r >= 0x2CC && r <= 0x2D3) || (r >= 0x2D6 && r <= 0x2DD);
}

// What a block overwrites before it could read it: registers it writes and
// float uniform rows it uploads. Uniform rows are approximate (counts words).
struct Writes {
  std::bitset<kRegCount> regs;
  std::uint64_t rows[2] = {};
  std::uint64_t shape = 1469598103934665603ull;  // bytes with uniform payloads zeroed
};

Writes Written(const std::uint32_t* p, std::uint32_t bytes) {
  Writes w;
  const std::uint32_t* end = p + bytes / 4;
  std::uint32_t row = 0, words = 0;
  bool f32 = false;
  auto upload = [&](std::uint32_t n) {
    words += n;
    const std::uint32_t per = f32 ? 4 : 3;
    while (words >= per) {
      words -= per;
      if (row < 96) w.rows[row / 64] |= 1ull << (row % 64);
      ++row;
    }
  };
  while (p + 2 <= end) {
    const std::uint32_t header = p[1], id = header & 0xFFFF;
    const std::uint32_t extra = (header >> 20) & 0x7FF;
    const bool consecutive = header >> 31;
    for (std::uint32_t i = 0; i <= extra; ++i) {
      const std::uint32_t r = consecutive ? id + i : id;
      const std::uint32_t value = i ? p[1 + i] : p[0];
      if (r < kRegCount) w.regs.set(r);
      const bool payload = r >= 0x2C1 && r <= 0x2C8;
      w.shape = (w.shape ^ (payload ? 0 : value)) * 1099511628211ull;
      w.shape = (w.shape ^ header) * 1099511628211ull;
      if (r == 0x2C0) {
        row = value & 0x7F;
        f32 = value >> 31;
        words = 0;
      } else if (r >= 0x2C1 && r <= 0x2C8) {
        upload(1);
      }
    }
    p += 2 + extra + (extra & 1);
  }
  return w;
}
std::unordered_map<std::uint64_t, Seen> gSeen;
std::unordered_map<std::uint64_t, std::uint32_t> gShapes;

// Coverage by block source (caller of "end", or the direct writer).
struct Source {
  std::uint32_t object = 0, blocks = 0, bytes = 0, draws = 0, same = 0, strict = 0;
  std::uint32_t shape_same = 0;
};
constexpr int kSources = 12;

// Command words between blocks, attributed to the block before them.
struct Gap {
  std::uint32_t after = 0, gaps = 0, bytes = 0, draws = 0;
  std::uint16_t first[4] = {};
  std::uint32_t first_count[4] = {};
};
constexpr int kGapSources = 12;

// Static room meshes (material block from 0x13A88C, then a replayed record
// from 0x14E3E0): how many could share a draw with their neighbour.
struct Merge {
  std::uint32_t records = 0, same_material = 0, same_uniforms = 0, same_both = 0;
  std::uint32_t lists_with_records = 0, distinct_materials = 0, distinct_uniforms = 0;
};

struct Stats {
  Merge merge;
  Source sources[kSources];
  Gap gaps[kGapSources];
  std::uint32_t lists = 0, list_bytes = 0, list_draws = 0;
  std::uint64_t list_us = 0;
  std::uint32_t blocks = 0, block_bytes = 0, block_draws = 0;
  std::uint32_t same = 0, strict = 0, reg_strict = 0;
  std::uint32_t same_draws = 0, strict_draws = 0, reg_strict_draws = 0;
  std::uint64_t same_us = 0, strict_us = 0, new_us = 0;
  std::uint32_t diff[kGroups] = {};
};
Stats gStats;

struct Active {
  bool on = false;
  Source* source = nullptr;
  int kind = 0;  // 0 new, 1 same bytes, 2 same bytes and registers, 3 fully same
  std::uint32_t draws = 0;
  std::uint64_t start = 0;
};
Active gActive;
std::uint64_t gListStart = 0;
const std::uint32_t* gGapStart = nullptr;
std::uint32_t gGapDraws = 0, gLastObject = 0, gListDraws = 0;

void GapOpen(const std::uint32_t* p, std::uint32_t draws) {
  gGapStart = p;
  gGapDraws = draws;
}

void GapClose(const std::uint32_t* p, std::uint32_t draws) {
  if (!gGapStart || p <= gGapStart) {
    gGapStart = nullptr;
    return;
  }
  Gap* gap = nullptr;
  for (auto& g : gStats.gaps) {
    if (g.gaps && g.after != gLastObject) continue;
    gap = &g;
    break;
  }
  if (gap) {
    gap->after = gLastObject;
    ++gap->gaps;
    gap->bytes += (p - gGapStart) * 4;
    gap->draws += draws - gGapDraws;
    const std::uint16_t reg = gGapStart[1] & 0xFFFF;
    for (int k = 0; k < 4; ++k) {
      if (gap->first_count[k] && gap->first[k] != reg) continue;
      gap->first[k] = reg;
      ++gap->first_count[k];
      break;
    }
  }
  gGapStart = nullptr;
}

// Per list: the last material block, and the previous record's material
// and uniform payload hashes.
std::uint64_t gMaterial = 0, gPrevMaterial = 0, gPrevUniforms = 0;
std::unordered_map<std::uint64_t, int> gListMaterials, gListUniforms;

void Report() {
  auto& s = gStats;
  RDebug::Printf(
      "OOT3D blocks merge records=%u same_material=%u same_uniforms=%u same_both=%u "
      "lists=%u distinct_materials=%u distinct_uniforms=%u",
      s.merge.records, s.merge.same_material, s.merge.same_uniforms, s.merge.same_both,
      s.merge.lists_with_records, s.merge.distinct_materials, s.merge.distinct_uniforms);
  RDebug::Printf(
      "OOT3D blocks lists=%u list_bytes=%u list_draws=%u list_ms=%u blocks=%u block_bytes=%u "
      "block_draws=%u",
      s.lists, s.list_bytes, s.list_draws, unsigned(s.list_us / 1000), s.blocks,
      s.block_bytes, s.block_draws);
  RDebug::Printf(
      "OOT3D blocks same=%u/%u draws reg_strict=%u/%u draws strict=%u/%u draws ms new=%u "
      "same=%u strict=%u",
      s.same, s.same_draws, s.reg_strict, s.reg_strict_draws, s.strict, s.strict_draws,
      unsigned(s.new_us / 1000), unsigned(s.same_us / 1000), unsigned(s.strict_us / 1000));
  for (const auto& src : s.sources) {
    if (!src.blocks) continue;
    RDebug::Printf(
        "OOT3D blocks source=%08x blocks=%u bytes=%u draws=%u same=%u strict=%u shape_same=%u",
        src.object, src.blocks, src.bytes, src.draws, src.same, src.strict, src.shape_same);
  }
  for (const auto& g : s.gaps) {
    if (!g.gaps) continue;
    RDebug::Printf(
        "OOT3D blocks gap after=%08x gaps=%u bytes=%u draws=%u first=%03x:%u %03x:%u %03x:%u "
        "%03x:%u",
        g.after, g.gaps, g.bytes, g.draws, g.first[0], g.first_count[0], g.first[1],
        g.first_count[1], g.first[2], g.first_count[2], g.first[3], g.first_count[3]);
  }
  for (int k = 0; k < 10; ++k) {
    int best = 0;
    for (int g = 1; g < kGroups; ++g)
      if (s.diff[g] > s.diff[best]) best = g;
    if (!s.diff[best]) break;
    if (best < kRegGroups) {
      RDebug::Printf("OOT3D blocks diff regs 0x%03x-0x%03x: %u", best * 16, best * 16 + 15,
                     s.diff[best]);
    } else if (best < kRegGroups + kUniformGroups) {
      const int row = (best - kRegGroups) * 8;
      RDebug::Printf("OOT3D blocks diff uniforms c%d-c%d: %u", row, row + 7, s.diff[best]);
    } else {
      RDebug::Printf("OOT3D blocks diff %s: %u",
                     best == kRegGroups + kUniformGroups ? "fixed" : "generations",
                     s.diff[best]);
    }
    s.diff[best] = 0;
  }
  s = {};
}

}  // namespace

void BlockListBegin(const std::uint32_t* p, std::uint32_t draws) {
  gMaterial = gPrevMaterial = gPrevUniforms = 0;
  gListMaterials.clear();
  gListUniforms.clear();
  gListStart = PerfNowUs();
  gListDraws = draws;
  gLastObject = 0;
  GapOpen(p, draws);
}

void BlockListEnd(const std::uint32_t* p, std::uint32_t bytes, std::uint32_t draws) {
  if (gActive.on) BlockEnd(p, draws);
  GapClose(p, draws);
  auto& s = gStats;
  if (!gListMaterials.empty()) {
    ++s.merge.lists_with_records;
    s.merge.distinct_materials += gListMaterials.size();
    s.merge.distinct_uniforms += gListUniforms.size();
  }
  ++s.lists;
  s.list_bytes += bytes;
  s.list_draws += draws - gListDraws;
  s.list_us += PerfNowUs() - gListStart;
  if (s.blocks >= 3000) Report();
}

void BlockBegin(const engine::Mark& mark, const std::uint32_t* words, const PicaState& state,
                std::uint32_t draws) {
  if (gActive.on) BlockEnd(words, draws);
  GapClose(words, draws);
  gLastObject = mark.object;
  // Entry state the block can read: registers it does not write first and
  // uniform rows it does not upload (W is a function of the bytes, so these
  // masked hashes compare across occurrences of the same block).
  const Writes w = Written(words, mark.size);
  if (mark.object == 0x0013A88C) gMaterial = Fnv(words, mark.size) ^ mark.size;
  if (mark.object == 0x0014E3E0) {
    // Uniform payload of the record, in command order.
    std::uint64_t uniforms = 1469598103934665603ull;
    const std::uint32_t* q = words;
    const std::uint32_t* end = words + mark.size / 4;
    while (q + 2 <= end) {
      const std::uint32_t header = q[1], id = header & 0xFFFF;
      const std::uint32_t extra = (header >> 20) & 0x7FF;
      const bool consecutive = header >> 31;
      for (std::uint32_t i = 0; i <= extra; ++i) {
        const std::uint32_t r = consecutive ? id + i : id;
        if (r >= 0x2C0 && r <= 0x2C8)
          uniforms = (uniforms ^ (i ? q[1 + i] : q[0])) * 1099511628211ull;
      }
      q += 2 + extra + (extra & 1);
    }
    auto& m = gStats.merge;
    ++m.records;
    const bool material = gPrevMaterial && gMaterial == gPrevMaterial;
    const bool same_uniforms = gPrevUniforms && uniforms == gPrevUniforms;
    m.same_material += material;
    m.same_uniforms += same_uniforms;
    m.same_both += material && same_uniforms;
    gPrevMaterial = gMaterial;
    gPrevUniforms = uniforms;
    ++gListMaterials[gMaterial];
    ++gListUniforms[uniforms];
  }
  Seen now;
  for (int g = 0; g < kRegGroups; ++g) {
    std::uint32_t masked[16];
    for (int i = 0; i < 16; ++i) {
      const std::uint32_t r = g * 16 + i;
      masked[i] = w.regs.test(r) || Transient(r) ? 0 : state.regs[r];
    }
    now.groups[g] = Fnv(masked, 64);
  }
  for (int g = 0; g < kUniformGroups; ++g) {
    float masked[8][4];
    for (int i = 0; i < 8; ++i) {
      const int row = g * 8 + i;
      const bool written = w.rows[row / 64] >> (row % 64) & 1;
      for (int c = 0; c < 4; ++c) masked[i][c] = written ? 0.0f : state.uniforms[row][c];
    }
    now.groups[kRegGroups + g] = Fnv(masked, 128);
  }
  now.groups[kRegGroups + kUniformGroups] = Fnv(state.fixed, sizeof(state.fixed));
  const std::uint32_t gens[] = {state.code_generation, state.light_reg_generation,
                                state.light_generation, state.fog_generation,
                                state.gas_generation};
  now.groups[kGroups - 1] = Fnv(gens, sizeof(gens));
  const std::uint64_t key = Fnv(words, mark.size) ^ mark.size;
  auto& s = gStats;
  ++s.blocks;
  s.block_bytes += mark.size;
  Source* source = nullptr;
  for (auto& src : s.sources) {
    if (src.blocks && src.object != mark.object) continue;
    source = &src;
    break;
  }
  if (source) {
    source->object = mark.object;
    ++source->blocks;
    source->bytes += mark.size;
  }
  int kind = 0;
  auto it = gSeen.find(key);
  if (it != gSeen.end()) {
    kind = 1;
    bool regs = true, all = true;
    for (int g = 0; g < kGroups; ++g) {
      if (it->second.groups[g] == now.groups[g]) continue;
      ++s.diff[g];
      all = false;
      if (g < kRegGroups) regs = false;
    }
    if (regs) kind = 2;
    if (all) kind = 3;
    it->second = now;
  } else {
    if (gSeen.size() >= kMaxBlocks) gSeen.clear();
    gSeen.emplace(key, now);
  }
  if (source) {
    if (kind) ++source->same;
    if (kind == 3) ++source->strict;
    const std::uint64_t shape = w.shape ^ mark.size;
    if (gShapes.count(shape)) ++source->shape_same;
    if (gShapes.size() >= kMaxBlocks) gShapes.clear();
    ++gShapes[shape];
  }
  gActive = {true, source, kind, draws, PerfNowUs()};
}

void BlockEnd(const std::uint32_t* p, std::uint32_t draws) {
  if (!gActive.on) return;
  GapOpen(p, draws);
  const std::uint64_t us = PerfNowUs() - gActive.start;
  const std::uint32_t n = draws - gActive.draws;
  auto& s = gStats;
  s.block_draws += n;
  if (gActive.source) gActive.source->draws += n;
  if (gActive.kind == 0) {
    s.new_us += us;
  } else {
    ++s.same;
    s.same_draws += n;
    s.same_us += us;
    if (gActive.kind >= 2) {
      ++s.reg_strict;
      s.reg_strict_draws += n;
    }
    if (gActive.kind == 3) {
      ++s.strict;
      s.strict_draws += n;
      s.strict_us += us;
    }
  }
  gActive.on = false;
}

}  // namespace oot3d::gpu
