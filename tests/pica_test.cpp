#include <cassert>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>

#include <cmath>

#include "gpu/dirty_pages.h"
#include "gpu/trace.h"
#include "gpu/stream_group.h"
#include "gpu/trace_memory.h"
#include "gpu/geometry.h"
#include "gpu/gpu.h"
#include "gpu/lookup.h"
#include "gpu/program_hash.h"
#include "gpu/tev_shader_gen.h"
#include "gpu/texture_hash.h"
#include "gpu/vertex_cache.h"
#include "engine_hooks.h"
#include "gpu/vshader_trans.h"

namespace oot3d {
[[noreturn]] void Fatal(const char*, std::uint32_t) {
  std::abort();
}
namespace engine {
// Host tests never tag draws.
bool Tagging() { return false; }
bool Blocks() { return false; }
const Mark* CollectMarks(std::uint32_t, std::uint32_t) { std::abort(); }
}  // namespace engine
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

void BlockListBegin(const std::uint32_t*, std::uint32_t) { std::abort(); }
void BlockListEnd(const std::uint32_t*, std::uint32_t, std::uint32_t) { std::abort(); }
void BlockBegin(const engine::Mark&, const std::uint32_t*, const PicaState&, std::uint32_t) {
  std::abort();
}
void BlockEnd(const std::uint32_t*, std::uint32_t) { std::abort(); }
void MergeListBegin() {}
void MergeDraw(const PicaState&) { std::abort(); }
}  // namespace oot3d::gpu

void InterleavedTrace() {
  using namespace trace;
  for (unsigned round = 0; round < kStreamRounds; ++round) {
    for (unsigned slot = 0; slot < kStreamSlots; ++slot) {
      const auto b = GroupPass(slot).kind;
      assert(b == (slot & 1 ? Grouped : Separate));
      assert(Expected(b, 86, round & 3) == 86);
      const auto m = StreamPass(round, slot).kind;
      const bool packed = (slot % 4 == 1) != bool(round & 1);
      assert(m == (!(slot & 1) ? BaseStreams : packed ? PackedStreams : IndexedStreams));
      assert(Expected(m, 96, round & 3) == 96);
      assert(Prefix(m, 6936, true) == 6936);
    }
  }
  unsigned appearances[kVariantsPerRound][kVariantsPerRound] = {};
  for (unsigned round = 0; round < kRounds; ++round) {
    unsigned seen = 0;
    for (unsigned slot = 0; slot < kSlots; ++slot) {
      const auto pass = Interleaved(round, slot);
      if (!(slot & 1)) {
        assert(pass.kind == Full);
        continue;
      }
      unsigned i = 0;
      while (i < kVariantsPerRound && kVariants[i].kind != pass.kind) ++i;
      assert(i < kVariantsPerRound && !(seen & (1u << i)));
      seen |= 1u << i;
      ++appearances[i][slot / 2];
    }
    assert(seen == (1u << kVariantsPerRound) - 1);
  }
  for (const auto& row : appearances)
    for (unsigned n : row) assert(n == 2);

  for (auto variant : {Draw25, Draw50, Draw75, NoDraw, Full, Profile}) {
    mode = variant;
    const unsigned weight = mode == Draw25 ? 1 : mode == Draw50 ? 2 :
                            mode == Draw75 ? 3 : mode == NoDraw ? 0 : 4;
    unsigned hit[91] = {};
    for (phase = 0; phase < 4; ++phase) {
      calls = {};
      for (unsigned i = 0; i < 91; ++i) {
        const auto n = DrawCount(i + 3, false);
        assert(!n || n == i + 3);
        hit[i] += n != 0;
      }
      assert(calls.candidates == 91);
      assert(calls.draws == Expected(mode, 91, phase));
      assert(calls.draws >= 91 * weight / 4 &&
             calls.draws <= (91 * weight + 3) / 4);
    }
    for (auto count : hit) assert(count == weight);
  }
  mode = Live;
  calls = {};
  phase = 0;
  assert(DrawCount(20, false) == 20 && !calls.candidates);
  Segments t{};
  t.previous = {10, 1};
  t.Mark({18, 4}, Prepare, 1);
  t.Mark({118, 6}, DriverDraw, 1);
  t.Mark({128, 12}, Prepare, 2);
  t.Mark({132, 15}, DriverDraw, 2);
  t.Mark({134, 16}, Tail, 2);
  assert(t.peak_us == 100 && t.peak_cpu == 2 && t.peak_stage == DriverDraw &&
         t.peak_at == 1 && t.draw_us == 104 && t.draw_cpu == 5);
  t.Mark({135, -1}, DriverDraw, 3);
  assert(t.draw_cpu == -1 && !t.backwards);
  t.Mark({134, 21}, Tail, 3);
  assert(t.backwards && CpuDelta({0, 20}, {0, 10}) == -1);
}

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

static std::uint32_t MaxIndex(const std::uint8_t* data, std::uint32_t count,
                              bool wide) {
  std::uint32_t maximum = 0;
  for (std::uint32_t i = 0; i < count; ++i) {
    std::uint16_t value = data[i];
    if (wide) std::memcpy(&value, data + 2 * i, 2);
    if (value > maximum) maximum = value;
  }
  return maximum;
}

static void TestStreamGroup() {
  std::uint32_t regs[kRegCount]{};
  int locations[16]{};
  locations[1] = 1;
  regs[kRegAttribFormatHigh] = 1u << 28;
  regs[kRegAttribFormatLow] = 0xb9;
  regs[kRegVsAttribMapLow] = 0x10;
  auto* loader = regs + kRegAttribLoader0;
  loader[0] = 1;
  loader[2] = (1u << 28) | (3u << 16);
  loader[3] = 256;
  loader[4] = 1;
  loader[5] = (1u << 28) | (12u << 16);
  StreamGroup group;
  assert(group.Plan(regs, locations, 5));
  assert(group.used == 2 && group.mask == 3 && group.bytes == 76);
  assert(group.slices[0].bytes == 15 && group.slices[1].offset == 16);
  std::uint8_t data[316]{};
  data[15] = 7;
  data[315] = 12;
  group.Resolve([&](unsigned addr, unsigned size) {
    assert(addr + size <= sizeof(data));
    return data + addr;
  });
  using Use = VertexSnapshot::Use;
  VertexSnapshot snapshot;
  assert(group.Observe(snapshot, 4, false) == Use::Client);
  assert(snapshot.bytes[14] == 7 && snapshot.bytes[15] == 0);
  assert(snapshot.bytes[75] == 12);
  assert(group.Observe(snapshot, 4, false) == Use::Client);
  data[16] = 99;
  assert(group.Observe(snapshot, 5, false) == Use::Upload);
  assert(group.Observe(snapshot, 6, true) == Use::Reuse);
  ++data[315];
  assert(group.Observe(snapshot, 6, true) == Use::Client);
  assert(snapshot.bytes[75] == 13);
  assert(group.Observe(snapshot, 7, false) == Use::Upload);
  ++data[1];
  assert(group.Observe(snapshot, 8, true) == Use::Client);
  assert(!group.Plan(regs, locations, 0));
  assert(!group.Plan(regs, locations, 1025));
  assert(!group.Plan(regs, locations, 342));  // No short stream.
  assert(!group.Plan(regs, locations, 800));
  locations[1] = -1;
  assert(!group.Plan(regs, locations, 5));
  locations[1] = 0;
  assert(!group.Plan(regs, locations, 5));
  locations[1] = 1;
  loader[3] += 2;
  assert(!group.Plan(regs, locations, 5));
  loader[3] -= 2;
  loader[5] += 1u << 16;
  assert(!group.Plan(regs, locations, 5));
  loader[5] = (2u << 28) | (12u << 16);
  assert(!group.Plan(regs, locations, 5));
}

static void TestIndexSnapshot() {
  assert(CacheIndexRange(0, 128, false, false));
  assert(!CacheIndexRange(2, 6936, true, false));
  assert(CacheIndexRange(2, 6936, true, true));
  assert(!CacheIndexRange(2, 6936, false, true));
  assert(!CacheIndexRange(1, 6936, true, true));
  assert(!CacheIndexRange(2, 127, true, true));
  assert(!CacheIndexRange(2, 65537, true, true));
  alignas(4) uint8_t raw[2 + 6936 * 2] = {};
  IndexSnapshot wide;
  assert(!wide.UpdateFast(raw + 2, 6936, true, 1));
  assert(wide.UpdateFast(raw + 2, 6936, true, 2));
  raw[sizeof(raw) - 1] = 12;
  assert(!wide.UpdateFast(raw + 2, 6936, true, 2));
  assert(wide.maximum == 3072);
  raw[0] = 1;
  assert(wide.UpdateFast(raw + 2, 6936, true, 3));
  alignas(4) std::uint8_t data[20] = {};
  data[16] = 253;
  IndexSnapshot fast_cache;
  assert(!fast_cache.UpdateFast(data, 17, false, 1) && fast_cache.maximum == 253);
  assert(fast_cache.UpdateFast(data, 17, false, 2));
  data[16] = 1;
  assert(!fast_cache.UpdateFast(data, 17, false, 2) && fast_cache.maximum == 1);
  data[15] = 255;
  assert(!fast_cache.UpdateFast(data, 18, false, 3) && fast_cache.maximum == 255);
  assert(!fast_cache.UpdateFast(data, 9, true, 4) && fast_cache.maximum == 65280);
  assert(fast_cache.UpdateFast(data, 9, true, 5));
  data[14] = 255;
  assert(!fast_cache.UpdateFast(data, 9, true, 5) && fast_cache.maximum == 65535);
  assert(MaxIndex(data + 1, 8, true) == 65280);
  assert(MaxIndexFast(data + 1, 8, true) == 65280);
  assert(MaxIndex(data, 0, false) == 0);
  assert(MaxIndexFast(data, 0, false) == 0);
  assert(MaxIndexFast(data, 0, true) == 0);

  // Exhaustive parity between MaxIndex and MaxIndexFast across alignments & sizes.
  alignas(8) std::uint8_t pool[2100]{};
  for (std::size_t i = 0; i < sizeof(pool); ++i) {
    pool[i] = static_cast<std::uint8_t>((i * 73u + 19u) & 0x7Fu);
  }
  for (std::uint32_t align = 0; align < 4; ++align) {
    const std::uint8_t* ptr = pool + align;
    for (std::uint32_t n = 0; n <= 135; ++n) {
      assert(MaxIndexFast(ptr, n, false) == MaxIndex(ptr, n, false));
      assert(MaxIndexFast(ptr, n, true) == MaxIndex(ptr, n, true));
    }
    assert(MaxIndexFast(ptr, 1024, false) == MaxIndex(ptr, 1024, false));
    assert(MaxIndexFast(ptr, 1024, true) == MaxIndex(ptr, 1024, true));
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
          assert(MaxIndexFast(scratch + align, count, shorts) == target);
          assert(MaxIndex(scratch + align, count, shorts) == target);
        }
      }
    }
  }
}

static void TestVertexSnapshot() {
  VertexSnapshot cache;
  using Use = VertexSnapshot::Use;
  uint8_t data[1024] = {};
  assert(cache.ObserveFast(data, sizeof(data), 1, false) == Use::Client);
  assert(cache.ObserveFast(data, sizeof(data), 1, false) == Use::Client);
  assert(cache.ObserveFast(data, sizeof(data), 2, false) == Use::Upload);
  assert(cache.ObserveFast(data, sizeof(data), 2, true) == Use::Reuse);
  data[477] = 5;
  assert(cache.ObserveFast(data, sizeof(data), 2, true) == Use::Client);
  assert(cache.ObserveFast(data, sizeof(data), 3, false) == Use::Upload);
  data[1023] = 1;
  assert(cache.ObserveFast(data, sizeof(data), 4, true) == Use::Client);
  assert(cache.ObserveFast(data, 511, 5, false) == Use::Client);
  for (int i = 0; i < 511; ++i) {
    data[i] ^= 1;
    assert(!cache.MatchesFast(data, 511));
    data[i] ^= 1;
  }
  assert(cache.MatchesFast(data, 511));
  assert(cache.ObserveFast(data + 1, 510, 6, false) == Use::Client);
  assert(cache.MatchesFast(data + 1, 510));

  // Verify MatchesFast across alignments, prefetch threshold (>=160), and single-byte flips.
  alignas(8) uint8_t aligned_buf[520];
  for (std::size_t i = 0; i < sizeof(aligned_buf); ++i) {
    aligned_buf[i] = static_cast<uint8_t>(i * 37u + 11u);
  }
  const std::uint32_t sizes[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 15, 16, 31,
                                 32, 33, 63, 64, 159, 160, 161, 515};
  for (std::uint32_t align : {0u, 1u, 2u, 3u}) {
    for (std::uint32_t sz : sizes) {
      VertexSnapshot fast_cache;
      const auto f1 = fast_cache.ObserveFast(aligned_buf + align, sz, 1, false);
      assert(!sz || f1 == Use::Client);
      assert(fast_cache.MatchesFast(aligned_buf + align, sz));
      for (std::uint32_t pos = 0; pos < sz; ++pos) {
        aligned_buf[align + pos] ^= 0x80u;
        assert(!fast_cache.MatchesFast(aligned_buf + align, sz));
        aligned_buf[align + pos] ^= 0x80u;
      }
      assert(fast_cache.ObserveFast(aligned_buf + align, sz, 2, false) == Use::Upload);
      assert(fast_cache.ObserveFast(aligned_buf + align, sz, 2, true) == Use::Reuse);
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
  assert(v.reason == Validation::Periodic);
  v.Record(0, 10, true, 4096);
  assert(!v.Clean(1, 10, 10));
  assert(v.reason == Validation::Page);
  v.Record(1, 10, true, 4096);
  assert(!v.Clean(1, 12, 12));
  assert(v.reason == Validation::Gap);

  Validation empty;
  assert(!empty.Clean(1, 100, 30));
  empty.Record(1, 100, true, 4096);
  assert(empty.Clean(1, 102, 31));
  assert(!empty.Clean(1, 108, 32));
  assert(empty.reason == Validation::Periodic);
  empty.Record(1, 108, true, 4096);
  assert(!empty.Clean(2, 110, 33));
  assert(empty.reason == Validation::Page);
  empty.Record(2, 110, true, 4096);
  assert(!empty.Clean(2, 112, 35));
  assert(empty.reason == Validation::Gap);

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
  Validation slow;
  gLongRecheck = true;
  assert(!slow.Clean(0, 50, 50));
  slow.Record(0, 50, true, 1024);
  for (unsigned i = 51; i < 66; ++i) assert(slow.Clean(0, i, i));
  assert(!slow.Clean(0, 66, 66) && slow.reason == Validation::Periodic);
  slow.Record(0, 66, true, 1024);
  assert(!slow.Clean(1, 67, 67) && slow.reason == Validation::Page);
  slow.Record(1, 67, true, 1024);
  assert(!slow.Clean(1, 69, 69) && slow.reason == Validation::Gap);
  slow.Record(1, 69, true, 1024);
  assert(slow.Clean(1, 74, 70));
  gLongRecheck = false;
  assert(!slow.Clean(1, 74, 70) && slow.reason == Validation::Periodic);

  CheckSchedule schedule;
  assert(schedule.Assign(1, 8192) == 16);
  for (int i = 0; i < 15; ++i) schedule.Assign(1, 512);
  assert(schedule.Assign(1, 1024) == 15);
  assert(schedule.Assign(2, 1024) == 16);
  gCacheMode = 0;
  assert(!batch[0].Clean(1, 33, 33));
  gCacheMode = 1;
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

static void TestFrameOrder() {
  FrameOrder o;
  for (unsigned i = 0; i < 5; ++i) {
    o.Submit(11);
    o.Complete(i == 4 ? 12 : 11);
  }
  o.Transfer(13);
  assert(o.submitted == 5 && o.completed == 5 && o.transfers == 1);
  assert(o.BeforeSecond(o.submit_tick, 10));
  assert(o.BeforeSecond(o.complete_tick, 10));
  assert(!o.BeforeSecond(o.transfer_tick, 10));
  assert(o.BeforeSecond(1, 0xffffffffu));
  o = {};
  assert(!o.submitted && !o.completed && !o.transfers);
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

int main() {
  InterleavedTrace();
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
  TestProgramHash();
  TestPresentBoundary();
  TestFrameOrder();
  TestFlushTracking();
  TestStreamGroup();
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
  {
    for (unsigned n = 0; n < 4096; ++n) {
      assert(trace::Prefix(trace::Full, n, true) == n);
      assert(trace::Prefix(trace::Tiny, n, true) == (n > 3 ? 3 : n));
      for (auto m : {trace::Half, trace::Quarter}) {
        const auto k = trace::Prefix(m, n, true);
        assert(k <= n && (n < 3 || (k >= 3 && k % 3 == 0)));
        assert(trace::Prefix(m, n, false) <= n);
      }
    }
    trace::mode = trace::Quarter;
    assert(trace::DrawCount(120, true) == 30);
    assert(trace::DrawCount(24, true) == 6);
    ++trace::calls.uniforms;
    trace::DrawCount(24, true);
    ++trace::calls.program;
    trace::DrawCount(24, true);
    assert(trace::calls.vertices == 48 && trace::calls.adjacent == 2 &&
           trace::calls.unchanged == 1);
    trace::calls = {};
    trace::mode = trace::Live;
    trace::Reads reads;
    alignas(8) unsigned char data[8] = {1, 2, 3};
    assert(reads.Save(data + 1, 2));
    assert(reads.Save(data + 1, 2));
    assert(reads.Size() == 3);
    data[1] = 9;
    assert(!reads.Next(data, 2));
    assert(!reads.Next(data + 1, 1));
    auto* saved = reads.Next(data + 1, 2);
    assert(saved && saved[0] == 2 && saved[1] == 3);
    assert((reinterpret_cast<uintptr_t>(saved) & 7) == 1);
    assert(reads.Next(data + 1, 2) == saved);
    assert(reads.Done() && !reads.Next(data + 1, 2));
    reads.Rewind();
    assert(reads.Next(data + 1, 2) == saved);
    assert(!reads.Save(data, trace::Reads::limit + 1));
    const auto xy = State().regs[kRegViewportXY];
    trace::SaveParser();
    cmd[0] = 123;
    cmd[1] = (15u << 16) | kRegViewportXY;
    RunCommandList(0, 8);
    assert(State().regs[kRegViewportXY] == 123);
    trace::RestoreParser();
    assert(State().regs[kRegViewportXY] == xy);
    trace::mode = trace::Parse;
    cmd[1] = (15u << 16) | kRegDrawArrays;
    RunCommandList(0, 8);
    trace::mode = trace::Live;
    trace::RestoreParser();
  }
}
