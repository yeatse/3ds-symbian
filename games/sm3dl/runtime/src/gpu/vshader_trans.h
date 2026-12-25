// PICA200 vertex shader bytecode to GLSL ES 1.00. Bool and
// integer uniforms are folded into the generated source, so every loop has a
// constant trip count and every uniform branch is resolved.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "gpu/lighting.h"

namespace sm3dl::gpu {

inline constexpr std::uint32_t kShaderCodeWords = 4096;
inline constexpr std::uint32_t kSwizzleWords = 128;
inline constexpr std::uint32_t kFloatUniforms = 96;
// Skinned programs read the matrices of up to 20 bones here, three rows each.
inline constexpr std::uint32_t kPaletteBase = 25;
inline constexpr std::uint32_t kPaletteRows = 60;
inline bool InBonePalette(std::uint32_t row) { return row - kPaletteBase < kPaletteRows; }

struct VertexShaderKey {
  const std::uint32_t* code;     // kShaderCodeWords
  const std::uint32_t* swizzle;  // kSwizzleWords
  std::uint32_t entry;
  std::uint32_t bools;           // bool uniforms b0-b15
  std::uint32_t ints[4];         // integer uniforms i0-i3, x | y << 8 | z << 16
  std::uint32_t output_mask;     // VS output registers written to the rasterizer
  std::uint32_t outmap[7];       // SH_OUTMAP_O0-O6, one semantic byte per component
  std::uint32_t fixed_mask;      // of those, declared as uniforms
  std::uint32_t input_mask;      // input registers fed by attributes
};

struct VertexConstants {
  // Guest row behind each row of the GLSL array; from kFloatUniforms on, the
  // rows of the program's DerivedRows, identified by `derived`.
  std::uint8_t source[kFloatUniforms]{};
  std::uint64_t derived = 0;
  std::uint32_t count = 0;
  bool operator==(const VertexConstants&) const = default;
};

std::size_t CountDynamicReads(const std::string& source);

// The 808's driver refuses to link a vertex shader with more relative vec4
// reads, whether or not they can all execute.
inline constexpr std::uint32_t kMaxDynamicReads = 15;
// Beyond these the program links and its first draw fails: reads that are not
// all in dot products, and rows read once for several uses.
inline constexpr std::uint32_t kMaxMixedReads = 13;
inline constexpr std::uint32_t kMaxSharedReads = 3;

// Bits 0..2 match FragmentTexCoordMask.
inline constexpr std::uint32_t kVaryColor = 1u << 3;
inline constexpr std::uint32_t kVaryNormal = 1u << 4;
inline constexpr std::uint32_t kVaryView = 1u << 5;
inline constexpr std::uint32_t kVaryTangent = 1u << 6;
inline constexpr std::uint32_t kAllVaryings =
    7 | kVaryColor | kVaryNormal | kVaryView | kVaryTangent;

// What a material adds to the end of the vertex shader. `varyings` lists the
// program outputs it needs: texture coordinates go to v_tc0 and v_tc12, the
// others to locals that `body` reads: vec4 cl (color in [0, 1]), vec3 lN and lT
// (normal and tangent, the first two axes with vec4 lq), vec3 lW (view vector).
struct VertexTail {
  std::uint32_t varyings = 0;
  std::string declarations, body;
  LightPlan light;
};

// Inputs: attribute vec4 v<n> for every set bit of input_mask, or uniform vec4
// v<n> if it is in fixed_mask too. With a fixed_mask only the inputs the
// program reads are declared. Uniforms:
// vec4 c[], vec2 u_depth (scale, offset). Fatal on unsupported instructions.
std::string TranslateVertexShader(const VertexShaderKey& key,
                                  VertexConstants* constants = nullptr,
                                  const VertexTail& tail = {kAllVaryings, {}, {}, {}});

}  // namespace sm3dl::gpu
