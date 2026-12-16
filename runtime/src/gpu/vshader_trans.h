// PICA200 vertex shader bytecode to GLSL ES 1.00. Bool and
// integer uniforms are folded into the generated source, so every loop has a
// constant trip count and every uniform branch is resolved.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace oot3d::gpu {

inline constexpr std::uint32_t kShaderCodeWords = 4096;
inline constexpr std::uint32_t kSwizzleWords = 128;
inline constexpr std::uint32_t kFloatUniforms = 96;
// CmbVShader uMatrixPallet sits at c20..c49 (10 bones * 3 vec4 rows).
inline constexpr std::uint32_t kSkinBoneBase = 20;
inline constexpr std::uint32_t kSkinBoneRows = 30;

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

enum class VertexPath : std::uint32_t { Dynamic, First, Second, Third };

inline VertexPath SelectVertexPath(float selector, float x, float y) {
  return selector == x ? VertexPath::First
                       : selector == y ? VertexPath::Second : VertexPath::Third;
}

// Recognize a uniform-only three-way selector before specializing its IFs.
bool HasVertexSelector(const VertexShaderKey& key);

// Return the bitmask of SkinDecisions bits 0..16 evaluated along path.
std::uint32_t SkinDecisionMask(const VertexShaderKey& key, VertexPath path);

// Only cache decisions, never animation matrices or other continuous values.
struct SkinDecisions {
  std::uint32_t bits = 0;
  static SkinDecisions From(const float (*c)[4]);
};

struct VertexConstants {
  std::uint8_t source[kFloatUniforms]{};
  std::uint32_t count = 0;
  bool split_skin = false;
  std::uint32_t bone_base = 0;
  std::uint32_t bone_rows = 0;
};

std::size_t CountDynamicReads(const std::string& source);

// Inputs: attribute vec4 v<n> for every set bit of input_mask. Uniforms:
// vec4 c[] (or cb[]/cs[] when split_skin is set; cb[] holds bone rows twice), vec2 u_depth (scale,
// offset). Varyings: see kVaryings in the fragment generator. Fatal on
// unsupported instructions.
std::string TranslateVertexShader(const VertexShaderKey& key,
                                  VertexConstants* constants = nullptr,
                                  VertexPath path = VertexPath::Dynamic,
                                  SkinDecisions skin = {});

}  // namespace oot3d::gpu
