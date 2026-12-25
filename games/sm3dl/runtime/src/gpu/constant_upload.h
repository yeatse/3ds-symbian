#pragma once

#include <algorithm>
#include <cstdint>
#include <string_view>

#include "gpu/derived_rows.h"
#include "gpu/pica_regs.h"
#include "gpu/vshader_trans.h"

namespace sm3dl::gpu {

// The rows of c[] a vertex shader can read, in order. The game's skinned
// programs read a palette of up to 20 bones through the address register and
// name every other row, so a draw needs only the bones its vertices refer to.
struct ConstantReads {
  static constexpr int kPaletteBase = gpu::kPaletteBase, kPaletteRows = gpu::kPaletteRows;
  static constexpr int kScaleRow = 93;  // its w holds the rows per bone
  static constexpr std::uint32_t kBoneInput = 7;

  std::uint8_t rows[kFloatUniforms] = {};
  int count = 0;
  int palette = -1;  // place of kPaletteBase in rows, or -1

  static ConstantReads All(int count) {
    ConstantReads reads;
    reads.count = count;
    for (int i = 0; i < count; ++i) reads.rows[i] = static_cast<std::uint8_t>(i);
    return reads;
  }

  // `source` is the GLSL text, `count` the rows the driver accepts.
  static ConstantReads Find(std::string_view source, int count) {
    if (source.find("(c[93].wwww) * (v7.x") == source.npos ||
        source.find("a0.y") != source.npos) {
      return All(count);
    }
    bool used[kFloatUniforms] = {}, relative = false;
    const auto main = source.find("void main()");
    for (auto at = main; (at = source.find("c[", at)) != source.npos;) {
      const char before = source[at - 1];
      at += 2;
      if (before == '_' || (before >= '0' && before <= '9') || (before >= 'a' && before <= 'z') ||
          (before >= 'A' && before <= 'Z')) {
        continue;
      }
      int row = 0;
      const auto digits = at;
      while (source[at] >= '0' && source[at] <= '9') row = 10 * row + (source[at++] - '0');
      if (at == digits || row >= static_cast<int>(kFloatUniforms)) return All(count);
      if (source[at] == ']') {
        used[row] = true;
      } else if (source.substr(at, 8) == " + a0.x]" && row >= kPaletteBase &&
                 row < kPaletteBase + 3) {
        relative = true;
      } else {
        return All(count);
      }
    }
    if (!relative || count < kPaletteBase + kPaletteRows) return All(count);
    ConstantReads reads;
    for (int row = 0; row < count; ++row) {
      const bool bone = row >= kPaletteBase && row < kPaletteBase + kPaletteRows;
      if (row == kPaletteBase) reads.palette = reads.count;
      if (bone || used[row]) reads.rows[reads.count++] = static_cast<std::uint8_t>(row);
    }
    return reads;
  }
};

// One shadow per linked program. A larger palette may expose rows that
// haven't been checked in this generation, even when no registers changed.
struct ConstantUpload {
  // Beyond some 64 rows a call costs the 808's driver 60 to 210 us of CPU, a
  // short one about 3.
  static constexpr int kMaxRows = 32;
  static constexpr int kMaxGap = 4;  // unchanged rows sent to save a call

  static constexpr std::uint32_t kNever = ~0u;
  std::uint32_t generation = 0;
  bool checked = false;
  int checked_bones = 0;
  std::uint32_t versions[kFloatUniforms];
  float packed[kFloatUniforms][4] = {};

  ConstantUpload() { std::fill(std::begin(versions), std::end(versions), kNever); }

  // Calls send(first, end) for each range of rows to upload from `packed`.
  template <typename Send>
  __attribute__((always_inline)) void Update(const PicaState& state,
                                             const VertexConstants& layout,
                                             const ConstantReads& reads, std::uint32_t gen,
                                             int bone_rows, const DerivedRows* derived,
                                             Send send) {
    if (checked && generation == gen && bone_rows <= checked_bones) return;
    checked = true;
    generation = gen;
    checked_bones = bone_rows;
    if (derived) derived->Update(state.uniforms, state.uniform_versions);
    const int unused = reads.palette >= 0 ? reads.palette + bone_rows : -1;
    int first = 0, end = 0;
    for (int n = 0; n < reads.count; ++n) {
      if (n == unused) {
        n = reads.palette + ConstantReads::kPaletteRows;
        if (n >= reads.count) break;
      }
      const int i = reads.rows[n];
      const auto src = layout.source[i];
      const bool own = src >= kFloatUniforms;
      const auto version = own ? derived->version : state.uniform_versions[src];
      if (versions[i] == version) continue;
      versions[i] = version;
      __builtin_memcpy(packed[i], own ? derived->rows[src - kFloatUniforms] : state.uniforms[src],
                       sizeof(packed[i]));
      if (end && (i - end >= kMaxGap || i - first >= kMaxRows)) {
        send(first, end);
        end = 0;
      }
      if (!end) first = i;
      end = i + 1;
    }
    if (end) send(first, end);
  }
};

}  // namespace sm3dl::gpu
