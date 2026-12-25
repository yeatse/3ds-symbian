// PICA200 fragment pipeline (6 TEV stages, alpha test) to GLSL ES 1.00.
#pragma once

#include <cstdint>
#include <string>

#include "gpu/lighting.h"
#include "gpu/vshader_trans.h"

namespace sm3dl::gpu {

// The register state a fragment shader depends on; constants that change per
// draw (TEV constant colors, buffer color, alpha reference) are uniforms.
struct FragmentKey {
  std::uint32_t stage[6][4];  // source, operand, combiner, scale
  std::uint32_t buffer_update;  // TEXENV_UPDATE_BUFFER bits 8-15
  std::uint32_t alpha_func;     // 1 (always) when the test is off
  std::uint32_t texture_config;  // TEXUNIT_CONFIG bits 0-2 and 13
  std::uint32_t tex0_type;       // TEXUNIT0_PARAM bits 28-30
  LightingKey lights;
  std::uint32_t border;          // bit 2u: unit u clamps s to border, 2u + 1: t
  std::uint32_t fog;             // mode, density source and depth flip

  bool operator==(const FragmentKey& other) const;
};

FragmentKey MakeFragmentKey(const std::uint32_t* regs);

// For a canonical key from MakeFragmentKey, bit j (0..2) is set when the fragment shader actually samples v_tc0 /
// v_tc12.xy / v_tc12.zw for texcoord unit j.
std::uint32_t FragmentTexCoordMask(const FragmentKey& key);

std::uint32_t HashFragmentKey(const FragmentKey& key);

// The fragment shader of a material and, in `tail`, its share of the vertex
// shader. Uniforms of the two: vec4 u_const[6], vec4 u_buffer_color, float
// u_alpha_ref, vec4 u_border[3], sampler2D u_tex0-u_tex2, vec3 u_fog_color,
// vec4 u_fogt[3] and float u_fogb (the fog Spline), and those of the lighting.
std::string GenerateFragmentShader(const FragmentKey& key, VertexTail* tail);

// Value of u_alpha_ref for an alpha test function and its 8-bit reference.
float AlphaReference(std::uint32_t func, std::uint32_t reference);

}  // namespace sm3dl::gpu
