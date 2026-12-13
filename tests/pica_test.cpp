#include <cassert>
#include <cstdlib>
#include <fstream>
#include <string>

#include <cmath>

#include "gpu/geometry.h"
#include "gpu/gpu.h"
#include "gpu/lookup.h"
#include "gpu/tev_shader_gen.h"
#include "gpu/vshader_trans.h"

namespace oot3d {
[[noreturn]] void Fatal(const char*, std::uint32_t) {
  std::abort();
}
}  // namespace oot3d

using namespace oot3d::gpu;

namespace oot3d::gpu {
std::uint32_t cmd[16]{};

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
  write(kRegGasIndex, 15);
  write(kRegGasData, 3);
  write(kRegGasData, 4);
  assert(State().gas_lut[15] == 3 && State().gas_lut[0] == 4);
  write(kRegVsCodeOffset, 3);
  write(kRegVsCodeData0, 42);
  assert(State().gs_code[3] == 42 && State().code[3] == 42);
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
  SkinDecisions skin = SkinDecisions::From(u);
  skin.bits &= (mask1 | (1u << 17));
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
  assert(State().uniform_generation == u0 + 2);
  assert(State().static_uniform_generation == s0 + 1);
  assert(State().bone_generation == b0 + 1);
}

int main() {
  BoneRows();
  RigidSpecialization();
  FragmentCanonicalization();
  Uploads();
  Generations();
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
