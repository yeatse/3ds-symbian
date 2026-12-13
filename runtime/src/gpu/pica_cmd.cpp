// PICA200 command list walker: register writes into the shadow state,
// shader program and uniform uploads, and draw triggers.

#include <e32debug.h>

#include <cstring>

#include "gpu/gpu.h"
#include "gpu/pica_regs.h"
#include "gpu/renderer.h"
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

uint32_t ExpandMask(uint32_t mask) {
  uint32_t m = 0;
  for (uint32_t i = 0; i < 4; ++i) {
    if (mask & (1u << i)) {
      m |= 0xFFu << (8 * i);
    }
  }
  return m;
}

float Float32(uint32_t bits) {
  float f;
  std::memcpy(&f, &bits, 4);
  return f;
}

// Three words hold w, z, y, x as float24, most significant first.
void UnpackFloat24(const uint32_t* w, float* out) {
  out[3] = Float24(w[0] >> 8);
  out[2] = Float24((w[0] & 0xFF) << 16 | w[1] >> 16);
  out[1] = Float24((w[1] & 0xFFFF) << 8 | w[2] >> 24);
  out[0] = Float24(w[2] & 0xFFFFFF);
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
  const uint32_t index = index_reg & 0x7F;
  if (index < 96) {
    float* u = gs ? gState.gs_uniforms[index] : gState.uniforms[index];
    if (f32) {
      for (int i = 0; i < 4; ++i) {
        u[3 - i] = Float32(words[i]);
      }
    } else {
      UnpackFloat24(words, u);
    }
    ++gState.uniform_generation;
  }
  index_reg = (index_reg & ~0x7Fu) | ((index + 1) & 0x7F);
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
  if (id >= kRegCount) {
    Fatal("PICA register out of range", id);
  }
  // The fourth shader unit follows VS uploads until it is dedicated to GS.
  if (id >= kRegVsBoolUniform && id <= kRegVsSwizzleData7 &&
      !(gState.regs[kRegVsComMode] & 1) &&
      !(gState.regs[kRegGeostageConfig] & 3)) {
    Write(id - 0x30, value, mask);
  }
  const uint32_t m = ExpandMask(mask);
  uint32_t& reg = gState.regs[id];
  reg = (reg & ~m) | (value & m);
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
    gState.code[offset++ & 0xFFF] = value;
    ++gState.code_generation;
    return;
  }
  if (id >= kRegVsSwizzleData0 && id <= kRegVsSwizzleData7) {
    uint32_t& offset = gState.regs[kRegVsSwizzleOffset];
    gState.swizzle[offset++ & 0x7F] = value;
    ++gState.code_generation;
    return;
  }
  if (id >= kRegFogLutData0 && id <= kRegFogLutData7) {
    uint32_t& index = gState.regs[kRegFogLutIndex];
    gState.fog_lut[index++ & 0x7F] = value;
    ++gState.fog_generation;
    return;
  }
  if (id >= kRegLightData0 && id <= kRegLightData7) {
    uint32_t& cursor = gState.regs[kRegLightIndex];
    const uint32_t table = (cursor >> 8) & 31;
    if (table >= 24) {
      Fatal("lighting LUT out of range", cursor);
    }
    gState.lighting_lut[table][cursor & 255] = value;
    cursor = (cursor & ~255u) | ((cursor + 1) & 255);
    ++gState.light_generation;
    return;
  }
  if (id == kRegGasData) {
    gState.gas_lut[gState.regs[kRegGasIndex]++ & 15] = value;
    ++gState.gas_generation;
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
    Write(id, value, mask);
    for (uint32_t i = 0; i < extra; ++i) {
      Write(consecutive ? id + 1 + i : id, p[2 + i], mask);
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
