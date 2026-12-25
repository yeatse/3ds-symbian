#include <cassert>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>

#include <cmath>

#include "gpu/dirty_pages.h"
#include "gpu/draw_specialization.h"
#include "gpu/etc1.h"
#include "gpu/geometry.h"
#include "gpu/gpu.h"
#include "gpu/lookup.h"
#include "gpu/position_bound.h"
#include "gpu/program_hash.h"
#include "gpu/tev_shader_gen.h"
#include "gpu/texture_hash.h"
#include "gpu/vertex_cache.h"
#include "gpu/vshader_trans.h"

namespace oot3d {
[[noreturn]] void Fatal(const char*, std::uint32_t) {
  std::abort();
}
}  // namespace oot3d

using namespace oot3d::gpu;

namespace oot3d::gpu {
std::uint32_t cmd[130]{};

std::uint8_t* GuestPointer(std::uint32_t addr, std::uint32_t size) {
  assert(addr + size <= sizeof(cmd));
  return reinterpret_cast<std::uint8_t*>(cmd) + addr;
}

std::uint8_t* PhysicalPointer(std::uint32_t, std::uint32_t) {
  std::abort();
}

void Draw(const PicaState&, bool) {
  std::abort();
}

}  // namespace oot3d::gpu

void Uploads() {
  auto write = [](std::uint32_t id, std::uint32_t word) {
    cmd[0] = word;
    cmd[1] = (15u << 16) | id;
    RunCommandList(0, 8);
  };
  write(kRegLightIndex, 0x17ff);
  write(kRegLightData0, 0x1234);
  write(kRegLightData7, 0xabcd);
  assert(State().lighting_lut[23][255] == 0x1234);
  assert(State().lighting_lut[23][0] == 0xabcd);
  const auto generation = State().light_generation;
  const auto row = State().light_rows[23];
  write(kRegLightIndex, 0x17ff);
  write(kRegLightData0, 0x1234);
  assert(State().light_generation == generation);
  assert(State().regs[kRegLightIndex] == 0x1700);
  write(kRegLightData0, 0xabce);
  assert(State().light_rows[23] == row + 1);
  assert(State().light_rows[22] == 0);
  write(kRegFogLutIndex, 127);
  write(kRegFogLutData0, 12);
  const auto fog = State().fog_generation;
  write(kRegFogLutIndex, 127);
  write(kRegFogLutData0, 12);
  assert(State().fog_generation == fog);
  write(kRegFogLutData0, 13);
  assert(State().fog_generation == fog + 1 && State().fog_lut[0] == 13);
  write(kRegFogLutIndex, 0x180);
  cmd[0] = 1000;
  cmd[1] = (127u << 20) | (15u << 16) | kRegFogLutData0;
  for (unsigned i = 1; i < 128; ++i) {
    cmd[i + 1] = 1000 + i;
  }
  RunCommandList(0, 520);
  const auto full = State().fog_generation;
  assert(full == fog + 129);
  assert(State().regs[kRegFogLutIndex] == 0x200);
  for (unsigned i = 0; i < 128; ++i) {
    assert(State().fog_lut[i] == 1000 + i);
  }
  RunCommandList(0, 520);
  assert(State().fog_generation == full);
  cmd[0] = 99;
  cmd[128] = 98;
  RunCommandList(0, 520);
  assert(State().fog_generation == full + 2);
  assert(State().regs[kRegFogLutIndex] == 0x300);
  assert(State().regs[kRegFogLutData0] == 98);
  assert(State().fog_lut[0] == 99 && State().fog_lut[127] == 98);
  cmd[0] = 0x37f;
  cmd[1] = (15u << 16) | kRegFogLutIndex;
  RunCommandList(0, 8);
  cmd[0] = 97;
  cmd[1] = (127u << 20) | (15u << 16) | kRegFogLutData0;
  RunCommandList(0, 520);
  assert(State().fog_lut[127] == 97 && State().fog_lut[0] == 1001);
  assert(State().regs[kRegFogLutIndex] == 0x3ff);

  write(kRegFixedAttribIndex, 5);
  write(kRegFixedAttribData0, 1);
  cmd[0] = 0x1232;
  cmd[1] = (1u << 31) | (3u << 20) | (15u << 16) | kRegFixedAttribIndex;
  cmd[2] = 0x3f000000;
  cmd[3] = 0;
  cmd[4] = 0x400000;
  RunCommandList(0, 24);
  assert(State().regs[kRegFixedAttribIndex] == 0x1233);
  assert(State().regs[kRegFixedAttribData2] == cmd[4]);
  assert(State().fixed[2][0] == 2 && State().fixed[2][3] == 1);
  write(kRegFixedAttribData0, 0);
  write(kRegFixedAttribData0, 0);
  assert(State().regs[kRegFixedAttribIndex] == 0x1233);
  write(kRegFixedAttribData0, 0x3f0000);
  assert(State().fixed[3][0] == 1);
  write(kRegGasIndex, 15);
  write(kRegGasData, 3);
  write(kRegGasData, 4);
  assert(State().gas_lut[15] == 3 && State().gas_lut[0] == 4);
  write(kRegVsCodeOffset, 3);
  write(kRegVsCodeData0, 42);
  assert(State().gs_code[3] == 42 && State().code[3] == 42);
  const auto code = State().code_generation;
  write(kRegVsCodeOffset, 3);
  write(kRegVsCodeData0, 42);
  assert(State().code_generation == code);
  assert(State().regs[kRegVsCodeOffset] == 4);

  // Code and swizzle bursts wrap independently on the two shader units.
  write(kRegVsCodeOffset, 4095);
  write(kRegGsCodeOffset, 7);
  cmd[0] = 11;
  cmd[1] = (2u << 20) | (15u << 16) | kRegVsCodeData7;
  cmd[2] = 12;
  cmd[3] = 13;
  RunCommandList(0, 16);
  assert(State().code[4095] == 11 && State().code[0] == 12 && State().code[1] == 13);
  assert(State().gs_code[7] == 11 && State().gs_code[9] == 13);
  assert(State().regs[kRegVsCodeOffset] == 4098 && State().regs[kRegGsCodeOffset] == 10);
  assert(State().code_generation == code + 3);
  write(kRegVsSwizzleOffset, 127);
  cmd[0] = 14;
  cmd[1] = (2u << 20) | (15u << 16) | kRegVsSwizzleData0;
  RunCommandList(0, 16);
  assert(State().swizzle[127] == 14 && State().gs_swizzle[0] == 12);
  cmd[1] = (1u << 31) | (2u << 20) | (15u << 16) | kRegAttribBufferBase;
  RunCommandList(0, 16);
  assert(State().regs[kRegAttribFormatHigh] == 13);
  cmd[0] = 0xabcdef00;
  cmd[1] = (14u << 16) | kRegAttribFormatHigh;
  RunCommandList(0, 8);
  assert(State().regs[kRegAttribFormatHigh] == 0xabcdef0d);

  // Mirrored VS/GS upload, split inside the first and last vectors.
  write(kRegVsFloatUniformIndex, 0x80000006);
  write(kRegVsFloatUniformData0, 0x3f800000);
  cmd[0] = 0x40000000;
  cmd[1] = (9u << 20) | (15u << 16) | kRegVsFloatUniformData0;
  for (int i = 2; i <= 10; ++i) cmd[i] = 0x40400000;
  RunCommandList(0, 48);
  write(kRegVsFloatUniformData0, 0x40800000);
  assert(State().uniforms[6][3] == 1 && State().gs_uniforms[6][2] == 2);
  assert(State().uniforms[7][1] == 3 && State().gs_uniforms[7][0] == 3);
  assert(State().uniforms[8][0] == 4 && State().gs_uniforms[8][0] == 4);
  assert(State().regs[kRegGsFloatIndex] == 0x80000009);
  write(kRegVsComMode, 1);
  write(kRegGsCodeOffset, 3);
  write(kRegGsCodeOffset + 1, 7);
  assert(State().gs_code[3] == 7 && State().code[3] == 42);
  write(kRegGsFloatIndex, 0x80000001);
  for (unsigned i = 0; i < 4; ++i) {
    write(kRegGsFloatIndex + 1, i << 23 | 0x3c000000);
  }
  assert(State().gs_uniforms[1][0] == 0.0625f);
  assert(State().uniforms[1][0] == 0.f);
}

void Geometry() {
  PicaState state{};
  state.regs[kRegVsOutputMask] = 1;
  state.regs[kRegGsMask] = 1;
  state.regs[kRegGsInput] = 2;
  state.regs[kRegGsMapLow] = 0x210;
  state.code[0] = 0x4c000000;
  state.code[1] = 0x88000000;
  state.swizzle[0] = state.gs_swizzle[0] = 0x36f;
  for (unsigned i = 0; i < 3; ++i) {
    state.gs_code[i * 3] = 0x4c000000 | (i << 12);
    state.gs_code[i * 3 + 1] =
        (0x2bu << 26) | (i << 24) | (i == 2 ? 0xc00000 : 0);
    state.gs_code[i * 3 + 2] = (0x2au << 26);
  }
  state.gs_code[9] = 0x88000000;
  std::uint8_t coords[] = {4, 5, 6, 7, 8, 9};
  Attribute attrs[16]{};
  attrs[0] = {coords, 2, 1, 2};
  std::vector<Emitted> out;
  ExpandGeometry(state, attrs, nullptr, false, 0, 3, out);
  assert(out.size() == 3);
  assert(out[0].output[0].v[0] == 6 && out[1].output[0].v[1] == 5 &&
         out[2].output[0].v[3] == 1);
  std::uint8_t indices[] = {2, 0, 1, 0, 0, 0};
  ExpandGeometry(state, attrs, indices, true, 0, 3, out);
  assert(out.size() == 3 && out[2].output[0].v[1] == 5);

  // RCP r0, v0.x followed by MUL o0, v0, r0.
  state.code[0] = (14u << 26) | (16u << 21);
  state.code[1] = (8u << 26) | (16u << 7) | 1;
  state.code[2] = 0x88000000;
  state.swizzle[1] = 0x36f | (0x1bu << 14);
  float points[3][4] = {{-0.f, 0, 0, 0}, {2, 4, 0, 1}, {0, 0, 0, 0}};
  attrs[0] = {reinterpret_cast<const std::uint8_t*>(points), 16, 3, 4};
  ExpandGeometry(state, attrs, nullptr, false, 0, 3, out);
  assert(out.size() == 3 && out[0].output[0].v[1] == 2);
  assert(out[1].output[0].v[0] == 0 && out[2].output[0].v[0] == 0);
  VertexShaderKey key{};
  key.code = state.code;
  key.swizzle = state.swizzle;
  key.output_mask = key.input_mask = 1;
  key.outmap[0] = 0x03020100;
  const auto shader = TranslateVertexShader(key);
  assert(shader.find("picaMul(") != std::string::npos);
  std::ofstream("zero_product.vert") << shader;
  VertexConstants constants;
  state.code[0] = 0x4c000000 | (127u << 12);
  state.code[1] = 0x4c000000 | (34u << 12);
  const auto packed = TranslateVertexShader(key, &constants);
  assert(constants.count == 2 && constants.source[0] == 95 && constants.source[1] == 2);
  assert(packed.find("uniform vec4 c[2]") != std::string::npos);
  assert(packed.find("c[95]") == std::string::npos);
  state.code[1] |= 1u << 19;
  const auto relative = TranslateVertexShader(key, &constants);
  assert(constants.count == 96 && constants.source[95] == 95);
  assert(relative == TranslateVertexShader(key));

  assert(SelectVertexPath(0, 0, 0) == VertexPath::First);
  assert(SelectVertexPath(1, 0, 1) == VertexPath::Second);
  assert(SelectVertexPath(2, 0, 1) == VertexPath::Third);
  // Two nested IFs each choose a MOV from a distinct uniform.
  state.code[0] = (0x28u << 26) | (1u << 25) | (2u << 22) | (2u << 10) | 3;
  state.code[1] = 0x4c000000 | (32u << 12);
  state.code[2] = (0x28u << 26) | (1u << 24) | (3u << 22) | (4u << 10) | 1;
  state.code[3] = 0x4c000000 | (33u << 12);
  state.code[4] = 0x4c000000 | (34u << 12);
  state.code[5] = 0x88000000;
  for (int i = 0; i < 3; ++i) {
    const auto path = SelectVertexPath(i, 0, 1);
    const auto variant = TranslateVertexShader(key, &constants, path);
    assert(constants.count == 1 && constants.source[0] == i);
    assert(variant.find("if (cc.") == std::string::npos);
  }
  TranslateVertexShader(key, &constants);
  assert(constants.count == 3);
  for (int i = 5; i >= 0; --i) state.code[i + 2] = state.code[i];
  state.code[0] = (0x13u << 26) | (16u << 21) | (121u << 12) | 2;
  state.code[1] = (0x2eu << 26) | (125u << 12) | (16u << 7) | 3;
  state.code[2] += 2u << 10;
  state.code[4] += 2u << 10;
  state.swizzle[2] = 12 | (255u << 5);
  state.swizzle[3] = (0x15u << 5) | (0x15u << 14);
  assert(HasVertexSelector(key));
  float controls[96][4]{};
  const auto initial = SkinDecisions::From(controls);
  controls[20][0] = 5;
  assert(SkinDecisions::From(controls).bits == initial.bits);
  controls[92][3] = -1;
  assert((SkinDecisions::From(controls).bits ^ initial.bits) == 3);
  controls[92][3] = 0;
  controls[83][3] = 1;
  assert((SkinDecisions::From(controls).bits ^ initial.bits) == 8);
  state.swizzle[3] ^= 1u << 13;
  assert(!HasVertexSelector(key));
  state.swizzle[3] ^= 1u << 13;
  state.code[1] |= 1u << 19;
  assert(!HasVertexSelector(key));
  state.code[1] ^= 1u << 19;
  state.code[4] ^= 1u << 24;
  assert(!HasVertexSelector(key));
}

static std::size_t CountStr(const std::string& hay, const std::string& needle) {
  std::size_t count = 0;
  for (std::size_t pos = 0; (pos = hay.find(needle, pos)) != std::string::npos;
       pos += needle.size()) {
    ++count;
  }
  return count;
}

static void BoneRows() {
  using namespace oot3d::gpu;
  std::uint32_t code[64]{}, swizzle[16]{};
  VertexShaderKey key{};
  key.code = code;
  key.swizzle = swizzle;
  key.input_mask = 0xc1;  // v0, v6, v7
  key.output_mask = 1;    // o0
  key.outmap[0] = 0x03020100;

  // Swizzles:
  // 0: r1.xy = c93.w * v6.<lane>
  // 1: r1.w  = c94.w * v7.<lane>
  // 2: a0.xy = int(r1.xy)
  // 3..5: r3.<x/y/z> = dot(c[20..22 + a0.x], r15), r4.<x/y/z> = dot(..., r14)
  // 6..9: v6/v7 lanes y, z, w -> swiz 6=xxxx(0), 7=yyyy(0x55), 8=zzzz(0xaa), 9=wwww(0xff)
  // 10: MAD xyzw = .wwww * .xyzw + .xyzw
  // 11: xyzw = .xyzw * .xyzw
  // 12: w = .xxxx * .xxxx (used for r0.w = inversesqrt(r0.x))
  // 13: xyzw = .xyzw * .wwww (used for r11 = picaMul(r11, r0.w))
  // 14: xyzw = .xyzw * .xxxx (used for CMP r0)
  swizzle[0] = 12 | (255u << 5);
  swizzle[1] = 1 | (255u << 5);
  swizzle[2] = 12 | (0x15u << 5);
  for (unsigned row = 0; row < 3; ++row) {
    swizzle[3 + row] = (8u >> row) | (0x1bu << 5) | (0x1bu << 14);
  }
  const std::uint32_t lane_sel[4] = {0x00u, 0x55u, 0xaau, 0xffu};
  for (int l = 0; l < 4; ++l) {
    swizzle[6 + l] = 12 | (255u << 5) | (lane_sel[l] << 14);
  }
  swizzle[10] = 15 | (0xffu << 5) | (0x1bu << 14) | (0x1bu << 23);
  swizzle[11] = 15 | (0x1bu << 5) | (0x1bu << 14);
  swizzle[12] = 1 | (0x00u << 5);
  swizzle[13] = 15 | (0x1bu << 5) | (0xffu << 14);
  swizzle[14] = 15 | (0x1bu << 5);

  auto emit_bone = [&](int pc, int lane, bool with_acc) {
    const std::uint32_t s_v6 = (lane == 0) ? 0u : static_cast<std::uint32_t>(6 + lane);
    const std::uint32_t s_v7 =
        1u | (255u << 5);  // keep v7.wwww in swiz0/1 unless using lane_sel:
    (void)s_v7;
    if (lane == 0) {
      code[pc++] = (8u << 26) | (17u << 21) | (125u << 12) | (6u << 7) | 0;
      code[pc++] = (8u << 26) | (17u << 21) | (126u << 12) | (7u << 7) | 1;
    } else {
      // Reuse swizzle[6+lane] for v6.<lane>, and overwrite swiz[15] for v7.<lane>?
      // Simpler: use mask xyzw on 6+lane? No, block matcher checks literal
      // r1.xy = (picaMul((c[93].wwww), (v6.<splat>))).xy; and .w on r1.w!
      swizzle[15] = 1 | (255u << 5) | (lane_sel[lane] << 14);
      code[pc++] = (8u << 26) | (17u << 21) | (125u << 12) | (6u << 7) | s_v6;
      code[pc++] = (8u << 26) | (17u << 21) | (126u << 12) | (7u << 7) | 15;
    }
    code[pc++] = (0x12u << 26) | (17u << 12) | 2;
    for (unsigned j = 0; j < 6; ++j) {
      const unsigned row = j % 3, normal = j / 3;
      code[pc++] = ((2 - normal) << 26) | ((19 + normal) << 21) |
                   ((1 + normal) << 19) | ((52 + row) << 12) |
                   ((31 - normal) << 7) | (3 + row);
    }
    if (with_acc) {
      code[pc++] = (0x38u << 26) | (24u << 24) | (17u << 17) | (19u << 10) |
                   (24u << 5) | 10;
      code[pc++] = (0x38u << 26) | (27u << 24) | (17u << 17) | (20u << 10) |
                   (27u << 5) | 10;
    }
    return pc;
  };

  VertexConstants constants;
  auto translate = [&] {
    return TranslateVertexShader(key, &constants, VertexPath::Dynamic, {1});
  };

  // 1. Two bones (12 reads): keeps legacy c[96] inline path.
  int pc = emit_bone(0, 0, false);
  pc = emit_bone(pc, 0, false);
  code[pc] = 0x88000000;
  const auto two_bone = translate();
  assert(!constants.split_skin);
  assert(constants.count == 96);
  assert(two_bone.find("cb[") == std::string::npos);
  assert(two_bone.find("cn[") == std::string::npos);
  assert(two_bone.find("uniform vec4 c[96];") != std::string::npos);

  // Only draws with a proven palette may rebase dynamic offsets. Both
  // consumers keep independent loads from one compact vec4 array.
  pc = emit_bone(0, 0, false);
  code[pc] = 0x88000000;
  const SkinDecisions rigid{SkinDecisions::kRigidPalette};
  assert(!rigid.LiveSlots());
  auto rigid_shader = [&] {
    return TranslateVertexShader(key, &constants, VertexPath::Dynamic, rigid);
  };
  const auto palette = rigid_shader();
  assert(constants.rigid_palette && !constants.split_skin);
  assert(constants.count == 32 && constants.source[0] == 93 &&
         constants.source[1] == 94);
  for (unsigned i = 0; i < kSkinBoneRows; ++i) {
    assert(constants.source[2 + i] == kSkinBoneBase + i);
  }
  assert(CountDynamicReads(palette) == 6);
  assert(palette.find("c[2 + a0.x]") != std::string::npos);
  assert(palette.find("c[4 + a0.y]") != std::string::npos);
  std::ofstream("palette.vert") << palette;
  code[8] += 1u << 12;
  const auto out_of_range = rigid_shader();
  assert(!constants.rigid_palette && constants.count == 96);
  assert(out_of_range.find("c[20 + a0.x]") != std::string::npos);
  assert(out_of_range.find("c[23 + a0.y]") != std::string::npos);
  code[8] -= 1u << 12;
  code[8] += 1u << 19;
  assert(rigid_shader().find("c[22 + aL]") != std::string::npos);
  assert(!constants.rigid_palette && constants.count == 96);

  // 2. Three bones (18 reads, no MAD): splits to cb[30], cn[30], cs[], zero bone0.
  pc = emit_bone(0, 0, false);
  pc = emit_bone(pc, 0, false);
  pc = emit_bone(pc, 0, false);
  code[pc] = 0x88000000;
  const auto three_bone = translate();
  assert(constants.split_skin);
  assert(constants.bone_base == 20 && constants.bone_rows == 30);
  assert(constants.count == 2 && constants.source[0] == 93 &&
         constants.source[1] == 94);
  assert(three_bone.find("uniform vec4 cb[30];") != std::string::npos);
  assert(three_bone.find("uniform vec3 cn[30];") != std::string::npos);
  assert(three_bone.find("uniform vec4 cs[2];") != std::string::npos);
  assert(CountStr(three_bone, "cb[") == 10);  // 1 decl + 9 reads
  assert(CountStr(three_bone, "cn[") == 10);  // 1 decl + 9 reads
  assert(three_bone.find("bone0") == std::string::npos);
  assert(three_bone.find(" + a0.y]") == std::string::npos);
  assert(three_bone.find("c[") == std::string::npos);
  std::ofstream("bone.vert") << three_bone;

  // 3. Three bones with MAD accumulation, inversesqrt/picaMul hazard, and dead cc.
  pc = 0;
  code[pc++] = (0x2eu << 26) | (125u << 12) | (16u << 7) | 14;        // cmp r0 (unread)
  code[pc++] = (8u << 26) | (16u << 21) | (122u << 12) | (0u << 7) | 11;  // mul r0, c90, v0
  pc = emit_bone(pc, 0, true);
  pc = emit_bone(pc, 0, true);
  pc = emit_bone(pc, 0, true);
  code[pc++] = (0x0fu << 26) | (16u << 21) | (16u << 12) | 12;        // rsq r0.w, r0.x
  code[pc++] = (8u << 26) | (27u << 21) | (27u << 12) | (16u << 7) | 13;  // mul r11, r11, r0.w
  code[pc++] = (0x13u << 26) | (0u << 21) | (24u << 12) | 11;         // mov o0, r8
  code[pc++] = 0x88000000;
  const auto three_acc = translate();
  assert(constants.split_skin);
  assert(three_acc.find("r8.x += r1.w * dot(cb[a0.x], r15);") != std::string::npos);
  assert(three_acc.find("r11.x += r1.w * dot(cn[a0.y], r14.xyz);") != std::string::npos);
  assert(three_acc.find("r0.w = inversesqrt((r0.xxxx).x);") != std::string::npos);
  assert(three_acc.find("r11.xyzw = (picaMul((r11.xyzw), (r0.wwww))).xyzw;") !=
         std::string::npos);
  assert(three_acc.find("vec4 picaMul(") != std::string::npos);
  assert(three_acc.find("r0.xyzw = ((cs[") != std::string::npos);  // safe picaMul removed
  assert(three_acc.find("cc.") == std::string::npos);              // unread cc removed
  assert(three_acc.find("void run()") == std::string::npos);       // main() inlined
  assert(three_acc.find("attribute vec4 v0;") != std::string::npos);
  std::ofstream("bone_acc.vert") << three_acc;
  const auto position =
      TranslateVertexShader(key, &constants, VertexPath::Dynamic, {1}, 0);
  assert(constants.split_skin);
  assert(CountStr(position, "dot(cb[") == 9);
  assert(CountStr(position, "r8.x +=") == 3);
  assert(position.find("dot(cn[") == std::string::npos);
  assert(position.find("inversesqrt(") == std::string::npos);
  std::ofstream("bone_position.vert") << position;

  // 4. Four bones with MAD accumulation -> 12 cb[] reads + 3 cn[] dominant-bone normal.
  // Use unique swizzle 5 for v7.yyyy, wait: swiz[5] is already row 2! So put
  // distinct lanes on bones 0..2 as x and bone 3 as w cleanly using swiz[15] for v7.wwww
  // and swiz[9] for v6.wwww.
  pc = emit_bone(0, 0, true);
  pc = emit_bone(pc, 0, true);
  pc = emit_bone(pc, 0, true);
  pc = emit_bone(pc, 3, true);
  code[pc++] = (0x13u << 26) | (0u << 21) | (24u << 12) | 11;  // mov o0, r8
  code[pc++] = 0x88000000;
  const auto four_bone = translate();
  assert(constants.split_skin);
  assert(constants.bone_rows == 30);
  assert(CountStr(four_bone, "cb[") == 13);  // 1 decl + 12 reads
  assert(CountStr(four_bone, "cn[") == 4);   // 1 decl + 3 reads
  assert(four_bone.find("step(bw, v7.y)") != std::string::npos);
  assert(four_bone.find("mix(bi, v6.w, bsel)") != std::string::npos);
  assert(four_bone.find("a0.y = int(cs[") != std::string::npos);
  std::ofstream("bone4.vert") << four_bone;

  // 5. Negative checks: mismatched lane or wrong row rejects split.
  pc = emit_bone(0, 0, false);
  pc = emit_bone(pc, 0, false);
  pc = emit_bone(pc, 0, false);
  code[pc] = 0x88000000;
  swizzle[0] |= 1u << 18;
  assert(!translate().empty() && !constants.split_skin);
  swizzle[0] ^= 1u << 18;
  for (int i : {8, 17, 26}) code[i] += 1u << 12;
  assert(!translate().empty() && !constants.split_skin);
}

static void RigidSpecialization() {
  using namespace oot3d::gpu;
  std::uint32_t code[64]{}, swizzle[16]{};
  VertexShaderKey key{};
  key.code = code;
  key.swizzle = swizzle;
  key.input_mask = 0x17;  // v0, v1, v2 (unused in path 1), v4
  key.output_mask = 1;    // o0
  key.outmap[0] = 0x03020100;

  // Swizzles:
  // 0: xy mask, wwww src1 (c89.ww)
  // 1: xyyy / xyyy (CMP EQ/EQ c93.xy, r0.xy)
  // 2: z mask, wwww src1 (c86.z = wait: c80/83/86.w -> dest mask x=8, y=4, z=2)
  // 3: x mask, wwww src1 (r2.x = c80.w)
  // 4: y mask, wwww src1 (r2.y = c83.w)
  // 5: z mask, wwww src1 (r2.z = c86.w)
  // 6: yyyy / xyyy (CMP EQ/EQ c93.yy, r2.xy)
  // 7: yyyy / zzzz (CMP EQ/EQ c93.yy, r2.zz)
  // 8: xyzw mask, xyzw / xyzw
  // 9: x mask, xxxx (RSQ / 1.0 /)
  // 10: xyzw mask, xyzw / xxxx (MUL by r5.xxxx)
  // 11: xy mask, xxxx (MOV r0/r1.xy, cN.xx)
  // 12: xyzw mask, xxxx / xxxx
  swizzle[0] = 12 | (0xffu << 5);
  swizzle[1] = (0x15u << 5) | (0x15u << 14);
  swizzle[3] = 8 | (0xffu << 5);
  swizzle[4] = 4 | (0xffu << 5);
  swizzle[5] = 2 | (0xffu << 5);
  swizzle[6] = (0x55u << 5) | (0x15u << 14);
  swizzle[7] = (0x55u << 5) | (0xaau << 14);
  swizzle[8] = 15 | (0x1bu << 5) | (0x1bu << 14);
  swizzle[9] = 8 | (0x00u << 5);
  swizzle[10] = 15 | (0x1bu << 5) | (0x00u << 14);
  swizzle[11] = 12 | (0x00u << 5);
  swizzle[12] = 15 | (0x00u << 5) | (0x00u << 14);

  int pc = 0;
  // Leading 3-way selector matching HasVertexSelector().
  code[pc++] = (0x13u << 26) | (16u << 21) | ((32u + 89) << 12) | 0;  // 0: MOV r0.xy, c89.ww
  code[pc++] = (0x2eu << 26) | ((32u + 93) << 12) | (16u << 7) | 1;   // 1: CMP c93.xy, r0.xy
  code[pc++] = (0x28u << 26) | (1u << 25) | (2u << 22) | (4u << 10) | 3;  // 2: IFC cc.x -> 4, else 3
  code[pc++] = 0x21u << 26;                                               // 3: NOP (path 1)
  code[pc++] = (0x28u << 26) | (1u << 24) | (3u << 22) | (6u << 10) | 1;  // 4: inner IFC
  code[pc++] = (0x13u << 26) | (0u << 21) | (2u << 12) | 8;               // 5: MOV o0, v2 (other path)
  code[pc++] = (0x13u << 26) | (17u << 21) | (2u << 12) | 8;              // 6: MOV r1, v2 (else)

  // Path 1 body: 3 light checks (c80/83/86.w) across two intervening IFCs.
  code[pc++] = (0x13u << 26) | (18u << 21) | ((32u + 80) << 12) | 3;  // 7: MOV r2.x, c80.w
  code[pc++] = (0x13u << 26) | (18u << 21) | ((32u + 83) << 12) | 4;  // 8: MOV r2.y, c83.w
  code[pc++] = (0x13u << 26) | (18u << 21) | ((32u + 86) << 12) | 5;  // 9: MOV r2.z, c86.w
  code[pc++] = (0x2eu << 26) | ((32u + 93) << 12) | (18u << 7) | 6;   // 10: CMP c93.yy, r2.xy
  code[pc++] = (0x28u << 26) | (1u << 25) | (2u << 22) | (13u << 10) | 0;  // 11: IFC cc.x -> 13
  code[pc++] = (0x08u << 26) | (20u << 21) | (0u << 12) | (1u << 7) | 8;   // 12: MUL r4, v0, v1
  code[pc++] = (0x28u << 26) | (1u << 24) | (3u << 22) | (15u << 10) | 0;  // 13: IFC cc.y -> 15
  code[pc++] = (0x08u << 26) | (20u << 21) | (20u << 12) | (1u << 7) | 8;  // 14: MUL r4, r4, v1
  code[pc++] = (0x2eu << 26) | ((32u + 93) << 12) | (18u << 7) | 7;        // 15: CMP c93.yy, r2.zz
  code[pc++] = (0x28u << 26) | (1u << 25) | (2u << 22) | (18u << 10) | 0;  // 16: IFC cc.x -> 18
  code[pc++] = (0x08u << 26) | (20u << 21) | (20u << 12) | (4u << 7) | 8;  // 17: MUL r4, r4, v4

  // Safe MUL then RSQ + hazardous MUL.
  code[pc++] = (0x08u << 26) | (19u << 21) | ((32u + 2) << 12) | (0u << 7) | 8;  // 18: MUL r3, c2, v0
  code[pc++] = (0x0fu << 26) | (21u << 21) | (19u << 12) | 9;                    // 19: RSQ r5.x, r3.x
  code[pc++] = (0x08u << 26) | (0u << 21) | (20u << 12) | (21u << 7) | 10;       // 20: MUL o0, r4, r5.x

  // TC0 mode (c92.x) guarding UV-source selector (c89.x).
  code[pc++] = (0x13u << 26) | (16u << 21) | ((32u + 92) << 12) | 11;       // 21: MOV r0.xy, c92.xx
  code[pc++] = (0x2eu << 26) | ((32u + 95) << 12) | (16u << 7) | 1;         // 22: CMP c95.xy, r0.xy
  code[pc++] = (0x28u << 26) | (1u << 22) | (27u << 10) | 0;                // 23: IFC !cc.x && !cc.y -> 27
  code[pc++] = (0x13u << 26) | (17u << 21) | ((32u + 89) << 12) | 11;       // 24: MOV r1.xy, c89.xx
  code[pc++] = (0x2eu << 26) | ((32u + 93) << 12) | (17u << 7) | 1;         // 25: CMP c93.xy, r1.xy
  code[pc++] = (0x28u << 26) | (1u << 25) | (2u << 22) | (27u << 10) | 0;   // 26: dummy
  code[pc++] = 0x88000000;                                                  // 27: END

  assert(HasVertexSelector(key));
  const std::uint32_t mask1 = SkinDecisionMask(key, VertexPath::First);
  // Expect bits 2,3,4 (lights), 5,6 (TC0 mode), 11,12 (TC0 UV); no bone bits 0,1.
  assert(mask1 == ((1u << 2) | (1u << 3) | (1u << 4) | (1u << 5) | (1u << 6) |
                   (1u << 11) | (1u << 12)));
  assert(SkinDecisionMask(key, VertexPath::Second) == mask1);

  float u[96][4]{};
  u[89][3] = 0.f;
  u[93][0] = 0.f;
  u[93][1] = 1.f;
  u[95][0] = 0.f;
  u[95][1] = 1.f;
  u[93][1] = 1.f;
  u[80][3] = 1.f;  // bit 2 on
  u[83][3] = 0.f;  // bit 3 off
  u[86][3] = 1.f;  // bit 4 on
  u[92][0] = 1.f;  // bit 6 on -> TC0 branch skipped
  SkinDecisions skin = SkinDecisions::From(u, mask1);
  assert((skin.bits & (3u << 11)) == 0);
  assert(SkinDecisions::MaskForTexCoords(mask1, 6) == 0x1c);
  assert(SkinDecisions::MaskForTexCoords(mask1, 1) == mask1);
  u[92][0] = 2.f;
  assert((SkinDecisions::From(u, mask1).bits & (3u << 11)) == (1u << 11));
  u[92][0] = 1.f;
  VertexConstants constants;
  const auto rigid = TranslateVertexShader(key, &constants, VertexPath::First, skin);
  assert(!constants.split_skin);
  assert(constants.count < kFloatUniforms);
  assert(rigid.find("if (cc.") == std::string::npos);
  assert(rigid.find("void run()") == std::string::npos);
  assert(rigid.find("cc.") == std::string::npos);
  assert(rigid.find("attribute vec4 v2;") == std::string::npos);
  assert(rigid.find("attribute vec4 v0;") != std::string::npos);
  assert(rigid.find("vec4 a0") == std::string::npos);
  assert(rigid.find("picaMul((r4.xyzw), (r5.xxxx))") != std::string::npos);
  assert(CountStr(rigid, "picaMul(") == 2);  // definition + 1 hazardous call
  std::ofstream("rigid.vert") << rigid;
}

void FragmentCanonicalization() {
  std::uint32_t regs[kRegCount]{};
  // Stage 0 consumes tex0; stage 1 consumes tex1 or tex2.
  regs[0xc0] = 0x00030003;  // kTexture0 in stage 0
  for (std::uint32_t i = 1; i < 6; ++i) {
    const std::uint32_t base = i < 4 ? 0xc0 + 8 * i : 0xf0 + 8 * (i - 4);
    regs[base] = 0x000F000F;  // PassThrough
  }
  regs[kRegTexUnitConfig] = 1u;
  assert(FragmentTexCoordMask(MakeFragmentKey(regs)) == 0x1u);

  // Disabled units yield 0 even if TEV references them.
  regs[kRegTexUnitConfig] = 0u;
  assert(FragmentTexCoordMask(MakeFragmentKey(regs)) == 0x0u);

  // tex0 + tex1 enabled and used.
  regs[kRegTexUnitConfig] = 0x3u;
  regs[0xc8] = 0x00040004;  // kTexture1
  assert(FragmentTexCoordMask(MakeFragmentKey(regs)) == 0x3u);

  // tex0 + tex2 normal (tex2 reads v_tc12.zw).
  regs[kRegTexUnitConfig] = 0x5u;
  regs[0xc8] = 0x00050005;  // kTexture2
  assert(FragmentTexCoordMask(MakeFragmentKey(regs)) == 0x5u);

  // tex0 + tex2 sharing TC1 (bit 13 set -> tex2 reads v_tc12.xy).
  regs[kRegTexUnitConfig] = 0x5u | (1u << 13);
  assert(FragmentTexCoordMask(MakeFragmentKey(regs)) == 0x3u);

  // Dead operands in PassThrough stage 2 must canonicalize identically and not
  // mark tex1 as used.
  regs[kRegTexUnitConfig] = 0x7u | (1u << 13);
  regs[0xc8] = 0x000F000F;
  regs[0xd0] = 0x040F040Fu;  // Replace(Previous) ignores arg1/arg2 (tex1)
  const FragmentKey k1 = MakeFragmentKey(regs);
  assert(FragmentTexCoordMask(k1) == 0x1u);
  regs[0xd0] = 0x000F000Fu;
  regs[kRegTexUnit0Param + 8] = (1u << 12);  // dead border on tex1
  const FragmentKey k2 = MakeFragmentKey(regs);
  assert(k1 == k2);

  // Replace uses only slot 0, including in a stage that changes Previous.
  regs[0xc0] = 0x05430543;
  regs[0xc1] = 0x770ff0;
  regs[kRegTexEnvUpdateBuffer] = 0xff00;
  const auto replace = MakeFragmentKey(regs);
  assert(replace == k2 && FragmentVaryings(replace) == 1);
  const auto simple = GenerateFragmentShader(replace);
  assert(simple.find("c2 = ") == std::string::npos &&
         simple.find("a2 = ") == std::string::npos);
  assert(simple.find("buffer") == std::string::npos &&
         simple.find("tex1") == std::string::npos);

  regs[0xc1] = 0;
  regs[0xc2] = 1 | (4u << 16);
  const auto mix = GenerateFragmentShader(MakeFragmentKey(regs));
  assert(mix.find("c2 = tex1.rgb") != std::string::npos);
  assert(mix.find("c3 = ") == std::string::npos &&
         mix.find("a3 = tex2.a") != std::string::npos);
  std::ofstream("mix.frag") << mix;
  regs[0xc0] = 0x05550043;
  regs[0xc2] = 7 | (4u << 16);
  regs[0xc4] = 1u << 16;
  const auto dot = MakeFragmentKey(regs);
  assert(FragmentTexCoordMask(dot) == 3);
  const auto dot_source = GenerateFragmentShader(dot);
  assert(dot_source.find("a1 = ") == std::string::npos);
  assert(dot_source.find("alpha0 * 2.0") != std::string::npos);
  std::ofstream("dot.frag") << dot_source;

  regs[0xd0] = 0x000d000d;  // delayed buffer, across a pass-through stage
  auto buffered = GenerateFragmentShader(MakeFragmentKey(regs));
  assert(buffered.find("buffer = next_buffer;") <
         buffered.find("next_buffer.rgb = previous.rgb;"));
  assert(CountStr(buffered, "buffer = next_buffer;") == 5);
  assert(buffered.find("c1 = buffer.rgb;") != std::string::npos);
  std::ofstream("buffer.frag") << buffered;
  regs[kRegLightingEnable0] = 1;
  regs[kRegLightConfig] = (1u << 28) | (2u << 22);
  regs[kRegTexUnitConfig] = 4;
  const auto lit = MakeFragmentKey(regs);
  assert(FragmentVaryings(lit) == (kVaryLighting | 4));
  assert(GenerateFragmentShader(lit).find("texture2D(u_tex2") !=
         std::string::npos);
  regs[kRegAlphaTest] = 1;
  assert(FragmentVaryings(MakeFragmentKey(regs)) == 0);
  assert(GenerateFragmentShader(MakeFragmentKey(regs)).find("discard;") !=
         std::string::npos);
}

void Generations() {
  const std::uint32_t l0 = State().light_reg_generation;
  cmd[0] = 0x12345678u;
  cmd[1] = (15u << 16) | kRegLight0;
  RunCommandList(0, 8);
  assert(State().light_reg_generation == l0 + 1);

  // Ensure VsComMode bit 0 is set so burst VS float uniform path runs.
  cmd[0] = 1u;
  cmd[1] = (15u << 16) | kRegVsComMode;
  RunCommandList(0, 8);

  // Float24 upload to c5 (static uniform range): 3 words -> extra = 2.
  cmd[0] = 5u;
  cmd[1] = (15u << 16) | kRegVsFloatUniformIndex;
  RunCommandList(0, 8);
  const auto v5 = State().uniform_versions[5];
  const auto v20 = State().uniform_versions[20];
  const std::uint32_t u0 = State().uniform_generation;
  const std::uint32_t s0 = State().static_uniform_generation;
  const std::uint32_t b0 = State().bone_generation;
  cmd[0] = 0x3F000000u;
  cmd[1] = (2u << 20) | (15u << 16) | kRegVsFloatUniformData0;
  cmd[2] = 0u;
  cmd[3] = 0u;
  cmd[4] = 0u;
  cmd[5] = 0u;
  RunCommandList(0, 24);
  assert(State().uniform_generation == u0 + 1);
  assert(State().static_uniform_generation == s0 + 1);
  assert(State().bone_generation == b0);

  // Rewriting identical bits must still advance the cursor.
  cmd[0] = 5;
  cmd[1] = (15u << 16) | kRegVsFloatUniformIndex;
  RunCommandList(0, 8);
  cmd[0] = 0x3f000000;
  cmd[1] = (2u << 20) | (15u << 16) | kRegVsFloatUniformData0;
  RunCommandList(0, 16);
  assert(State().regs[kRegVsFloatUniformIndex] == 6);
  assert(State().uniform_generation == u0 + 1);

  // Float24 upload to c20 (bone palette range): bumps bone_generation only.
  cmd[0] = 20u;
  cmd[1] = (15u << 16) | kRegVsFloatUniformIndex;
  RunCommandList(0, 8);
  cmd[0] = 0x3F000000u;
  cmd[1] = (2u << 20) | (15u << 16) | kRegVsFloatUniformData0;
  cmd[2] = 0u;
  cmd[3] = 0u;
  cmd[4] = 0u;
  cmd[5] = 0u;
  RunCommandList(0, 24);
  assert(State().uniform_versions[5] == v5 + 1);
  assert(State().uniform_versions[20] == v20 + 1);
  assert(State().uniform_generation == u0 + 2);
  assert(State().static_uniform_generation == s0 + 1);
  assert(State().bone_generation == b0 + 1);
}

void FastUniformsTest() {
  auto write = [](std::uint32_t id, std::uint32_t word) {
    cmd[0] = word;
    cmd[1] = (15u << 16) | id;
    RunCommandList(0, 8);
  };
  write(kRegVsComMode, 0);
  write(kRegGeostageConfig, 0);
  // Reset c0..c31 and c94..c95 to deterministic baseline values.
  write(kRegVsFloatUniformIndex, 0);
  for (int v = 0; v < 32; ++v) {
    cmd[0] = 0;
    cmd[1] = (2u << 20) | (15u << 16) | kRegVsFloatUniformData0;
    cmd[2] = 0;
    cmd[3] = 0;
    RunCommandList(0, 16);
  }
  write(kRegVsFloatUniformIndex, 94);
  for (int v = 0; v < 2; ++v) {
    cmd[0] = 0;
    cmd[1] = (2u << 20) | (15u << 16) | kRegVsFloatUniformData0;
    cmd[2] = 0;
    cmd[3] = 0;
    RunCommandList(0, 16);
  }

  const std::uint32_t base_u = State().uniform_generation;
  const std::uint32_t base_s = State().static_uniform_generation;
  const std::uint32_t base_b = State().bone_generation;
  std::uint32_t base_ver[96];
  std::memcpy(base_ver, State().uniform_versions, sizeof(base_ver));

  // 1. Mirrored float24 burst (c10..c11 static, c20 bone) + lazy flush.
  write(kRegVsFloatUniformIndex, 10);
  cmd[0] = 0x3f8000u << 8;
  cmd[1] = (5u << 20) | (15u << 16) | kRegVsFloatUniformData0;
  cmd[2] = 0x400000u << 16;
  cmd[3] = 0x404000u;
  cmd[4] = 0x408000u << 8;
  cmd[5] = 0x40a000u << 16;
  cmd[6] = 0x40c000u;
  RunCommandList(0, 32);
  write(kRegVsFloatUniformIndex, 20);
  cmd[0] = 0x3f0000u << 8;
  cmd[1] = (2u << 20) | (15u << 16) | kRegVsFloatUniformData0;
  cmd[2] = 0;
  cmd[3] = 1;
  RunCommandList(0, 16);
  assert(State().regs[kRegGsFloatIndex] == 21);

  // 2. Pending mirror flushed cleanly on kRegVsComMode = 1 break.
  write(kRegVsFloatUniformIndex, 12);
  cmd[0] = 0x3f8000u << 8;
  cmd[1] = (2u << 20) | (15u << 16) | kRegVsFloatUniformData0;
  cmd[2] = 0;
  cmd[3] = 0x3f8000u;
  RunCommandList(0, 16);
  write(kRegVsComMode, 1);
  write(kRegVsFloatUniformIndex, 12);
  cmd[0] = 0x410000u << 8;
  cmd[1] = (2u << 20) | (15u << 16) | kRegVsFloatUniformData0;
  cmd[2] = 0;
  cmd[3] = 0x412000u;
  RunCommandList(0, 16);

  // 3. Pending mirror flushed on fast consecutive kRegGeostageConfig write.
  write(kRegVsComMode, 0);
  write(kRegGeostageConfig, 0);
  write(kRegVsFloatUniformIndex, 13);
  cmd[0] = 0x3fc000u << 8;
  cmd[1] = (2u << 20) | (15u << 16) | kRegVsFloatUniformData0;
  cmd[2] = 0;
  cmd[3] = 0x3fc000u;
  RunCommandList(0, 16);
  cmd[0] = 0;
  cmd[1] = (1u << 31) | (1u << 20) | (15u << 16) | kRegNumVertices;
  cmd[2] = 2u;  // kRegGeostageConfig = 2 (expanded GS disables mirror)
  RunCommandList(0, 16);
  write(kRegVsFloatUniformIndex, 13);
  cmd[0] = 0x414000u << 8;
  cmd[1] = (2u << 20) | (15u << 16) | kRegVsFloatUniformData0;
  cmd[2] = 0;
  cmd[3] = 0x416000u;
  RunCommandList(0, 16);

  // 4. Direct GS write while lazy mirror is pending.
  write(kRegVsComMode, 0);
  write(kRegGeostageConfig, 0);
  write(kRegVsFloatUniformIndex, 14);
  cmd[0] = 0x400000u << 8;
  cmd[1] = (2u << 20) | (15u << 16) | kRegVsFloatUniformData0;
  cmd[2] = 0;
  cmd[3] = 0x402000u;
  RunCommandList(0, 16);
  write(kRegGsFloatIndex, 0x8000000Eu);
  for (std::uint32_t i = 0; i < 4; ++i) {
    write(kRegGsFloatIndex + 1, 0x40800000u + (i << 20));
  }

  // 5. Split-cursor mirror (GS cursor diverged from VS cursor).
  write(kRegVsFloatUniformIndex, 15);
  cmd[0] = 0x3f8000u << 8;
  cmd[1] = (2u << 20) | (15u << 16) | kRegVsFloatUniformData0;
  cmd[2] = 0;
  cmd[3] = 0x3f8001u;
  RunCommandList(0, 16);
  write(kRegGsFloatIndex, 17);
  cmd[0] = 0x404000u << 8;
  cmd[1] = (2u << 20) | (15u << 16) | kRegVsFloatUniformData0;
  cmd[2] = 0;
  cmd[3] = 0x404001u;
  RunCommandList(0, 16);

  // 6. Partial vector bursts split across commands (float24 & float32).
  write(kRegVsFloatUniformIndex, 21);
  write(kRegVsFloatUniformData0, 0x3f8000u << 8);
  write(kRegVsFloatUniformData0 + 1, 0);
  cmd[0] = 0x3f8000u;
  cmd[1] = (1u << 20) | (15u << 16) | kRegVsFloatUniformData0;
  cmd[2] = 0x400000u << 8;
  RunCommandList(0, 16);
  write(kRegVsFloatUniformIndex, 0x80000016u);
  cmd[0] = 0x3f800000u;
  cmd[1] = (1u << 20) | (15u << 16) | kRegVsFloatUniformData0;
  cmd[2] = 0x40000000u;
  RunCommandList(0, 16);
  write(kRegVsFloatUniformData0 + 2, 0x40400000u);
  write(kRegVsFloatUniformData0 + 3, 0x40800000u);

  // 7. Consecutive uniform burst into kRegVsFloatUniformData0..Data5.
  write(kRegVsFloatUniformIndex, 23);
  cmd[0] = 0x3f8000u << 8;
  cmd[1] = (1u << 31) | (5u << 20) | (15u << 16) | kRegVsFloatUniformData0;
  cmd[2] = 0x12u;
  cmd[3] = 0x3f8001u;
  cmd[4] = 0x400000u << 8;
  cmd[5] = 0x34u;
  cmd[6] = 0x400001u;
  RunCommandList(0, 32);

  // 8. Signed zero (-0.0f vs +0.0f) and NaN payload bit preservation.
  write(kRegVsFloatUniformIndex, 25);
  cmd[0] = 0;
  cmd[1] = (5u << 20) | (15u << 16) | kRegVsFloatUniformData0;
  cmd[2] = 0;
  cmd[3] = 0x800000u;  // c25.x = -0.0f
  cmd[4] = 0x7f1200u << 8;
  cmd[5] = 0;
  cmd[6] = 0x7f1234u;  // c26 = NaN payload A
  RunCommandList(0, 32);
  write(kRegVsFloatUniformIndex, 26);
  cmd[0] = 0x7f5600u << 8;
  cmd[1] = (2u << 20) | (15u << 16) | kRegVsFloatUniformData0;
  cmd[2] = 0;
  cmd[3] = 0x7f5678u;  // c26 = NaN payload B
  RunCommandList(0, 16);

  // 9. Index wrap past 96 (95 -> 96 skipped -> 97) and 127 -> 0.
  write(kRegVsFloatUniformIndex, 95);
  cmd[0] = 0x3f8000u << 8;
  cmd[1] = (5u << 20) | (15u << 16) | kRegVsFloatUniformData0;
  cmd[2] = 0;
  cmd[3] = 0x3f8002u;
  cmd[4] = 0x400000u << 8;
  cmd[5] = 0;
  cmd[6] = 0x400002u;
  RunCommandList(0, 32);
  write(kRegVsFloatUniformIndex, 127);
  cmd[0] = 0x404000u << 8;
  cmd[1] = (5u << 20) | (15u << 16) | kRegVsFloatUniformData0;
  cmd[2] = 0;
  cmd[3] = 0x404003u;
  cmd[4] = 0x408000u << 8;
  cmd[5] = 0;
  cmd[6] = 0x408003u;
  RunCommandList(0, 32);

  const auto& st = State();
  std::uint32_t ver[96];
  for (int i = 0; i < 96; ++i) ver[i] = st.uniform_versions[i] - base_ver[i];
  const std::uint32_t u_gen = st.uniform_generation - base_u;
  const std::uint32_t s_gen = st.static_uniform_generation - base_s;
  const std::uint32_t b_gen = st.bone_generation - base_b;

  assert(st.regs[kRegVsFloatUniformIndex] == 1);
  assert(st.regs[kRegGsFloatIndex] == 1);
  assert(u_gen >= s_gen + b_gen && b_gen == 8);
  assert(st.uniforms[10][0] == Float24(0x404000u) &&
         st.gs_uniforms[10][0] == st.uniforms[10][0]);
  assert(st.uniforms[11][3] == Float24(0x408000u) &&
         st.gs_uniforms[11][3] == st.uniforms[11][3]);
  std::uint32_t neg_zero = 0;
  std::memcpy(&neg_zero, &st.uniforms[25][0], 4);
  assert(neg_zero == 0x80000000u && ver[25] == 1);
  assert(st.uniforms[12][0] == Float24(0x412000u) &&
         st.gs_uniforms[12][0] == Float24(0x3f8000u));
  assert(st.uniforms[13][0] == Float24(0x416000u) &&
         st.gs_uniforms[13][0] == Float24(0x3fc000u));
  assert(st.uniforms[14][0] == Float24(0x402000u) &&
         st.gs_uniforms[14][3] == Float24(0x400000u) * 2.0f);
  assert(ver[16] == 1 && st.uniforms[16][0] == Float24(0x404001u) &&
         st.gs_uniforms[17][0] == Float24(0x404001u));
  assert(st.uniforms[21][0] == Float24(0x3f8000u) &&
         st.uniforms[21][3] == Float24(0x3f8000u));
  assert(st.uniforms[22][3] == 1.0f && st.uniforms[22][0] == 4.0f);
  assert(st.uniforms[23][0] == Float24(0x3f8001u) &&
         st.uniforms[24][0] == Float24(0x400001u));
  std::uint32_t nan_bits[4]{};
  std::memcpy(nan_bits, st.uniforms[26], sizeof(nan_bits));
  assert(nan_bits[0] == 0x7fab3c00u && nan_bits[3] == 0x7fab0000u);
  assert(ver[20] == 1 && ver[26] == 2);
  assert(st.uniforms[0][3] == Float24(0x408000u) && ver[95] == 1);

  write(kRegVsComMode, 0);
  write(kRegGeostageConfig, 0);
}

static void TestTextureHash() {
  // Golden values from the original byte-copy loop, including partial words.
  constexpr struct {
    uint32_t size;
    uint64_t hash;
  } cases[] = {
      {0, 0x1f2be47c81adec15ULL},    {1, 0x94c3316bffba5988ULL},
      {3, 0xe41aded4716a7af6ULL},    {4, 0x02fb6c61c11e25acULL},
      {7, 0x6ca9feb5bd4f235dULL},    {8, 0x5ec7755f17e938edULL},
      {11, 0xeb925054d3115a49ULL},   {12, 0xcceeb552d5eba270ULL},
      {16, 0xf49c5b0c6eae44f7ULL},   {32, 0xe20faf6a132b14d0ULL},
      {4096, 0xb367c2d54a671950ULL},
  };
  alignas(4) uint8_t bytes[4096 + 3];
  for (unsigned offset = 0; offset < 4; ++offset) {
    auto* data = bytes + offset;
    for (unsigned i = 0; i < 4096; ++i) {
      data[i] = static_cast<uint8_t>(i * 73 + 9);
    }
    for (const auto& test : cases) {
      assert(FastHash(data, test.size) == test.hash);
    }
  }
}

static std::uint32_t SlowMaxIndex(const std::uint8_t* data, std::uint32_t count,
                              bool wide) {
  std::uint32_t maximum = 0;
  for (std::uint32_t i = 0; i < count; ++i) {
    std::uint16_t value = data[i];
    if (wide) std::memcpy(&value, data + 2 * i, 2);
    if (value > maximum) maximum = value;
  }
  return maximum;
}

static void TestIndexSnapshot() {
  assert(CacheIndexRange(0, 128, false));
  assert(CacheIndexRange(2, 6936, true));
  assert(!CacheIndexRange(2, 6936, false));
  assert(!CacheIndexRange(1, 6936, true));
  assert(!CacheIndexRange(2, 127, true));
  assert(!CacheIndexRange(2, 65537, true));
  alignas(4) uint8_t raw[2 + 6936 * 2] = {};
  IndexSnapshot wide;
  assert(!wide.Update(raw + 2, 6936, true, 1));
  assert(wide.Update(raw + 2, 6936, true, 2));
  raw[sizeof(raw) - 1] = 12;
  assert(!wide.Update(raw + 2, 6936, true, 2));
  assert(wide.maximum == 3072);
  raw[0] = 1;
  assert(wide.Update(raw + 2, 6936, true, 3));
  alignas(4) std::uint8_t data[20] = {};
  data[16] = 253;
  IndexSnapshot fast_cache;
  assert(!fast_cache.Update(data, 17, false, 1) && fast_cache.maximum == 253);
  assert(fast_cache.Update(data, 17, false, 2));
  data[16] = 1;
  assert(!fast_cache.Update(data, 17, false, 2) && fast_cache.maximum == 1);
  data[15] = 255;
  assert(!fast_cache.Update(data, 18, false, 3) && fast_cache.maximum == 255);
  assert(!fast_cache.Update(data, 9, true, 4) && fast_cache.maximum == 65280);
  assert(fast_cache.Update(data, 9, true, 5));
  data[14] = 255;
  assert(!fast_cache.Update(data, 9, true, 5) && fast_cache.maximum == 65535);
  assert(SlowMaxIndex(data + 1, 8, true) == 65280);
  assert(MaxIndex(data + 1, 8, true) == 65280);
  assert(SlowMaxIndex(data, 0, false) == 0);
  assert(MaxIndex(data, 0, false) == 0);
  assert(MaxIndex(data, 0, true) == 0);

  // Exhaustive parity between MaxIndex and MaxIndex across alignments & sizes.
  alignas(8) std::uint8_t pool[2100]{};
  for (std::size_t i = 0; i < sizeof(pool); ++i) {
    pool[i] = static_cast<std::uint8_t>((i * 73u + 19u) & 0x7Fu);
  }
  for (std::uint32_t align = 0; align < 4; ++align) {
    const std::uint8_t* ptr = pool + align;
    for (std::uint32_t n = 0; n <= 135; ++n) {
      assert(MaxIndex(ptr, n, false) == SlowMaxIndex(ptr, n, false));
      assert(MaxIndex(ptr, n, true) == SlowMaxIndex(ptr, n, true));
    }
    assert(MaxIndex(ptr, 1024, false) == SlowMaxIndex(ptr, 1024, false));
    assert(MaxIndex(ptr, 1024, true) == SlowMaxIndex(ptr, 1024, true));
  }
  // Edge values placed at each position (head peel, SIMD accumulators, tail).
  alignas(8) std::uint8_t scratch[256];
  for (std::uint32_t align : {0u, 1u, 2u, 3u}) {
    for (bool shorts : {false, true}) {
      const std::uint32_t count = 40;
      const std::uint16_t edge_vals[] = {0u, 1u, 0xFFu, 0x7FFFu, 0x8000u, 0xFFFFu};
      for (std::uint16_t v : edge_vals) {
        const std::uint16_t target = shorts ? v : (v & 0xFFu);
        for (std::uint32_t pos = 0; pos < count; ++pos) {
          std::memset(scratch, 0, sizeof(scratch));
          if (shorts) {
            std::memcpy(scratch + align + 2 * pos, &target, 2);
          } else {
            scratch[align + pos] = static_cast<std::uint8_t>(target);
          }
          assert(MaxIndex(scratch + align, count, shorts) == target);
          assert(SlowMaxIndex(scratch + align, count, shorts) == target);
        }
      }
    }
  }
}

static void TestVertexSnapshot() {
  VertexSnapshot cache;
  using Use = VertexSnapshot::Use;
  uint8_t data[1024] = {};
  assert(cache.Observe(data, sizeof(data), 1, false) == Use::Client && !cache.changed);
  assert(cache.Observe(data, sizeof(data), 1, false) == Use::Client && !cache.changed);
  assert(cache.Observe(data, sizeof(data), 2, false) == Use::Upload);
  assert(cache.Observe(data, sizeof(data), 2, true) == Use::Reuse && !cache.changed);
  data[477] = 5;
  assert(cache.Observe(data, sizeof(data), 2, true) == Use::Client && cache.changed);
  assert(cache.Observe(data, sizeof(data), 3, false) == Use::Upload);
  data[1023] = 1;
  assert(cache.Observe(data, sizeof(data), 4, true) == Use::Client);
  assert(cache.Observe(data, 511, 5, false) == Use::Client && !cache.changed);
  for (int i = 0; i < 511; ++i) {
    data[i] ^= 1;
    assert(!cache.Matches(data, 511));
    data[i] ^= 1;
  }
  assert(cache.Matches(data, 511));
  assert(cache.Observe(data + 1, 510, 6, false) == Use::Client);
  assert(cache.Matches(data + 1, 510));

  // Verify Matches across alignments, prefetch threshold (>=160), and single-byte flips.
  alignas(8) uint8_t aligned_buf[520];
  for (std::size_t i = 0; i < sizeof(aligned_buf); ++i) {
    aligned_buf[i] = static_cast<uint8_t>(i * 37u + 11u);
  }
  const std::uint32_t sizes[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 15, 16, 31,
                                 32, 33, 63, 64, 159, 160, 161, 515};
  for (std::uint32_t align : {0u, 1u, 2u, 3u}) {
    for (std::uint32_t sz : sizes) {
      VertexSnapshot fast_cache;
      const auto f1 = fast_cache.Observe(aligned_buf + align, sz, 1, false);
      assert(!sz || f1 == Use::Client);
      assert(fast_cache.Matches(aligned_buf + align, sz));
      for (std::uint32_t pos = 0; pos < sz; ++pos) {
        aligned_buf[align + pos] ^= 0x80u;
        assert(!fast_cache.Matches(aligned_buf + align, sz));
        aligned_buf[align + pos] ^= 0x80u;
      }
      assert(fast_cache.Observe(aligned_buf + align, sz, 2, false) == Use::Upload);
      assert(fast_cache.Observe(aligned_buf + align, sz, 2, true) == Use::Reuse);
    }
  }
}

static void TestFlushTracking() {
  DirtyPages pages;
  pages.Mark(4095, 2);
  assert(pages.Version(0, 1) && pages.Version(4096, 1));
  assert(!pages.Version(8192, 1));
  auto version = pages.Version(4095, 2);
  pages.Mark(8192, 1);
  assert(pages.Version(4095, 2) == version);
  pages.Mark(5000, 1);
  assert(pages.Version(4095, 2) != version);
  pages.Mark(0, ~0u);
  assert(pages.Version(0xf0000000, 1) != 0);
  Validation v;
  assert(!v.Clean(0, 1, 1));
  v.Record(0, 1, false, 4096);
  assert(!v.Clean(0, 2, 2));
  v.Record(0, 2, true, 4096);
  for (unsigned i = 3; i < 10; ++i) assert(v.Clean(0, i, i));
  assert(!v.Clean(0, 10, 10));
  v.Record(0, 10, true, 4096);
  assert(!v.Clean(1, 10, 10));
  v.Record(1, 10, true, 4096);
  assert(!v.Clean(1, 12, 12));

  Validation empty;
  assert(!empty.Clean(1, 100, 30));
  empty.Record(1, 100, true, 4096);
  assert(empty.Clean(1, 102, 31));
  assert(!empty.Clean(1, 108, 32));
  empty.Record(1, 108, true, 4096);
  assert(!empty.Clean(2, 110, 33));
  empty.Record(2, 110, true, 4096);
  assert(!empty.Clean(2, 112, 35));

  Validation batch[8];
  for (auto& item : batch) {
    assert(!item.Clean(0, 0xfffffffcU, 0xfffffffcU));
    item.Record(0, 0xfffffffcU, true, 1024);
  }
  for (unsigned i = 1; i <= 16; ++i) {
    const unsigned frame = 0xfffffffcU + i;
    unsigned due = 0;
    for (auto& item : batch) {
      if (item.Clean(0, frame, frame)) continue;
      ++due;
      item.Record(0, frame, true, 1024);
      assert(item.Clean(0, frame, frame));
    }
    assert(due == 1);
  }
  // A single page invalidation followed by a gap must preserve all phases.
  for (auto& item : batch) {
    assert(!item.Clean(1, 13, 13));
    item.Record(1, 13, true, 1024);
    assert(!item.Clean(1, 16, 16));
    item.Record(1, 16, true, 1024);
    assert(item.Clean(1, 16, 16));
  }
  for (unsigned frame = 17; frame <= 32; ++frame) {
    unsigned due = 0;
    for (auto& item : batch) {
      if (item.Clean(1, frame, frame)) continue;
      ++due;
      item.Record(1, frame, true, 1024);
    }
    assert(due == 1);
  }
  CheckSchedule schedule;
  assert(schedule.Assign(1, 8192) == 8);
  for (int i = 0; i < 7; ++i) schedule.Assign(1, 512);
  assert(schedule.Assign(1, 1024) == 7);
  assert(schedule.Assign(2, 1024) == 8);
}

static void TestPresentBoundary() {
  PresentBoundary boundary;
  assert(!boundary.Take() && !boundary.Pop(0));
  assert(boundary.Pop(1));
  boundary.Request(0);
  assert(!boundary.Pop(1) && boundary.Take());
  assert(boundary.Pop(1) && !boundary.Take());
  boundary.Request(64);
  for (unsigned i = 0; i < 32; ++i) assert(boundary.Pop(64 - i));
  assert(!boundary.Take());
  for (unsigned i = 0; i < 32; ++i) assert(boundary.Pop(34 - i));
  assert(!boundary.Pop(2));
  boundary.Request(2);
  assert(!boundary.Take());
  assert(boundary.Pop(3) && boundary.Pop(2));
  assert(!boundary.Pop(1) && boundary.Take() && boundary.Pop(1));
}

static void TestVertexOutputs() {
  // o0 reads r0.x from v0, r0.y from v1. r0.z feeds only lighting.
  const std::uint32_t swizzle[] = {0x368, 0x364, 0x362, 0x36c, 0x36f, 8};
  std::uint32_t code[] = {0x4e000000, 0x4e001001, 0x4e002002,
                          0x4c010003, 0x4c210004, 0x88000000};
  VertexShaderKey vs{};
  vs.code = code;
  vs.swizzle = swizzle;
  vs.output_mask = 3;
  vs.input_mask = 7;
  vs.outmap[0] = 0x03020100;
  vs.outmap[1] = 0x07060504;
  VertexConstants c;
  auto translate = [&](unsigned mask) {
    return TranslateVertexShader(vs, &c, VertexPath::Dynamic, {}, mask);
  };
  const auto lit = translate(kVaryLighting);
  assert(lit.find("v_quat = ") != std::string::npos &&
         lit.find("r0.z = ") != std::string::npos);
  // Splat x in the final position read, leaving y and z dead.
  code[3] = 0x4c010005;
  const auto unlit = translate(0);
  assert(unlit.find("v_quat") == std::string::npos &&
         unlit.find("o1.") == std::string::npos);
  assert(unlit.find("r0.y = ") == std::string::npos &&
         unlit.find("r0.z = ") == std::string::npos);
  assert(unlit.find("r0.x = ") != std::string::npos);
  assert(unlit.find("attribute vec4 v0;") != std::string::npos);
  std::ofstream("unlit.vert") << unlit;
  code[3] = (0x28u << 26) | (1u << 25) | (2u << 22) | (5u << 10);
  const auto branch = translate(0);
  assert(branch.find("if (") != std::string::npos &&
         branch.find("o1.") != std::string::npos);
}

static void TestScanBounds() {
  std::int16_t data[13][4]{};
  for (int i = 0; i < 13; ++i) {
    data[i][0] = 100 - i;
    data[i][1] = i - 9;
    data[i][2] = i & 1 ? -32768 : 32767;
    data[i][3] = -123;
  }
  for (unsigned n = 1; n <= 3; ++n) {
    float lo[3]{}, hi[3]{};
    ScanBounds(
        reinterpret_cast<const std::uint8_t*>(data), 8, 13, n,
        [](const std::uint8_t* q, unsigned i) {
          return reinterpret_cast<const std::int16_t*>(q)[i];
        },
        lo, hi);
    assert(lo[0] == 88 && hi[0] == 100);
    assert(lo[1] == (n > 1 ? -9 : 0) && hi[1] == (n > 1 ? 3 : 0));
    assert(lo[2] == (n > 2 ? -32768 : 0) && hi[2] == (n > 2 ? 32767 : 0));
  }
}

static void TestProgramHash() {
  ProgramHashSlot slot{};
  VertexShaderKey vs{};
  FragmentKey fs{};
  assert(!slot.Matches(0, vs, fs));
  slot.Store(0, vs, fs, 42);
  assert(slot.Matches(0, vs, fs) && slot.hash == 42);
  assert(!slot.Matches(1, vs, fs));
  vs.entry = 1;
  assert(!slot.Matches(0, vs, fs));
  vs.entry = 0;
  vs.input_mask = 1;
  assert(!slot.Matches(0, vs, fs));
  vs.input_mask = 0;
  fs.lights.flags[7] = 1;
  assert(!slot.Matches(0, vs, fs));
  fs.lights.flags[7] = 0;
  fs.fog = 1;
  assert(!slot.Matches(0, vs, fs));
}

static void TestDrawSpecialization() {
  PicaState state{};
  auto* regs = state.regs;
  auto* c = state.uniforms;
  for (int i = 0; i < 3; ++i) c[4+i][i] = 1;
  c[10][0] = c[11][1] = 1;
  c[0][1] = 2;
  c[1][0] = 3;
  c[2][2] = 4;
  c[2][3] = 5;
  c[3][2] = 6;
  SkinDecisions d;
  d.Specialize(c, 1 | kVaryColor);
  assert(d.bits == (d.kViewIdentity | d.kUvIdentity | d.kSparseProjection | d.kNoDiffuse));
  c[5][3] = c[11][0] = c[3][3] = c[84][1] = 0.000001f;
  d = {};
  d.Specialize(c, 1 | kVaryColor);
  assert(!d.bits);

  // A changing constant must change the key, including on a slot hit.
  auto* s = regs + 0xc0;
  s[0] = 0x00ef000f;
  s[2] = 0x10000;
  s[3] = 0xff000000;
  auto pass = MakeFragmentKey(regs);
  assert(pass.stage[0][0] == 0x0fff0fff && !pass.stage[0][2]);
  s[3] = 0xfe000000;
  assert(!(pass == MakeFragmentKey(regs)));
  s[0] = 0x000f0eef;
  s[1] = 0x20;
  s[2] = 8;
  s[3] = 0xff000000;
  assert(pass == MakeFragmentKey(regs));
  s[3] |= 1;
  assert(!(pass == MakeFragmentKey(regs)));
  s[3] &= ~1u;
  s[4] = 1;
  assert(!(pass == MakeFragmentKey(regs)));

  FogTable fog;
  regs[kRegTexEnvUpdateBuffer] = 5;
  for (auto& x : state.fog_lut) x = 2047u << 13;
  fog.Update(state);
  assert(fog.Plane(regs).clear);
  state.fog_lut[120] = 0;
  ++state.fog_generation;
  fog.Update(state);
  assert(fog.white == 240 && !fog.Plane(regs).clear);
  assert(fog.Plane(regs).z == -1 && fog.Plane(regs).w == -237.5f/256);
  regs[kRegTexEnvUpdateBuffer] |= 0x10000;
  assert(fog.Plane(regs).z == 1 && fog.Plane(regs).w == 1-237.5f/256);
  regs[kRegTexEnvUpdateBuffer] = 7;
  fog.Update(state);
  assert(!fog.white && !fog.Plane(regs).clear);
  regs[kRegTexEnvUpdateBuffer] = 1;
  regs[kRegFogOffset] = 2048;
  fog.Update(state);
  assert(fog.Plane(regs).clear);
  regs[kRegFogOffset] = 1024;
  fog.Update(state);
  assert(!fog.white && fog.factors[0] == 128);

  SkinBatch batch;
  std::uint8_t ids[99]{}, weights[99]{}, indices[64]{};
  for (int i = 0; i < 32; ++i) {
    indices[2*i] = i;
    ids[3*i+1] = 1;
    weights[3*i] = i % 2 ? 75 : 25;
    weights[3*i+1] = 100 - weights[3*i];
  }
  weights[98] = 100;
  assert(batch.Build(ids, weights, 3, 33, indices, 32, true));
  assert(batch.prefix == 2 && batch.count == 2 && batch.blend);
  assert(batch.offsets[0] == 0 && batch.offsets[1] == 3 && batch.offsets[32] == 0);
  c[94][3] = 0.01f;
  c[20][0] = c[20][3] = 1;
  c[23][0] = c[23][3] = 5;
  float positions[30][4]{}, normals[30][3]{};
  batch.Compose(c, positions, normals);
  assert(positions[0][0] == 4 && positions[3][3] == 2 && normals[3][0] == 2);
  const float lo[3] = {-1,-1,-1}, hi[3] = {1,1,1};
  c[2][2] = 1;
  c[2][3] = -4;
  c[22][0] = 1;
  c[25][0] = -2;
  assert(batch.ClearFog(c, {1,0}, lo, hi));
  c[25][3] = 3;
  assert(!batch.ClearFog(c, {1,0}, lo, hi));
  // Repeated indices do not make a small palette worth precomputing.
  assert(batch.Build(ids, weights, 3, 33, indices, 31, true) && !batch.blend);
  weights[1] = 0;
  weights[2] = 75;
  assert(batch.Build(ids, weights, 3, 33, indices, 32, true));
  assert(batch.prefix == 3 && !batch.blend);
  ids[2] = 10;
  assert(!batch.Build(ids, weights, 3, 33, indices, 32, true));
  assert(!batch.Build(ids, weights, 4, 33, indices, 32, true));
}

static void TestPositionSlice() {
  // DP4 o0.{x,y,z,w} = c{0..3} . v0, then END.
  constexpr std::uint32_t kIdentity = (0x1Bu << 5) | (0x1Bu << 14) | (0x1Bu << 23);
  std::uint32_t swizzle[kSwizzleWords]{};
  for (int i = 0; i < 4; ++i) swizzle[i] = kIdentity | (8u >> i);
  swizzle[4] = kIdentity | 15;
  std::uint32_t code[kShaderCodeWords]{};
  for (std::uint32_t i = 0; i < 4; ++i) {
    code[i] = (2u << 26) | ((0x20 + i) << 12) | i;
  }
  code[4] = 0x88000000;
  VertexShaderKey key{};
  key.code = code;
  key.swizzle = swizzle;
  key.output_mask = 1;
  key.outmap[0] = 0x03020100;
  key.input_mask = 1;
  const PositionSlice slice = ExtractPositionSlice(key);
  assert(slice.valid && slice.input == 0 && slice.code.size() == 4);

  float c[96][4]{};
  for (int i = 0; i < 4; ++i) c[i][i] = 1;
  const float in_lo[3] = {-0.5f, -0.5f, 0}, in_hi[3] = {0.5f, 0.5f, 0};
  FogPlane fog{1, -0.5f};
  assert(ClassifyBox(slice, c, in_lo, in_hi, 0, &fog) == Coverage::Visible && fog.clear);
  c[2][3] = 0.5f;
  assert(ClassifyBox(slice, c, in_lo, in_hi, 0, &fog) == Coverage::Visible && !fog.clear);
  c[2][3] = 0;
  SkinDecisions sparse;
  sparse.bits = SkinDecisions::kSparseProjection;
  const auto shader = TranslateVertexShader(key, nullptr, VertexPath::Dynamic, sparse, 0);
  assert(shader.find("dot(") == std::string::npos);
  assert(shader.find(".z * ") != std::string::npos && shader.find(".w * ") != std::string::npos);
  assert(ClassifyBox(slice, c, in_lo, in_hi, 16) == Coverage::Visible);
  const float right_lo[3] = {1.5f, -0.5f, 0}, right_hi[3] = {3, 0.5f, 0};
  assert(ClassifyBox(slice, c, right_lo, right_hi, 0) == Coverage::Outside);
  // Straddling the right edge stays visible.
  const float edge_lo[3] = {0.5f, -0.5f, 0}, edge_hi[3] = {3, 0.5f, 0};
  assert(ClassifyBox(slice, c, edge_lo, edge_hi, 0) == Coverage::Visible);
  // 0.01 x 0.01 of NDC is about 2.4 top-screen pixels.
  const float dot_lo[3] = {0, 0, 0}, dot_hi[3] = {0.01f, 0.01f, 0};
  assert(ClassifyBox(slice, c, dot_lo, dot_hi, 16) == Coverage::Small);
  assert(ClassifyBox(slice, c, dot_lo, dot_hi, 2) == Coverage::Visible);
  assert(ClassifyBox(slice, c, dot_lo, dot_hi, 0) == Coverage::Visible);
  // Behind the eye: w = -1 everywhere.
  c[3][3] = -1;
  assert(ClassifyBox(slice, c, in_lo, in_hi, 0) == Coverage::Outside);

  // Random matrices and boxes against a per-corner reference.
  std::uint32_t seed = 12345;
  auto rnd = [&seed] {
    seed = seed * 1664525u + 1013904223u;
    return static_cast<float>(seed >> 8) / 8388608.f - 1.f;  // [-1, 1)
  };
  int outside = 0;
  for (int trial = 0; trial < 20000; ++trial) {
    float m[96][4]{};
    for (int i = 0; i < 4; ++i) {
      for (int j = 0; j < 4; ++j) m[i][j] = 2 * rnd();
    }
    float lo[3], hi[3];
    for (int i = 0; i < 3; ++i) {
      const float a = 2 * rnd(), b = a + rnd() + 1;
      lo[i] = a, hi[i] = b;
    }
    bool expect = false;
    int left = 0, right = 0, below = 0, above = 0, behind = 0;
    for (int corner = 0; corner < 8; ++corner) {
      const float p[4] = {corner & 1 ? hi[0] : lo[0], corner & 2 ? hi[1] : lo[1],
                          corner & 4 ? hi[2] : lo[2], 1};
      float v[4];
      for (int s = 0; s < 4; ++s) {
        v[s] = m[s][0] * p[0] + m[s][1] * p[1] + m[s][2] * p[2] + m[s][3] * p[3];
      }
      left += v[0] < -v[3], right += v[0] > v[3];
      below += v[1] < -v[3], above += v[1] > v[3];
      behind += v[3] <= 0;
    }
    expect = left == 8 || right == 8 || below == 8 || above == 8 || behind == 8;
    const bool got = ClassifyBox(slice, m, lo, hi, 0) == Coverage::Outside;
    // Rounding may differ only within an ulp of a plane; allow none here
    // except on exact ties, which random floats do not hit.
    assert(got == expect);
    outside += got;
  }
  assert(outside > 2000 && outside < 18000);

  // MUL r0 = v0 * v0 feeding the position is not affine.
  std::uint32_t square[kShaderCodeWords]{};
  square[0] = (8u << 26) | (0x10u << 21) | 4;
  for (std::uint32_t i = 0; i < 4; ++i) {
    square[1 + i] = (2u << 26) | ((0x20 + i) << 12) | (0x10u << 7) | i;
  }
  square[5] = 0x88000000;
  key.code = square;
  assert(!ExtractPositionSlice(key).valid);
  // A conditional call around the position write is not static either.
  std::uint32_t branchy[kShaderCodeWords]{};
  branchy[0] = (0x25u << 26) | (10u << 10) | 4;  // CALLC 10, 4
  branchy[1] = 0x88000000;
  for (std::uint32_t i = 0; i < 4; ++i) branchy[10 + i] = code[i];
  key.code = branchy;
  assert(!ExtractPositionSlice(key).valid);

  // r0 = c4 * v0; r0 = c5 + r0; o0 = c{0..3} . r0.
  std::uint32_t affine[kShaderCodeWords]{};
  affine[0] = (8u << 26) | (0x10u << 21) | (0x24u << 12) | 4;
  affine[1] = (0x10u << 21) | (0x25u << 12) | (0x10u << 7) | 4;
  for (std::uint32_t i = 0; i < 4; ++i) {
    affine[2 + i] = (2u << 26) | ((0x20 + i) << 12) | (0x10u << 7) | i;
  }
  affine[6] = 0x88000000;
  key.code = affine;
  const PositionSlice scaled = ExtractPositionSlice(key);
  assert(scaled.valid);
  c[3][3] = 1;
  c[4][0] = c[4][1] = c[4][2] = 2;
  c[4][3] = 1;
  c[5][0] = 0.9f;
  // x spans 1.02..1.3 only with the scale applied.
  const float far_lo[3] = {0.06f, -0.1f, 0}, far_hi[3] = {0.2f, 0.1f, 0};
  assert(ClassifyBox(scaled, c, far_lo, far_hi, 0) == Coverage::Outside);
  c[5][0] = 0.5f;
  assert(ClassifyBox(scaled, c, far_lo, far_hi, 0) == Coverage::Visible);

  // r0 = v0; r0.x = c4.x; r1 = r0.w * r0.y: writing x must not untaint w.
  swizzle[5] = (0xFFu << 5) | (0x55u << 14) | (0x1Bu << 23) | 15;
  std::uint32_t partial[kShaderCodeWords]{};
  partial[0] = (0x13u << 26) | (0x10u << 21) | 4;
  partial[1] = (0x13u << 26) | (0x10u << 21) | (0x24u << 12);
  partial[2] = (8u << 26) | (0x11u << 21) | (0x10u << 12) | (0x10u << 7) | 5;
  for (std::uint32_t i = 0; i < 4; ++i) {
    partial[3 + i] = (2u << 26) | ((0x20 + i) << 12) | (0x11u << 7) | i;
  }
  partial[7] = 0x88000000;
  key.code = partial;
  assert(!ExtractPositionSlice(key).valid);
}

void TestEtc1FlipAndDetile() {
  auto bits = [](std::uint32_t v, std::uint32_t pos, std::uint32_t len) {
    return (v >> pos) & ((1u << len) - 1u);
  };
  auto expand4 = [](int v) { return v * 17; };
  auto expand5 = [](int v) { return (v << 3) | (v >> 2); };
  auto clamp255 = [](int v) -> std::uint8_t {
    return static_cast<std::uint8_t>(v < 0 ? 0 : v > 255 ? 255 : v);
  };
  auto decode_block = [&](std::uint32_t hi, std::uint32_t lo,
                          std::uint8_t* out, int stride) {
    static constexpr int kMod[8][2] = {{2, 8},   {5, 17},  {9, 29},   {13, 42},
                                       {18, 60}, {24, 80}, {33, 106}, {47, 183}};
    const bool diff = (hi & 2u) != 0;
    const bool flip = (hi & 1u) != 0;
    int base[2][3];
    for (int c = 0; c < 3; ++c) {
      const std::uint32_t shift = static_cast<std::uint32_t>(27 - 8 * c);
      if (diff) {
        const int b = static_cast<int>(bits(hi, shift, 5));
        const int d = static_cast<int>(bits(hi, shift - 3, 3) << 29) >> 29;
        assert(b + d >= 0 && b + d <= 31);
        base[0][c] = expand5(b);
        base[1][c] = expand5(b + d);
      } else {
        base[0][c] = expand4(static_cast<int>(bits(hi, shift + 1, 4)));
        base[1][c] = expand4(static_cast<int>(bits(hi, shift - 3, 4)));
      }
    }
    const std::uint32_t table[2] = {bits(hi, 5, 3), bits(hi, 2, 3)};
    for (int x = 0; x < 4; ++x) {
      for (int y = 0; y < 4; ++y) {
        const std::uint32_t i = static_cast<std::uint32_t>(x * 4 + y);
        const std::uint32_t sub = flip ? (y >= 2) : (x >= 2);
        const std::uint32_t index =
            (bits(lo, 16 + i, 1) << 1) | bits(lo, i, 1);
        int mod = kMod[table[sub]][index & 1u];
        if (index & 2u) {
          mod = -mod;
        }
        std::uint8_t* p = out + y * stride + x * 3;
        p[0] = clamp255(base[sub][0] + mod);
        p[1] = clamp255(base[sub][1] + mod);
        p[2] = clamp255(base[sub][2] + mod);
      }
    }
  };
  auto read_be32 = [](const std::uint8_t* p) -> std::uint32_t {
    return (std::uint32_t(p[0]) << 24) | (std::uint32_t(p[1]) << 16) |
           (std::uint32_t(p[2]) << 8) | std::uint32_t(p[3]);
  };
  auto pack_diff = [](int r, int dr, int g, int dg, int b, int db,
                      std::uint32_t t0, std::uint32_t t1, bool flip,
                      std::uint32_t lo) -> std::uint64_t {
    const std::uint32_t hi =
        (((std::uint32_t(r) << 3) | (std::uint32_t(dr) & 7u)) << 24) |
        (((std::uint32_t(g) << 3) | (std::uint32_t(dg) & 7u)) << 16) |
        (((std::uint32_t(b) << 3) | (std::uint32_t(db) & 7u)) << 8) |
        (t0 << 5) | (t1 << 2) | 2u | (flip ? 1u : 0u);
    return (std::uint64_t(hi) << 32) | lo;
  };
  auto pack_indiv = [](int r0, int r1, int g0, int g1, int b0, int b1,
                       std::uint32_t t0, std::uint32_t t1, bool flip,
                       std::uint32_t lo) -> std::uint64_t {
    const std::uint32_t hi = ((std::uint32_t(r0) << 4 | std::uint32_t(r1)) << 24) |
                             ((std::uint32_t(g0) << 4 | std::uint32_t(g1)) << 16) |
                             ((std::uint32_t(b0) << 4 | std::uint32_t(b1)) << 8) |
                             (t0 << 5) | (t1 << 2) | (flip ? 1u : 0u);
    return (std::uint64_t(hi) << 32) | lo;
  };
  auto check_exact_flip = [&](std::uint64_t block) {
    std::uint8_t flipped[8]{};
    FlipEtc1Block(block, flipped);
    std::uint8_t ref[4 * 4 * 3]{};
    std::uint8_t got[4 * 4 * 3]{};
    decode_block(static_cast<std::uint32_t>(block >> 32),
                 static_cast<std::uint32_t>(block), ref, 12);
    decode_block(read_be32(flipped), read_be32(flipped + 4), got, 12);
    for (int y = 0; y < 4; ++y) {
      assert(std::memcmp(got + y * 12, ref + (3 - y) * 12, 12) == 0);
    }
  };

  // Exact cases: flip=0 (diff=0/1), flip=1 diff=0, and flip=1 diff=1 in [-3, 3].
  check_exact_flip(pack_indiv(2, 13, 4, 11, 6, 9, 1, 6, false, 0x12345678u));
  check_exact_flip(pack_diff(10, -4, 20, 3, 15, -2, 2, 5, false, 0x9ABCDEF0u));
  check_exact_flip(pack_indiv(1, 14, 7, 8, 12, 3, 0, 7, true, 0x0F1E2D3Cu));
  for (int d = -3; d <= 3; ++d) {
    check_exact_flip(pack_diff(16, d, 12, -d, 20, d, 3, 4, true, 0xA5B4C3D2u));
  }

  // d == -4 with flip=1, diff=1 clamps nd to +3 on the swapped subblock.
  for (int ch = 0; ch < 3; ++ch) {
    const int d[3] = {ch == 0 ? -4 : 1, ch == 1 ? -4 : -2, ch == 2 ? -4 : 3};
    const std::uint64_t block =
        pack_diff(18, d[0], 14, d[1], 22, d[2], 2, 6, true, 0x13572468u);
    std::uint8_t flipped[8]{};
    FlipEtc1Block(block, flipped);
    const std::uint32_t fhi = read_be32(flipped);
    const std::uint32_t flo = read_be32(flipped + 4);
    std::uint8_t ref[4 * 4 * 3]{};
    std::uint8_t got[4 * 4 * 3]{};
    decode_block(static_cast<std::uint32_t>(block >> 32),
                 static_cast<std::uint32_t>(block), ref, 12);
    decode_block(fhi, flo, got, 12);
    // Rows 0..1 come from original bottom subblock (exact).
    for (int y = 0; y < 2; ++y) {
      assert(std::memcmp(got + y * 12, ref + (3 - y) * 12, 12) == 0);
    }
    // Rows 2..3 come from original top subblock (at most 1 5-bit step = 8).
    for (int y = 2; y < 4; ++y) {
      for (int x = 0; x < 4; ++x) {
        for (int c = 0; c < 3; ++c) {
          const int diff = std::abs(int(got[y * 12 + x * 3 + c]) -
                                    int(ref[(3 - y) * 12 + x * 3 + c]));
          assert(c == ch ? diff <= 8 : diff == 0);
        }
      }
    }
  }

  // Out-of-range synthetic differential blocks clamp into valid ETC1 [0, 31].
  for (std::uint64_t bad : {
           pack_diff(0, -4, 31, 3, 2, -3, 1, 5, true, 0x01020304u),
           pack_diff(30, 3, 1, -4, 29, 3, 6, 0, true, 0xF1E2D3C4u),
       }) {
    std::uint8_t flipped[8]{};
    FlipEtc1Block(bad, flipped);
    const std::uint32_t hi = read_be32(flipped);
    assert((hi & 3u) == 3u);
    for (int c = 0; c < 3; ++c) {
      const std::uint32_t shift = static_cast<std::uint32_t>(27 - 8 * c);
      const int b = static_cast<int>(bits(hi, shift, 5));
      const int d = static_cast<int>(bits(hi, shift - 3, 3) << 29) >> 29;
      assert(b >= 0 && b <= 31 && b + d >= 0 && b + d <= 31);
    }
  }

  // Multi-tile DetileEtc1Flipped checks for both square (16x16) and rect (16x24).
  for (const auto& dim : std::vector<std::pair<std::uint32_t, std::uint32_t>>{
           {16, 16}, {16, 24}}) {
    const std::uint32_t w = dim.first;
    const std::uint32_t h = dim.second;
    const std::uint32_t tx_n = w / 8;
    const std::uint32_t ty_n = h / 8;
    const std::uint32_t bx_n = w / 4;
    const std::uint32_t by_n = h / 4;
    std::vector<std::uint8_t> src(tx_n * ty_n * 32);
    std::vector<std::uint8_t> out(src.size());
    std::vector<std::uint8_t> ref_img(w * h * 3);
    std::vector<std::uint8_t> got_img(w * h * 3);
    const int row_stride = static_cast<int>(w * 3);
    std::uint32_t seq = 0;
    for (std::uint32_t ty = 0; ty < ty_n; ++ty) {
      for (std::uint32_t tx = 0; tx < tx_n; ++tx) {
        std::uint8_t* tile = src.data() + (ty * tx_n + tx) * 32;
        for (std::uint32_t s = 0; s < 4; ++s, ++seq) {
          const int c0 = static_cast<int>((seq * 3) & 15u);
          const int c1 = static_cast<int>((seq * 5 + 7) & 15u);
          const std::uint32_t lo = 0x13579BDFu ^ (seq * 0x04030201u);
          const std::uint64_t block =
              (seq & 1u)
                  ? pack_indiv(c0, c1, (c0 + 2) & 15, (c1 + 3) & 15,
                               (c0 + 5) & 15, (c1 + 1) & 15, seq & 7u,
                               (seq + 3u) & 7u, (seq & 2u) != 0, lo)
                  : pack_diff(6 + (seq % 20), int(seq % 7) - 3,
                              5 + ((seq * 2) % 21), int((seq + 2) % 7) - 3,
                              4 + ((seq * 3) % 22), int((seq + 4) % 7) - 3,
                              seq & 7u, (seq + 5u) & 7u, (seq & 2u) != 0, lo);
          std::memcpy(tile + s * 8, &block, 8);
          const std::uint32_t px = tx * 8 + (s % 2) * 4;
          const std::uint32_t py = ty * 8 + (s / 2) * 4;
          decode_block(static_cast<std::uint32_t>(block >> 32),
                       static_cast<std::uint32_t>(block),
                       ref_img.data() + py * row_stride + px * 3, row_stride);
        }
      }
    }
    DetileEtc1Flipped(src.data(), w, h, out.data());
    for (std::uint32_t by = 0; by < by_n; ++by) {
      for (std::uint32_t bx = 0; bx < bx_n; ++bx) {
        const std::uint8_t* p = out.data() + (by * bx_n + bx) * 8;
        decode_block(read_be32(p), read_be32(p + 4),
                     got_img.data() + (by * 4) * row_stride + bx * 12,
                     row_stride);
      }
    }
    for (std::uint32_t y = 0; y < h; ++y) {
      assert(std::memcmp(got_img.data() + y * row_stride,
                         ref_img.data() + (h - 1 - y) * row_stride,
                         static_cast<size_t>(row_stride)) == 0);
    }
  }
}

int main() {
  TestEtc1FlipAndDetile();
  TestDrawSpecialization();
  TestPositionSlice();
  {
    AttribBinding binding;
    float row[4] = {};
    assert(!binding.ReuseArray(0, row, 1, 4, 16));
    assert(binding.ReuseArray(0, row, 1, 4, 16));
    assert(!binding.ReuseArray(1, row, 1, 4, 16));
    assert(!binding.ReuseArray(1, nullptr, 1, 4, 16));
    assert(!binding.ReuseArray(1, nullptr, 2, 4, 16));
    assert(!binding.ReuseArray(1, nullptr, 2, 3, 16));
    assert(!binding.ReuseArray(1, nullptr, 2, 3, 20));
    assert(!binding.ReuseFixed(row));
    assert(binding.ReuseFixed(row));
    row[0] = -0.f;
    assert(!binding.ReuseFixed(row));
    assert(!binding.ReuseArray(1, nullptr, 2, 3, 20));
  }
  TestVertexOutputs();
  TestScanBounds();
  TestProgramHash();
  TestPresentBoundary();
  TestFlushTracking();
  TestIndexSnapshot();
  TestVertexSnapshot();
  TestTextureHash();
  BoneRows();
  RigidSpecialization();
  FragmentCanonicalization();
  Uploads();
  Generations();
  FastUniformsTest();
  Geometry();
  assert(CubeFaceWord(0x12c12345, 0x3f800123) == 0x02c00123);
  assert(Half(0x3c00) == 1.f && Half(0xc000) == -2.f);
  std::uint8_t data[8];
  PackVector(data, -1, 2, 4);
  assert(std::ldexp(data[0] - 128 + data[4] / 256.f, data[3] - 135) == -1);
  LightColor(data, 0x01203456);
  assert(data[0] == 0x12 && data[1] == 13 && data[2] == 0x56);
  PackLightLut(data, 0x812abc);
  assert(data[0] == 188 && data[1] == 10 && data[2] == 18 && data[3] == 8);
  std::uint32_t gas[16]{};
  gas[0] = 0xe0;
  gas[8] = 0x40;
  GasColor(data, gas, 16);
  assert(data[0] == 48);
  std::uint32_t regs[kRegCount]{};
  regs[kRegTexUnitConfig] = 1;
  regs[kRegTexUnit0Param] = 1u << 28;
  regs[0xc0] = 0x00030003;
  auto cube = GenerateFragmentShader(MakeFragmentKey(regs));
  assert(cube.find("textureCube(") != std::string::npos);
  std::ofstream("cube.frag") << cube;
  regs[0xc0] = 0x00020001;
  regs[kRegLightingEnable0] = 1;
  regs[kRegLightOrder] = 0x76543210;
  regs[kRegLightCount] = 7;
  regs[kRegLightInput] = 0x02104321;
  regs[kRegLightConfig] = (8u << 4) | 12 | (1u << 28);
  regs[kRegLight0 + 9] = 15;
  regs[kRegLightAbs] = 0x20;
  for (unsigned mode : {0, 1, 5, 7, 15}) {
    regs[kRegTexEnvUpdateBuffer] = mode | 0x10000;
    auto key = MakeFragmentKey(regs);
    auto source = GenerateFragmentShader(key);
    assert(source.find("lightLut(") != std::string::npos);
    if ((mode & 7) == 7) {
      assert(source.find("density") != std::string::npos);
    }
    std::ofstream("mode" + std::to_string(mode) + ".frag") << source;
    regs[kRegLight0 + 4]++;
    assert(key == MakeFragmentKey(regs));
  }
  const std::uint32_t code[] = {0x4c000000, 0x88000000};
  const std::uint32_t swizzle[] = {0x36f};
  VertexShaderKey vs{};
  vs.code = code;
  vs.swizzle = swizzle;
  vs.output_mask = vs.input_mask = 1;
  vs.outmap[0] = 0x03020100;
  std::ofstream("passthrough.vert") << TranslateVertexShader(vs);
}
