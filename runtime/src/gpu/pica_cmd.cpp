// PICA200 command list walker: register writes into the shadow state,
// shader program and uniform uploads, and draw triggers.

#include <e32debug.h>

#include <cstring>

#include "gpu/gpu.h"
#include "gpu/pica_regs.h"
#include "gpu/renderer.h"
#include "gpu/vshader_trans.h"
#include "runtime.h"

namespace oot3d::gpu {

namespace {

PicaState gState;
uint32_t gLists = 0;
uint32_t gDraws = 0;
// Set by a CMDBUF_JUMP write: the list continues at that buffer.
int gJump = -1;
uint32_t gUniformWords[2][4];
uint32_t gUniformCount[2] = {};
uint32_t gFixedWords[3];
uint32_t gFixedCount = 0;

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

void Write(uint32_t id, uint32_t value, uint32_t mask) {
  // These register banks have no write side effects.
  if (id < kRegFogLutData0 || (id >= kRegAttribBufferBase && id < kRegDrawArrays)) {
    const uint32_t m = kMaskTable[mask & 15];
    auto& reg = gState.regs[id];
    reg = (reg & ~m) | (value & m);
    return;
  }
  if (id >= kRegCount) {
    Fatal("PICA register out of range", id);
  }
  // The fourth shader unit follows VS uploads until it is dedicated to GS.
  if (id >= kRegVsBoolUniform && id <= kRegVsSwizzleData7 &&
      !(gState.regs[kRegVsComMode] & 1) &&
      !(gState.regs[kRegGeostageConfig] & 3)) {
    Write(id - 0x30, value, mask);
  }
  const uint32_t m = kMaskTable[mask & 15];
  uint32_t& reg = gState.regs[id];
  const uint32_t old = reg;
  reg = (old & ~m) | (value & m);
  if (id >= kRegLight0 && id <= kRegLightAmbient && old != reg) {
    ++gState.light_reg_generation;
  }
  if (id >= kRegVsFloatUniformData0 && id <= kRegVsFloatUniformData7) {
    UniformWord(value, false);
    return;
  }
  if (id > kRegGsFloatIndex && id <= kRegGsFloatIndex + 8) {
    UniformWord(value, true);
    return;
  }
  if (id > kRegGsCodeOffset && id <= kRegGsCodeOffset + 8) {
    gState.gs_code[gState.regs[kRegGsCodeOffset]++ & 4095] = value;
    return;
  }
  if (id > kRegGsSwizzleOffset && id <= kRegGsSwizzleOffset + 8) {
    gState.gs_swizzle[gState.regs[kRegGsSwizzleOffset]++ & 127] = value;
    return;
  }
  if (id >= kRegVsCodeData0 && id <= kRegVsCodeData7) {
    uint32_t& offset = gState.regs[kRegVsCodeOffset];
    auto& word = gState.code[offset++ & 0xFFF];
    if (word != value) {
      word = value;
      ++gState.code_generation;
    }
    return;
  }
  if (id >= kRegVsSwizzleData0 && id <= kRegVsSwizzleData7) {
    uint32_t& offset = gState.regs[kRegVsSwizzleOffset];
    auto& word = gState.swizzle[offset++ & 0x7F];
    if (word != value) {
      word = value;
      ++gState.code_generation;
    }
    return;
  }
  if (id >= kRegFogLutData0 && id <= kRegFogLutData7) {
    uint32_t& index = gState.regs[kRegFogLutIndex];
    auto& word = gState.fog_lut[index++ & 0x7F];
    if (word != value) {
      word = value;
      ++gState.fog_generation;
    }
    return;
  }
  if (id >= kRegLightData0 && id <= kRegLightData7) {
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
  if (id == kRegGasData) {
    auto& word = gState.gas_lut[gState.regs[kRegGasIndex]++ & 15];
    if (word != value) {
      word = value;
      ++gState.gas_generation;
    }
    return;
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
      ++gDraws;
      Draw(gState, id == kRegDrawElements);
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

const PicaState& State() { return gState; }

float Float24(uint32_t value) {
  value &= 0xFFFFFF;
  uint32_t bits = (value >> 23) << 31;
  if (value & 0x7FFFFF) {
    const uint32_t exponent = (value >> 16) & 0x7F;
    bits |= (exponent == 0x7F ? 0xFFu : exponent + 64) << 23 | (value & 0xFFFF) << 7;
  }
  return Float32(bits);
}

void RunCommandList(uint32_t addr, uint32_t size) {
  if (size & 7) {
    Fatal("PICA command list size not 8-byte aligned", size);
  }
  const auto* p = reinterpret_cast<const uint32_t*>(GuestPointer(addr, size));
  const uint32_t* end = p + size / 4;
  gJump = -1;
  while (p < end) {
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
    } else if (!consecutive && mask == 0xF && id >= kRegVsFloatUniformData0 &&
        id <= kRegVsFloatUniformData7) {
      const uint32_t last = extra ? p[1 + extra] : value;
      if (!(gState.regs[kRegVsComMode] & 1) &&
          !(gState.regs[kRegGeostageConfig] & 3)) {
        UniformBurst(value, p + 2, extra, true);
        gState.regs[id - 0x30] = last;
      }
      UniformBurst(value, p + 2, extra, false);
      gState.regs[id] = last;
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
      p = reinterpret_cast<const uint32_t*>(PhysicalPointer(target, bytes));
      end = p + bytes / 4;
    }
  }
  if (++gLists % 600 == 0) {
    RDebug::Printf("OOT3D pica lists=%u draws=%u", gLists, gDraws);
  }
}

}  // namespace oot3d::gpu
