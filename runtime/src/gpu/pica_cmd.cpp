// PICA200 command list walker: register writes into the shadow state,
// shader program and uniform uploads, and draw triggers.

#include <e32debug.h>

#include <cstring>
#include <new>
#include <unordered_map>

#include "engine_hooks.h"
#include "gpu/block_stats.h"
#include "gpu/merge_stats.h"
#include "gpu/gpu.h"
#include "gpu/trace.h"
#include "gpu/pica_regs.h"
#include "gpu/renderer.h"
#include "gpu/vshader_trans.h"
#include "runtime.h"

namespace oot3d::gpu {

namespace {

// 256 bytes (eight cache lines) ahead of the parser.
constexpr uint32_t kParsePrefetchWords = 64;

PicaState gState;
uint32_t gLists = 0;
uint32_t gDraws = 0;
uint32_t gUntagged = 0;
// Set by a CMDBUF_JUMP write: the list continues at that buffer.
int gJump = -1;
uint32_t gUniformWords[2][4];
uint32_t gUniformCount[2] = {};
uint32_t gFixedWords[3];
uint32_t gFixedCount = 0;
uint32_t gGsMirrorMask[3] = {};
bool gGsMirrorAny = false;

// Diagnostic only (cmd_stats=1): how lists split into jumped sub-buffers.
struct JumpTarget {
  uint32_t bytes = 0, seen = 0, changed = 0, draws = 0;
  uint64_t hash = 0;
};
struct CmdStats {
  uint32_t lists = 0, jumps = 0, main_bytes = 0, sub_bytes = 0;
  uint32_t main_draws = 0, sub_draws = 0, returns = 0;
  uint32_t main_regs[kRegCount] = {}, sub_regs[kRegCount] = {};
  std::unordered_map<uint32_t, JumpTarget> targets;
};
CmdStats* gCmdStats = nullptr;
bool gMergeStats = false;  // cmd_stats=3

uint64_t HashWords(const uint32_t* p, uint32_t n) {
  uint64_t h = 1469598103934665603ull;
  for (uint32_t i = 0; i < n; ++i) h = (h ^ p[i]) * 1099511628211ull;
  return h;
}

void ReportCmdStats() {
  auto& s = *gCmdStats;
  uint32_t stable = 0, changed = 0, stable_draws = 0;
  for (const auto& [addr, t] : s.targets) {
    if (t.changed) ++changed; else ++stable;
    if (!t.changed) stable_draws += t.draws;
  }
  RDebug::Printf(
      "OOT3D cmdstats lists=%u jumps=%u main_bytes=%u sub_bytes=%u "
      "main_draws=%u sub_draws=%u targets=%u stable=%u changed=%u "
      "stable_draws=%u returns=%u",
      s.lists, s.jumps, s.main_bytes, s.sub_bytes, s.main_draws, s.sub_draws,
      unsigned(s.targets.size()), stable, changed, stable_draws, s.returns);
  for (int which = 0; which < 2; ++which) {
    uint32_t* regs = which ? s.sub_regs : s.main_regs;
    for (int k = 0; k < 12; ++k) {
      uint32_t best = 0;
      for (uint32_t r = 1; r < kRegCount; ++r)
        if (regs[r] > regs[best]) best = r;
      if (!regs[best]) break;
      RDebug::Printf("OOT3D cmdstats %s reg=0x%03x writes=%u",
                     which ? "sub" : "main", best, regs[best]);
      regs[best] = 0;
    }
  }
  s.~CmdStats();
  new (&s) CmdStats();
}

constexpr uint32_t kMaskTable[16] = {
    0x00000000u, 0x000000FFu, 0x0000FF00u, 0x0000FFFFu,
    0x00FF0000u, 0x00FF00FFu, 0x00FFFF00u, 0x00FFFFFFu,
    0xFF000000u, 0xFF0000FFu, 0xFF00FF00u, 0xFF00FFFFu,
    0xFFFF0000u, 0xFFFF00FFu, 0xFFFFFF00u, 0xFFFFFFFFu,
};

float Float32(uint32_t bits) {
  float f;
  __builtin_memcpy(&f, &bits, 4);
  return f;
}

__attribute__((always_inline)) inline uint32_t Float24Bits(uint32_t value) {
  const uint32_t sign = (value & 0x800000u) << 8;
  const uint32_t mag = value & 0x7FFFFFu;
  if (!mag) return sign;
  const uint32_t exp = mag >> 16;
  return sign | ((exp == 0x7Fu ? 0xFFu : exp + 64u) << 23) |
         ((mag & 0xFFFFu) << 7);
}

__attribute__((always_inline)) inline void UnpackFloat24Bits(
    const uint32_t* w, uint32_t out[4]) {
  const uint32_t w0 = w[0], w1 = w[1], w2 = w[2];
  out[3] = Float24Bits(w0 >> 8);
  out[2] = Float24Bits(((w0 & 0xFFu) << 16) | (w1 >> 16));
  out[1] = Float24Bits(((w1 & 0xFFFFu) << 8) | (w2 >> 24));
  out[0] = Float24Bits(w2 & 0xFFFFFFu);
}

void FlushGsUniformMirror() {
  if (!gGsMirrorAny) return;
  for (uint32_t w = 0; w < 3; ++w) {
    uint32_t bits = gGsMirrorMask[w];
    gGsMirrorMask[w] = 0;
    while (bits) {
      const uint32_t bit = static_cast<uint32_t>(__builtin_ctz(bits));
      const uint32_t idx = (w << 5) + bit;
      __builtin_memcpy(gState.gs_uniforms[idx], gState.uniforms[idx], 16);
      bits &= bits - 1;
    }
  }
  gGsMirrorAny = false;
}

__attribute__((always_inline)) inline void StoreVsVectorBits(
    const uint32_t bits[4], uint32_t index, bool mirror_gs) {
  if (index < 96) {
    float* u = gState.uniforms[index];
    uint32_t before[4];
    __builtin_memcpy(before, u, sizeof(before));
    if ((before[0] ^ bits[0]) | (before[1] ^ bits[1]) |
        (before[2] ^ bits[2]) | (before[3] ^ bits[3])) {
      __builtin_memcpy(u, bits, sizeof(before));
      ++gState.uniform_generation;
      ++gState.uniform_versions[index];
      if (index >= kSkinBoneBase && index < kSkinBoneBase + kSkinBoneRows) {
        ++gState.bone_generation;
      } else {
        ++gState.static_uniform_generation;
      }
    }
    if (mirror_gs) {
      gGsMirrorMask[index >> 5] |= 1u << (index & 31);
      gGsMirrorAny = true;
    }
  }
}

// Three words hold w, z, y, x as float24, most significant first.
void UnpackFloat24(const uint32_t* w, float* out) {
  out[3] = Float24(w[0] >> 8);
  out[2] = Float24((w[0] & 0xFF) << 16 | w[1] >> 16);
  out[1] = Float24((w[1] & 0xFFFF) << 8 | w[2] >> 24);
  out[0] = Float24(w[2] & 0xFFFFFF);
}

void UploadVector(const uint32_t* words, bool gs, uint32_t& index_reg) {
  const bool f32 = index_reg >> 31;
  const uint32_t index = index_reg & 0x7F;
  if (index < 96) {
    float* u = gs ? gState.gs_uniforms[index] : gState.uniforms[index];
    float decoded[4];
    if (f32) {
      for (int i = 0; i < 4; ++i) {
        decoded[3 - i] = Float32(words[i]);
      }
    } else {
      UnpackFloat24(words, decoded);
    }
    // Preserve signed zero and NaN payloads when testing register changes.
    uint32_t before[4], after[4];
    __builtin_memcpy(before, u, sizeof(before));
    __builtin_memcpy(after, decoded, sizeof(after));
    if (!((before[0] ^ after[0]) | (before[1] ^ after[1]) |
          (before[2] ^ after[2]) | (before[3] ^ after[3]))) {
      index_reg = (index_reg & ~0x7Fu) | ((index + 1) & 0x7F);
      return;
    }
    __builtin_memcpy(u, decoded, sizeof(decoded));
    ++gState.uniform_generation;
    if (!gs) {
      ++gState.uniform_versions[index];
      if (index >= kSkinBoneBase && index < kSkinBoneBase + kSkinBoneRows) {
        ++gState.bone_generation;
      } else {
        ++gState.static_uniform_generation;
      }
    }
  }
  index_reg = (index_reg & ~0x7Fu) | ((index + 1) & 0x7F);
}

void UniformWord(uint32_t value, bool gs) {
  auto& words = gUniformWords[gs];
  auto& count = gUniformCount[gs];
  uint32_t& index_reg =
      gState.regs[gs ? kRegGsFloatIndex : kRegVsFloatUniformIndex];
  const bool f32 = index_reg >> 31;
  words[count++] = value;
  if (count < (f32 ? 4u : 3u)) {
    return;
  }
  count = 0;
  UploadVector(words, gs, index_reg);
}

// A burst can start or finish in the middle of a vector.
void UniformBurst(uint32_t first, const uint32_t* data, uint32_t n, bool gs) {
  UniformWord(first, gs);
  while (n && gUniformCount[gs]) {
    UniformWord(*data++, gs);
    --n;
  }
  auto& index = gState.regs[gs ? kRegGsFloatIndex : kRegVsFloatUniformIndex];
  const uint32_t width = index >> 31 ? 4 : 3;
  while (n >= width) {
    UploadVector(data, gs, index);
    data += width;
    n -= width;
  }
  while (n) {
    UniformWord(*data++, gs);
    --n;
  }
}

// Decodes VS uniform bursts in one pass and defers optional GS mirroring.
void FastUniformBurst(uint32_t first, const uint32_t* data, uint32_t n,
                      bool mirror_gs) {
  uint32_t& index_reg = gState.regs[kRegVsFloatUniformIndex];
  const bool f32 = (index_reg >> 31) != 0;
  const uint32_t width = f32 ? 4u : 3u;
  uint32_t idx = index_reg & 0x7Fu;

  auto emit_from_words = [&](const uint32_t* w) __attribute__((always_inline)) {
    uint32_t bits[4];
    if (f32) {
      bits[3] = w[0];
      bits[2] = w[1];
      bits[1] = w[2];
      bits[0] = w[3];
    } else {
      UnpackFloat24Bits(w, bits);
    }
    StoreVsVectorBits(bits, idx, mirror_gs);
    idx = (idx + 1) & 0x7Fu;
  };

  if (gUniformCount[0] == 0 && n >= width - 1) {
    uint32_t tmp[4];
    tmp[0] = first;
    tmp[1] = data[0];
    tmp[2] = data[1];
    if (width == 4) {
      tmp[3] = data[2];
      data += 3;
      n -= 3;
    } else {
      data += 2;
      n -= 2;
    }
    emit_from_words(tmp);
  } else {
    gUniformWords[0][gUniformCount[0]++] = first;
    if (gUniformCount[0] == width) {
      gUniformCount[0] = 0;
      emit_from_words(gUniformWords[0]);
    }
    while (n && gUniformCount[0]) {
      gUniformWords[0][gUniformCount[0]++] = *data++;
      --n;
      if (gUniformCount[0] == width) {
        gUniformCount[0] = 0;
        emit_from_words(gUniformWords[0]);
      }
    }
  }

  if (f32) {
    while (n >= 4) {
      const uint32_t bits[4] = {data[3], data[2], data[1], data[0]};
      StoreVsVectorBits(bits, idx, mirror_gs);
      idx = (idx + 1) & 0x7Fu;
      data += 4;
      n -= 4;
    }
  } else {
    while (n >= 3) {
      uint32_t bits[4];
      UnpackFloat24Bits(data, bits);
      StoreVsVectorBits(bits, idx, mirror_gs);
      idx = (idx + 1) & 0x7Fu;
      data += 3;
      n -= 3;
    }
  }

  while (n) {
    gUniformWords[0][gUniformCount[0]++] = *data++;
    --n;
  }

  index_reg = (index_reg & ~0x7Fu) | idx;
  if (mirror_gs) {
    gState.regs[kRegGsFloatIndex] = index_reg;
    gUniformCount[1] = gUniformCount[0];
    for (uint32_t i = 0; i < gUniformCount[0]; ++i) {
      gUniformWords[1][i] = gUniformWords[0][i];
    }
  }
}

void FixedAttribWord(uint32_t value) {
  gFixedWords[gFixedCount++] = value;
  if (gFixedCount < 3) {
    return;
  }
  gFixedCount = 0;
  uint32_t& index_reg = gState.regs[kRegFixedAttribIndex];
  const uint32_t index = index_reg & 0xF;
  if (index == 0xF) {
    Fatal("immediate-mode vertex submission", value);
  }
  UnpackFloat24(gFixedWords, gState.fixed[index]);
  index_reg = (index_reg & ~0xFu) | (index + 1);
}

// Write() classifies a register with one table lookup.
enum WriteClass : uint8_t {
  kWritePlain,
  kWriteOther,  // switch below; most registers end here with no effect
  kWriteVsData,
  kWriteGsData,
  kWriteGsCode,
  kWriteGsSwizzle,
  kWriteVsCode,
  kWriteVsSwizzle,
  kWriteFog,
  kWriteLight,
  kWriteGas,
  kWriteMirror = 0x40,    // VS register mirrored into the fourth unit
  kWriteLightReg = 0x80,  // bumps light_reg_generation on change
};

struct WriteTable {
  uint8_t cls[kRegCount];
  constexpr WriteTable() : cls() {
    for (uint32_t id = 0; id < kRegCount; ++id) {
      uint8_t c = kWriteOther;
      if (id < kRegFogLutData0 || (id >= kRegAttribBufferBase && id < kRegDrawArrays)) {
        c = kWritePlain;
      } else if (id >= kRegVsFloatUniformData0 && id <= kRegVsFloatUniformData7) {
        c = kWriteVsData;
      } else if (id > kRegGsFloatIndex && id <= kRegGsFloatIndex + 8) {
        c = kWriteGsData;
      } else if (id > kRegGsCodeOffset && id <= kRegGsCodeOffset + 8) {
        c = kWriteGsCode;
      } else if (id > kRegGsSwizzleOffset && id <= kRegGsSwizzleOffset + 8) {
        c = kWriteGsSwizzle;
      } else if (id >= kRegVsCodeData0 && id <= kRegVsCodeData7) {
        c = kWriteVsCode;
      } else if (id >= kRegVsSwizzleData0 && id <= kRegVsSwizzleData7) {
        c = kWriteVsSwizzle;
      } else if (id >= kRegFogLutData0 && id <= kRegFogLutData7) {
        c = kWriteFog;
      } else if (id >= kRegLightData0 && id <= kRegLightData7) {
        c = kWriteLight;
      } else if (id == kRegGasData) {
        c = kWriteGas;
      }
      if (c != kWritePlain) {
        if (id >= kRegVsBoolUniform && id <= kRegVsSwizzleData7) c |= kWriteMirror;
        if (id >= kRegLight0 && id <= kRegLightAmbient) c |= kWriteLightReg;
      }
      cls[id] = c;
    }
  }
};
constexpr WriteTable kWriteTable;

void Write(uint32_t id, uint32_t value, uint32_t mask) {
  if (id >= kRegCount) {
    Fatal("PICA register out of range", id);
  }
  const uint32_t c = kWriteTable.cls[id];
  const uint32_t m = kMaskTable[mask & 15];
  uint32_t& reg = gState.regs[id];
  if (c == kWritePlain) {
    reg = (reg & ~m) | (value & m);
    return;
  }
  if ((c & kWriteMirror) && !(gState.regs[kRegVsComMode] & 1) &&
      !(gState.regs[kRegGeostageConfig] & 3)) {
    Write(id - 0x30, value, mask);
  }
  const uint32_t old = reg;
  reg = (old & ~m) | (value & m);
  if ((c & kWriteLightReg) && old != reg) {
    ++gState.light_reg_generation;
  }
  switch (c & 0x3F) {
    case kWriteVsData:
      FlushGsUniformMirror();
      UniformWord(value, false);
      return;
    case kWriteGsData:
      FlushGsUniformMirror();
      UniformWord(value, true);
      return;
    case kWriteGsCode:
      gState.gs_code[gState.regs[kRegGsCodeOffset]++ & 4095] = value;
      return;
    case kWriteGsSwizzle:
      gState.gs_swizzle[gState.regs[kRegGsSwizzleOffset]++ & 127] = value;
      return;
    case kWriteVsCode: {
      auto& word = gState.code[gState.regs[kRegVsCodeOffset]++ & 0xFFF];
      if (word != value) {
        word = value;
        ++gState.code_generation;
      }
      return;
    }
    case kWriteVsSwizzle: {
      auto& word = gState.swizzle[gState.regs[kRegVsSwizzleOffset]++ & 0x7F];
      if (word != value) {
        word = value;
        ++gState.code_generation;
      }
      return;
    }
    case kWriteFog: {
      auto& word = gState.fog_lut[gState.regs[kRegFogLutIndex]++ & 0x7F];
      if (word != value) {
        word = value;
        ++gState.fog_generation;
      }
      return;
    }
    case kWriteLight: {
      uint32_t& cursor = gState.regs[kRegLightIndex];
      const uint32_t table = (cursor >> 8) & 31;
      if (table >= 24) {
        Fatal("lighting LUT out of range", cursor);
      }
      auto& word = gState.lighting_lut[table][cursor & 255];
      if (word != value) {
        word = value;
        ++gState.light_rows[table];
        ++gState.light_generation;
      }
      cursor = (cursor & ~255u) | ((cursor + 1) & 255);
      return;
    }
    case kWriteGas: {
      auto& word = gState.gas_lut[gState.regs[kRegGasIndex]++ & 15];
      if (word != value) {
        word = value;
        ++gState.gas_generation;
      }
      return;
    }
    default:
      break;
  }
  switch (id) {
    case kRegVsFloatUniformIndex:
      gUniformCount[0] = 0;
      break;
    case kRegGsFloatIndex:
      gUniformCount[1] = 0;
      break;
    case kRegFixedAttribIndex:
      gFixedCount = 0;
      break;
    case kRegFixedAttribData0:
    case kRegFixedAttribData0 + 1:
    case kRegFixedAttribData2:
      FixedAttribWord(value);
      break;
    case kRegDrawArrays:
    case kRegDrawElements:
      if ((gState.regs[kRegGeostageConfig] & 3) == 2) {
        FlushGsUniformMirror();
      }
      ++gDraws;
      gUntagged += !gState.engine_object;
      if (gMergeStats) MergeDraw(gState);
      if (trace::mode != trace::Parse) Draw(gState, id == kRegDrawElements);
      gState.engine_object = 0;
      break;
    case kRegCmdBufJump0:
    case kRegCmdBufJump1:
      gJump = static_cast<int>(id - kRegCmdBufJump0);
      break;
    default:
      break;
  }
}

}  // namespace

namespace trace {
namespace {
PicaState saved;
uint32_t words[2][4], counts[2], fixed[3], fixed_count;
}  // namespace

void SaveParser() {
  saved = State();
  std::memcpy(words, gUniformWords, sizeof(words));
  std::memcpy(counts, gUniformCount, sizeof(counts));
  std::memcpy(fixed, gFixedWords, sizeof(fixed));
  fixed_count = gFixedCount;
}

void RestoreParser() {
  // Never reuse a version belonging to the end of the previous iteration.
  saved.code_generation = gState.code_generation + 1;
  saved.uniform_generation = gState.uniform_generation + 1;
  saved.static_uniform_generation = gState.static_uniform_generation + 1;
  saved.bone_generation = gState.bone_generation + 1;
  saved.fog_generation = gState.fog_generation + 1;
  saved.gas_generation = gState.gas_generation + 1;
  saved.light_generation = gState.light_generation + 1;
  saved.light_reg_generation = gState.light_reg_generation + 1;
  for (unsigned i = 0; i < 96; ++i)
    saved.uniform_versions[i] = gState.uniform_versions[i] + 1;
  for (unsigned i = 0; i < 24; ++i)
    saved.light_rows[i] = gState.light_rows[i] + 1;
  gState = saved;
  gGsMirrorAny = false;
  std::memset(gGsMirrorMask, 0, sizeof(gGsMirrorMask));
  std::memcpy(gUniformWords, words, sizeof(words));
  std::memcpy(gUniformCount, counts, sizeof(counts));
  std::memcpy(gFixedWords, fixed, sizeof(fixed));
  gFixedCount = fixed_count;
}
}  // namespace trace

const PicaState& State() {
  FlushGsUniformMirror();
  return gState;
}

float Float24(uint32_t value) { return Float32(Float24Bits(value)); }

uint32_t ParsedDraws() { return gDraws; }
uint32_t UntaggedDraws() { return gUntagged; }

bool CmdStatsEnabled() { return gCmdStats != nullptr; }
bool gPoison = false;
bool PoisonLists() { return gPoison; }
bool gProgramStats = false;
bool ProgramStats() { return gProgramStats; }

void EnableCmdStats(int mode) {
  gPoison = mode == 2;
  gMergeStats = mode == 3;
  gProgramStats = mode == 4;
  if (mode <= 2 && !gCmdStats) gCmdStats = new CmdStats();
}

void RunCommandList(uint32_t addr, uint32_t size) {
  if (size & 7) {
    Fatal("PICA command list size not 8-byte aligned", size);
  }
  const auto* p = reinterpret_cast<const uint32_t*>(GuestPointer(addr, size));
  const uint32_t* end = p + size / 4;
  gJump = -1;
  const uint32_t* seg = p;
  const uint32_t* const list_begin = p;
  const uint32_t* const list_end = end;
  uint32_t seg_draws = gDraws;
  JumpTarget* sub = nullptr;
  static const engine::Mark kNoMarks[1] = {{~0u, 0, 0}};
  // Guest addresses are 32-bit; host tests only ever see the sentinel.
  auto guest = [](const uint32_t* q) {
    return static_cast<uint32_t>(reinterpret_cast<uintptr_t>(q));
  };
  const engine::Mark* mark =
      engine::Tagging() && !trace::Counting()
          ? engine::CollectMarks(guest(p), guest(end))
          : kNoMarks;
  gState.engine_object = 0;
  if (gMergeStats) MergeListBegin();
  const bool blocks = mark != kNoMarks && engine::Blocks();
  if (blocks) BlockListBegin(p, gDraws);
  uint32_t block_end = 0;
  auto close_segment = [&](const uint32_t* stop) {
    auto& s = *gCmdStats;
    const uint32_t bytes = uint32_t(stop - seg) * 4;
    const uint32_t draws = gDraws - seg_draws;
    if (sub) {
      s.sub_bytes += bytes;
      s.sub_draws += draws;
      sub->draws += draws;
    } else {
      s.main_bytes += bytes;
      s.main_draws += draws;
    }
  };
  while (p < end) {
    if (block_end && guest(p) >= block_end) {
      BlockEnd(p, gDraws);
      block_end = 0;
    }
    while (guest(p) >= mark->addr) {
      if (guest(p) == mark->addr) {
        if (!mark->size) {
          gState.engine_object = mark->object;
        } else if (mark->addr + mark->size <= guest(end) &&
                   !(block_end && mark->addr + mark->size <= block_end)) {
          // Blocks nested in an enclosing one (a commit inside a direct
          // writer) are covered by it.
          BlockBegin(*mark, p, gState, gDraws);
          block_end = mark->addr + mark->size;
        }
      }
      ++mark;
    }
    if (gCmdStats) {
      const uint32_t id = p[1] & 0xFFFF;
      const uint32_t extra = (p[1] >> 20) & 0x7FF;
      if (id < kRegCount) (sub ? gCmdStats->sub_regs : gCmdStats->main_regs)[id] += 1 + extra;
    }
    // The game wrote these lists long before: most lines miss the cache.
    __builtin_prefetch(p + kParsePrefetchWords);
    const uint32_t value = p[0];
    const uint32_t header = p[1];
    const uint32_t id = header & 0xFFFF;
    const uint32_t mask = (header >> 16) & 0xF;
    const uint32_t extra = (header >> 20) & 0x7FF;
    const bool consecutive = header >> 31;
    if (p + 2 + extra > end) {
      Fatal("PICA command runs past the list", header);
    }
    if (consecutive && mask == 15 &&
        (id + extra < kRegFogLutData0 ||
         (id >= kRegAttribBufferBase && id + extra < kRegDrawArrays))) {
      gState.regs[id] = value;
      for (uint32_t i = 0; i < extra; ++i) gState.regs[id + 1 + i] = p[2 + i];
    } else if (!consecutive && mask == 15 && extra &&
               ((id >= kRegVsCodeData0 && id <= kRegVsCodeData7) ||
                (id >= kRegVsSwizzleData0 && id <= kRegVsSwizzleData7))) {
      const bool code = id <= kRegVsCodeData7;
      const uint32_t wrap = code ? 4095 : 127;
      const uint32_t offset = code ? kRegVsCodeOffset : kRegVsSwizzleOffset;
      uint32_t* dst = code ? gState.code : gState.swizzle;
      uint32_t& cursor = gState.regs[offset];
      const bool mirror = !(gState.regs[kRegVsComMode] & 1) &&
                          !(gState.regs[kRegGeostageConfig] & 3);
      if (mirror) {
        auto* gs = code ? gState.gs_code : gState.gs_swizzle;
        auto& pos = gState.regs[offset - 0x30];
        gs[pos++ & wrap] = value;
        for (uint32_t i = 0; i < extra; ++i) gs[pos++ & wrap] = p[2 + i];
        gState.regs[id - 0x30] = p[1 + extra];
      }
      uint32_t changes = 0;
      for (uint32_t i = 0; i <= extra; ++i) {
        auto& word = dst[cursor++ & wrap];
        const uint32_t next = i ? p[1 + i] : value;
        changes += word != next;
        word = next;
      }
      gState.code_generation += changes;
      gState.regs[id] = p[1 + extra];
    } else if (mask == 0xF && id >= kRegVsFloatUniformData0 &&
               id <= kRegVsFloatUniformData7 &&
               (!consecutive || id + extra <= kRegVsFloatUniformData7)) {
      const bool mirror = !(gState.regs[kRegVsComMode] & 1) &&
                          !(gState.regs[kRegGeostageConfig] & 3);
      const bool lockstep =
          mirror &&
          gState.regs[kRegGsFloatIndex] ==
              gState.regs[kRegVsFloatUniformIndex] &&
          gUniformCount[1] == gUniformCount[0];
      if (consecutive) {
        gState.regs[id] = value;
        if (mirror) gState.regs[id - 0x30] = value;
        for (uint32_t i = 0; i < extra; ++i) {
          gState.regs[id + 1 + i] = p[2 + i];
          if (mirror) gState.regs[id - 0x30 + 1 + i] = p[2 + i];
        }
      } else {
        const uint32_t last = extra ? p[1 + extra] : value;
        gState.regs[id] = last;
        if (mirror) gState.regs[id - 0x30] = last;
      }
      if (lockstep) {
        FastUniformBurst(value, p + 2, extra, true);
      } else if (!mirror) {
        FlushGsUniformMirror();
        FastUniformBurst(value, p + 2, extra, false);
      } else {
        FlushGsUniformMirror();
        UniformBurst(value, p + 2, extra, true);
        UniformBurst(value, p + 2, extra, false);
      }
    } else {
      Write(id, value, mask);
      for (uint32_t i = 0; i < extra; ++i) {
        Write(consecutive ? id + 1 + i : id, p[2 + i], mask);
      }
    }
    p += 2 + extra + (extra & 1);
    if (gJump >= 0) {
      const uint32_t target = gState.regs[kRegCmdBufAddr0 + gJump] << 3;
      const uint32_t bytes = gState.regs[kRegCmdBufSize0 + gJump] << 3;
      gJump = -1;
      mark = kNoMarks;
      trace::command_read = true;
      const uint32_t* from = p;
      p = reinterpret_cast<const uint32_t*>(PhysicalPointer(target, bytes));
      trace::command_read = false;
      end = p + bytes / 4;
      for (uint32_t w = 8; w < kParsePrefetchWords && w < bytes / 4; w += 8)
        __builtin_prefetch(p + w);
      if (gCmdStats) {
        close_segment(from);
        ++gCmdStats->jumps;
        seg = p;
        seg_draws = gDraws;
        // A jump back into the submitted list ends a sub-buffer.
        if (p >= list_begin && p < list_end) {
          ++gCmdStats->returns;
          sub = nullptr;
          continue;
        }
        auto& t = gCmdStats->targets[target];
        const uint64_t h = HashWords(p, bytes / 4);
        if (t.seen && (t.hash != h || t.bytes != bytes)) ++t.changed;
        t.hash = h;
        t.bytes = bytes;
        ++t.seen;
        sub = &t;
      }
    }
  }
  if (gCmdStats) {
    close_segment(p);
    if (++gCmdStats->lists == 300) ReportCmdStats();
  }
  if (blocks) BlockListEnd(p, size, gDraws);
  if (++gLists % 600 == 0) {
    RDebug::Printf("OOT3D pica lists=%u draws=%u", gLists, gDraws);
  }
}

}  // namespace oot3d::gpu
