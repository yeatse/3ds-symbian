#pragma once

#include <cstdint>
#include <string>

namespace sm3dl::gpu {

// The light's direction along the two tangents, twice over. The second form is
// for frames that are the shortest rotation of z onto the normal.
inline constexpr char kLightInFrame[] =
    "  vec2 lj = 2.0 * vec2(dot(lT, lL), dot(cross(lN, lT), lL));\n";
inline constexpr char kLightInShortestFrame[] =
    "  vec2 lj = 2.0 * (lL.xy - lN.xy * ((dot(lN, lL) + lL.z) / max(1.0 + lN.z, 0.001)));\n";

// How the vertex shader evaluates a material with a single plain light. The
// phone cannot afford lighting per pixel, so a normal map only shades the
// diffuse term. Zero bits for materials that need the general path.
struct LightPlan {
  enum : std::uint32_t {
    kFast = 1u << 5,
    kDirectional = 1u << 7,
    kTwoSided = 1u << 8,
    kFactor0 = 1u << 9,  // times min(1, diffuse / |L + V|^2)
    kFactor1 = 1u << 10,
    kArguments = 11,  // three slots of three bits: specular 0, 1 and alpha
    kSigned = 1u << 20,  // three bits: the table covers -1..1
  };
  enum Argument : std::uint32_t { kNone, kNH, kVH, kNV, kLN, kTH };

  std::uint32_t bits = 0;

  bool Has(std::uint32_t mask) const { return bits & mask; }
  std::uint32_t Arg(unsigned slot) const {
    return (bits >> (kArguments + 3 * slot)) & 7;
  }
  bool Signed(unsigned slot) const { return bits & (kSigned << slot); }
  bool Uses(std::uint32_t arg) const {
    return Arg(0) == arg || Arg(1) == arg || Arg(2) == arg;
  }
  bool NeedsHalf() const {
    return Uses(kNH) || Uses(kVH) || Uses(kTH) || Has(kFactor0 | kFactor1);
  }
};

// Channels of the light colors that the texture environment reads.
struct LightUse {
  bool primary = true, primary_alpha = true;
  bool secondary = true, secondary_alpha = true;
};

// Colors, positions and tables are uniforms or live in the light texture, so
// moving lights don't trigger recompilation.
struct LightingKey {
  enum : std::uint32_t { kBlackSpecular0 = 16, kBlackSpecular1 = 32, kBlackDiffuse = 64 };
  std::uint32_t count, config, disable, absolute, selector, scale, order;
  std::uint32_t flags[8];  // light configuration, plus the bits above
};

LightingKey ReadLights(const std::uint32_t* regs);
std::string LightSource(const LightingKey& key);

LightPlan PlanLight(const LightingKey& key, const LightUse& use);
// True if a plan's diffuse term comes from a normal map, read as
// max(dot(vec3(map.rg, 1), lb), 0) in the fragment shader.
bool ShadesNormalMap(const LightingKey& key, LightPlan plan, const LightUse& use);

// Defines `vec3 lp`, `vec3 ls` and `float la`, the primary and secondary color
// and the alpha table, from lN, lT and lW as TranslateVertexShader names them.
// With `bump` it defines `vec3 lb` as well.
// Adds the vertex outputs that takes to `varyings`.
std::string VertexLight(const LightingKey& key, LightPlan plan, const LightUse& use,
                        bool bump, std::uint32_t* varyings);

// A lookup table as a line through five of its points, which a vertex shader
// evaluates without texture units or indexing:
// base + dot(delta, clamp(x * scale + offset, 0, 1)).
struct Spline {
  float scale[4], offset[4], delta[4], base;

  float At(float x) const;
};
// y[i] is the value at x0 + i * dx; 5 <= count <= 256.
Spline FitSpline(const float* y, int count, float x0, float dx);

// Value of a lookup table at `arg`, as the hardware interpolates it.
float LightLut(const std::uint32_t* table, float arg, bool is_signed);
float LightScale(std::uint32_t scale_register, unsigned slot);

}  // namespace sm3dl::gpu
