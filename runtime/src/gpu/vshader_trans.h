// PICA200 vertex shader bytecode to GLSL ES 1.00 (SPEC 2.4). Bool and
// integer uniforms are folded into the generated source, so every loop has a
// constant trip count and every uniform branch is resolved.
#pragma once

#include <cstdint>
#include <string>

namespace oot3d::gpu {

inline constexpr std::uint32_t kShaderCodeWords = 4096;
inline constexpr std::uint32_t kSwizzleWords = 128;
inline constexpr std::uint32_t kFloatUniforms = 96;

struct VertexShaderKey {
  const std::uint32_t* code;     // kShaderCodeWords
  const std::uint32_t* swizzle;  // kSwizzleWords
  std::uint32_t entry;
  std::uint32_t bools;           // bool uniforms b0-b15
  std::uint32_t ints[4];         // integer uniforms i0-i3, x | y << 8 | z << 16
  std::uint32_t output_mask;     // VS output registers written to the rasterizer
  std::uint32_t outmap[7];       // SH_OUTMAP_O0-O6, one semantic byte per component
  std::uint32_t input_mask;      // input registers fed by attributes
};

// Inputs: attribute vec4 v<n> for every set bit of input_mask. Uniforms:
// vec4 c[96], vec2 u_depth (scale, offset). Varyings: see kVaryings in the
// fragment generator. Fatal on unsupported instructions.
std::string TranslateVertexShader(const VertexShaderKey& key);

}  // namespace oot3d::gpu
