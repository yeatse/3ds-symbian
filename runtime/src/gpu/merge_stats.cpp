#include "gpu/merge_stats.h"

#include <e32debug.h>

#include <cstdio>
#include <cstring>
#include <unordered_map>

#include "gpu/pica_regs.h"

namespace oot3d::gpu {

namespace {

constexpr std::uint32_t kReportDraws = 3000;

// Registers that change between meshes of one batch without changing how they
// are drawn: data ports, triggers, the attribute and index addresses and counts.
bool Ignored(std::uint32_t r) {
  if (r >= 0x203 && r < 0x203 + 36 && (r - 0x203) % 3 == 0) return true;
  return (r >= 0x0E8 && r <= 0x0EF) || (r >= 0x1C8 && r <= 0x1CF) || r == 0x200 ||
         (r >= 0x227 && r <= 0x22B) || r == 0x22E || r == 0x22F ||
         (r >= 0x232 && r <= 0x235) || (r >= 0x291 && r <= 0x298) ||
         (r >= 0x29C && r <= 0x2A3) || (r >= 0x2A6 && r <= 0x2AD) ||
         (r >= 0x2C0 && r <= 0x2C8) || (r >= 0x2CB && r <= 0x2D3) ||
         (r >= 0x2D5 && r <= 0x2DD) || r == 0x25E || r == 0x25F;
}

struct Snapshot {
  bool valid = false;
  std::uint32_t regs[kRegCount];
  float uniforms[96][4];
  float fixed[16][4];
  std::uint32_t code_generation, light_generation, fog_generation;
};

struct Stats {
  std::uint32_t draws = 0, pairs = 0, compatible = 0, verts = 0, compatible_verts = 0;
  std::uint32_t code = 0, fixed = 0, regs_only = 0;
  std::uint32_t runs[7] = {};  // 1, 2, 3-4, 5-8, 9-16, 17-32, >32 draws
  std::unordered_map<std::uint64_t, std::uint32_t> masks;  // differing rows
  std::uint32_t reg_diff[kRegCount] = {};
  // Pairs sampling the same textures, and what else separates them.
  std::uint32_t tex_same = 0, tex_same_fixed = 0;
  std::uint32_t tex_reg_diff[kRegCount] = {};
};

Snapshot gPrev;
// Distinct draw states (everything but addresses and uniforms) per list.
std::unordered_map<std::uint64_t, std::uint32_t> gKeys;
std::uint32_t gLists = 0, gListDraws = 0, gListKeys = 0, gListKeyed = 0;

std::uint64_t Key(const PicaState& state) {
  std::uint64_t h = 1469598103934665603ull;
  for (std::uint32_t r = 0; r < kRegCount; ++r)
    if (!Ignored(r)) h = (h ^ state.regs[r]) * 1099511628211ull;
  const auto* f = reinterpret_cast<const std::uint32_t*>(state.fixed);
  for (int i = 0; i < 64; ++i) h = (h ^ f[i]) * 1099511628211ull;
  return (h ^ state.code_generation) * 1099511628211ull;
}
Stats gStats;
std::uint32_t gRun = 0;

void CloseRun() {
  if (!gRun) return;
  int b = 0;
  for (std::uint32_t n = gRun; n > 1 && b < 6; n = (n + 1) / 2) ++b;
  ++gStats.runs[b];
  gRun = 0;
}

void Report() {
  auto& s = gStats;
  RDebug::Printf(
      "OOT3D merge draws=%u pairs=%u compatible=%u verts=%u compatible_verts=%u "
      "code_diff=%u fixed_diff=%u regs_diff=%u runs=%u/%u/%u/%u/%u/%u/%u",
      s.draws, s.pairs, s.compatible, s.verts, s.compatible_verts, s.code, s.fixed,
      s.regs_only, s.runs[0], s.runs[1], s.runs[2], s.runs[3], s.runs[4], s.runs[5],
      s.runs[6]);
  for (int k = 0; k < 10 && !s.masks.empty(); ++k) {
    auto best = s.masks.begin();
    for (auto it = s.masks.begin(); it != s.masks.end(); ++it)
      if (it->second > best->second) best = it;
    char rows[200];
    int len = 0;
    const std::uint64_t lo = best->first;
    // The key folds rows 64..95 into the upper half when rows 32..63 are unused.
    for (int r = 0; r < 64 && len < 180; ++r)
      if (lo >> r & 1) len += std::snprintf(rows + len, sizeof(rows) - len, " %d", r);
    rows[len] = 0;
    RDebug::Printf("OOT3D merge rows count=%u:%s", best->second, rows);
    s.masks.erase(best);
  }
  RDebug::Printf("OOT3D merge tex_same=%u fixed_diff=%u", s.tex_same, s.tex_same_fixed);
  for (int k = 0; k < 12; ++k) {
    std::uint32_t best = 0;
    for (std::uint32_t r = 1; r < kRegCount; ++r)
      if (s.tex_reg_diff[r] > s.tex_reg_diff[best]) best = r;
    if (!s.tex_reg_diff[best]) break;
    RDebug::Printf("OOT3D merge tex reg %03x differs %u", best, s.tex_reg_diff[best]);
    s.tex_reg_diff[best] = 0;
  }
  for (int k = 0; k < 8; ++k) {
    std::uint32_t best = 0;
    for (std::uint32_t r = 1; r < kRegCount; ++r)
      if (s.reg_diff[r] > s.reg_diff[best]) best = r;
    if (!s.reg_diff[best]) break;
    RDebug::Printf("OOT3D merge reg %03x differs %u", best, s.reg_diff[best]);
    s.reg_diff[best] = 0;
  }
  s = Stats{};
}

}  // namespace

void MergeListBegin() {
  if (!gKeys.empty()) {
    ++gLists;
    gListKeys += gKeys.size();
    // Draws whose state already appeared earlier in the list.
    for (const auto& k : gKeys) gListKeyed += k.second - 1;
    gKeys.clear();
  }
  if (gLists >= 100) {
    RDebug::Printf("OOT3D merge lists=%u draws=%u distinct_states=%u repeated_draws=%u", gLists,
                   gListDraws, gListKeys, gListKeyed);
    gLists = gListDraws = gListKeys = gListKeyed = 0;
  }
  CloseRun();
  gPrev.valid = false;
}

void MergeDraw(const PicaState& state) {
  auto& s = gStats;
  ++s.draws;
  ++gListDraws;
  ++gKeys[Key(state)];
  s.verts += state.regs[kRegNumVertices];
  bool compatible = false;
  if (gPrev.valid) {
    ++s.pairs;
    bool regs = true;
    for (std::uint32_t r = 0; r < kRegCount; ++r) {
      if (gPrev.regs[r] == state.regs[r] || Ignored(r)) continue;
      regs = false;
      ++s.reg_diff[r];
    }
    const bool code = gPrev.code_generation == state.code_generation &&
                      gPrev.light_generation == state.light_generation &&
                      gPrev.fog_generation == state.fog_generation;
    const bool fixed = !std::memcmp(gPrev.fixed, state.fixed, sizeof(state.fixed));
    const bool tex = !std::memcmp(gPrev.regs + 0x80, state.regs + 0x80, 0x40 * 4);
    if (tex) {
      ++s.tex_same;
      s.tex_same_fixed += !fixed;
      for (std::uint32_t r = 0; r < kRegCount; ++r)
        if (gPrev.regs[r] != state.regs[r] && !Ignored(r)) ++s.tex_reg_diff[r];
    }
    s.code += !code;
    s.fixed += !fixed;
    s.regs_only += !regs;
    if (regs && code && fixed) {
      compatible = true;
      ++s.compatible;
      s.compatible_verts += state.regs[kRegNumVertices];
      std::uint64_t mask = 0;
      for (int r = 0; r < 96; ++r) {
        if (std::memcmp(gPrev.uniforms[r], state.uniforms[r], 16)) {
          mask |= 1ull << (r < 64 ? r : r - 32);
        }
      }
      ++s.masks[mask];
    }
  }
  if (compatible) {
    ++gRun;
  } else {
    CloseRun();
    gRun = 1;
  }
  std::memcpy(gPrev.regs, state.regs, sizeof(gPrev.regs));
  std::memcpy(gPrev.uniforms, state.uniforms, sizeof(gPrev.uniforms));
  std::memcpy(gPrev.fixed, state.fixed, sizeof(gPrev.fixed));
  gPrev.code_generation = state.code_generation;
  gPrev.light_generation = state.light_generation;
  gPrev.fog_generation = state.fog_generation;
  gPrev.valid = true;
  if (s.draws >= kReportDraws) {
    CloseRun();
    Report();
  }
}

}  // namespace oot3d::gpu
