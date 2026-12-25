// PICA200 internal register ids (GPUREG_*, 3dbrew) and the state the command
// list walker accumulates.
#pragma once

#include <cstdint>

namespace sm3dl::gpu {

inline constexpr std::uint32_t kRegCount = 0x300;

enum Reg : std::uint32_t {
  kRegFinalize = 0x010,
  kRegCullMode = 0x040,
  kRegViewportWidth = 0x041,
  kRegViewportHeight = 0x043,
  kRegDepthTransform = 0x04C,
  kRegDepthScale = 0x04D,
  kRegDepthOffset = 0x04E,
  kRegOutmapTotal = 0x04F,
  kRegOutmap0 = 0x050,
  kRegScissorMode = 0x065,
  kRegScissorPos = 0x066,
  kRegScissorDim = 0x067,
  kRegViewportXY = 0x068,
  kRegTexUnitConfig = 0x080,
  kRegTexUnit0Param = 0x083,
  kRegLightingEnable0 = 0x08F,
  kRegTexEnvUpdateBuffer = 0x0E0,
  kRegFogColor = 0x0E1,
  kRegFogSlope = 0x0E2,
  kRegFogOffset = 0x0E3,
  kRegGasAttenuation = 0x0E4,
  kRegGasMax = 0x0E5,
  kRegFogLutIndex = 0x0E6,
  kRegFogLutData0 = 0x0E8,
  kRegFogLutData7 = 0x0EF,
  kRegTexEnvBufferColor = 0x0FD,
  kRegColorOperation = 0x100,
  kRegBlendFunc = 0x101,
  kRegLogicOp = 0x102,
  kRegBlendColor = 0x103,
  kRegAlphaTest = 0x104,
  kRegStencilTest = 0x105,
  kRegStencilOp = 0x106,
  kRegDepthColorMask = 0x107,
  kRegColorBufferWrite = 0x113,
  kRegDepthBufferWrite = 0x115,
  kRegDepthBufferFormat = 0x116,
  kRegColorBufferFormat = 0x117,
  kRegDepthBufferLoc = 0x11C,
  kRegColorBufferLoc = 0x11D,
  kRegFramebufferDims = 0x11E,
  kRegGasIndex = 0x123,
  kRegGasData = 0x124,
  kRegLight0 = 0x140,
  kRegLightAmbient = 0x1C0,
  kRegLightCount = 0x1C2,
  kRegLightConfig = 0x1C3,
  kRegLightDisable = 0x1C4,
  kRegLightIndex = 0x1C5,
  kRegLightingEnable1 = 0x1C6,
  kRegLightData0 = 0x1C8,
  kRegLightData7 = 0x1CF,
  kRegLightAbs = 0x1D0,
  kRegLightInput = 0x1D1,
  kRegLightScale = 0x1D2,
  kRegLightOrder = 0x1D9,
  kRegAttribBufferBase = 0x200,
  kRegAttribFormatLow = 0x201,
  kRegAttribFormatHigh = 0x202,
  kRegAttribLoader0 = 0x203,  // 3 words each, 12 loaders
  kRegIndexBuffer = 0x227,
  kRegNumVertices = 0x228,
  kRegGeostageConfig = 0x229,
  kRegVertexOffset = 0x22A,
  kRegDrawArrays = 0x22E,
  kRegDrawElements = 0x22F,
  kRegFixedAttribIndex = 0x232,
  kRegFixedAttribData0 = 0x233,
  kRegFixedAttribData2 = 0x235,
  kRegCmdBufSize0 = 0x238,
  kRegCmdBufAddr0 = 0x23A,
  kRegCmdBufJump0 = 0x23C,
  kRegCmdBufJump1 = 0x23D,
  kRegVsComMode = 0x244,
  kRegGsMisc = 0x252,
  kRegGsInput = 0x289,
  kRegGsEntry = 0x28A,
  kRegGsMapLow = 0x28B,
  kRegGsMapHigh = 0x28C,
  kRegGsMask = 0x28D,
  kRegGsFloatIndex = 0x290,
  kRegGsCodeOffset = 0x29B,
  kRegGsSwizzleOffset = 0x2A5,
  kRegPrimitiveConfig = 0x25E,
  kRegVsBoolUniform = 0x2B0,
  kRegVsIntUniform0 = 0x2B1,
  kRegVsInputCount = 0x2B9,
  kRegVsEntryPoint = 0x2BA,
  kRegVsAttribMapLow = 0x2BB,
  kRegVsAttribMapHigh = 0x2BC,
  kRegVsOutputMask = 0x2BD,
  kRegVsFloatUniformIndex = 0x2C0,
  kRegVsFloatUniformData0 = 0x2C1,
  kRegVsFloatUniformData7 = 0x2C8,
  kRegVsCodeOffset = 0x2CB,
  kRegVsCodeData0 = 0x2CC,
  kRegVsCodeData7 = 0x2D3,
  kRegVsSwizzleOffset = 0x2D5,
  kRegVsSwizzleData0 = 0x2D6,
  kRegVsSwizzleData7 = 0x2DD,
};

// Texture unit register bases: border, dim, param, lod, addr; format below.
inline constexpr std::uint32_t kTexUnitBase[3] = {0x081, 0x091, 0x099};
inline constexpr std::uint32_t kTexUnitFormat[3] = {0x08E, 0x096, 0x09E};

struct PicaState {
  std::uint32_t regs[kRegCount];
  std::uint32_t code[4096];
  std::uint32_t swizzle[128];
  float uniforms[96][4];  // x, y, z, w
  std::uint32_t gs_code[4096];
  std::uint32_t gs_swizzle[128];
  std::uint32_t uniform_versions[96];
  float gs_uniforms[96][4];
  float fixed[16][4];     // default attribute values
  // Vertices written into the command list itself, `immediate_attributes`
  // vec4 each; null for a draw that fetches them from memory.
  const float* immediate;
  std::uint32_t immediate_attributes, immediate_vertices;
  std::uint32_t fog_lut[128];
  std::uint32_t gas_lut[16];
  std::uint32_t lighting_lut[24][256];  // see LoadLightTable
  std::uint64_t light_hash[24][2];      // identifies each half, 0 if unknown
  std::uint32_t light_generation;
  std::uint32_t light_rows[24];
  std::uint32_t light_reg_generation;  // bumped on lighting changes
  std::uint32_t gas_generation;
  std::uint32_t code_generation;     // bumped on program or swizzle changes
  // Sum over the words of `code` and `swizzle`, kept up to date by the writes:
  // the game loads another program many times a frame.
  std::uint32_t code_hash[2];
  std::uint32_t uniform_generation;  // bumped on float uniform changes
  std::uint32_t static_uniform_generation;  // bumped outside the bone palette
  std::uint32_t fog_generation;      // bumped on fog LUT changes
};

const PicaState& State();

// Whole tables are taken over by reference. Brings lighting_lut[table] up to
// date; everything is when RunCommandList returns.
void LoadLightTable(std::uint32_t table);

// float1.7.16 to float.
float Float24(std::uint32_t value);

}  // namespace sm3dl::gpu
