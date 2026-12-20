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
  static constexpr std::uint32_t kViewIdentity = 1u << 18;
  static constexpr std::uint32_t kUvIdentity = 1u << 19;
  static constexpr std::uint32_t kSparseProjection = 1u << 20;
  static constexpr std::uint32_t kNoDiffuse = 1u << 21;
  static constexpr std::uint32_t kPreblend = 1u << 22;
  static constexpr std::uint32_t kPrefixShift = 23;
  static constexpr std::uint32_t kRigidPalette = 1u << 25;
  std::uint32_t bits = 0;

  std::uint32_t LiveSlots() const { return (bits >> kPrefixShift) & 3; }

  void Specialize(const float (*c)[4], std::uint32_t varyings);
  static std::uint32_t MaskForTexCoords(std::uint32_t decisions,
                                        std::uint32_t coords);
  static SkinDecisions From(const float (*c)[4], std::uint32_t mask = 0x1ffff);
};

struct VertexConstants {
  std::uint8_t source[kFloatUniforms]{};
  std::uint32_t count = 0;
  bool split_skin = false;
  bool preblend = false;
  bool rigid_palette = false;
  std::uint32_t bone_base = 0;
  std::uint32_t bone_rows = 0;
  bool operator==(const VertexConstants&) const = default;
};

std::size_t CountDynamicReads(const std::string& source);

// Bits 0..2 match FragmentTexCoordMask.
inline constexpr std::uint32_t kVaryColor = 1u << 3;
inline constexpr std::uint32_t kVaryLighting = 1u << 4;
inline constexpr std::uint32_t kAllVaryings = 7 | kVaryColor | kVaryLighting;

// Inputs: attribute vec4 v<n> for every set bit of input_mask. Uniforms:
// vec4 c[] (or cb[]/cn[]/cs[] when split_skin is set), vec2 u_depth (scale,
// offset). Varyings: see FragmentVaryings. Fatal on
// unsupported instructions.
std::string TranslateVertexShader(const VertexShaderKey& key,
                                  VertexConstants* constants = nullptr,
                                  VertexPath path = VertexPath::Dynamic,
                                  SkinDecisions skin = {},
                                  std::uint32_t varyings = kAllVaryings);

}  // namespace oot3d::gpu
