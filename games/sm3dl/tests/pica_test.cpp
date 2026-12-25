#include <cassert>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <random>

#include "gpu/dirty_pages.h"
#include "gpu/fog_table.h"
#include "gpu/geometry.cpp"  // for its interpreter
#include "gpu/gpu.h"
#include "gpu/index_clusters.h"
#include "gpu/lookup.h"
#include "gpu/position_bound.h"
#include "gpu/program_hash.h"
#include "gpu/tev_shader_gen.h"
#include "gpu/texture_hash.h"
#include "gpu/vertex_cache.h"
#include "gpu/vertex_specializer.h"
#include "gpu/vshader_trans.h"

namespace sm3dl {
[[noreturn]] void Fatal(const char*, std::uint32_t) {
  std::abort();
}
}  // namespace sm3dl

using namespace sm3dl::gpu;

namespace sm3dl::gpu {
std::uint32_t cmd[130]{};

std::uint8_t* GuestPointer(std::uint32_t addr, std::uint32_t size) {
  assert(addr + size <= sizeof(cmd));
  return reinterpret_cast<std::uint8_t*>(cmd) + addr;
}

std::uint8_t* PhysicalPointer(std::uint32_t, std::uint32_t) {
  std::abort();
}

void FinishDraws() {}
void Draw(const PicaState&, bool) {
  std::abort();
}

}  // namespace sm3dl::gpu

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
  // The guard survives only next to a possible infinity.
  assert(TranslateVertexShader(key, &constants).find("picaMul((v0") != std::string::npos);
  state.code[0] = 0x4c000000 | (16u << 21);
  assert(TranslateVertexShader(key, &constants).find("picaMul") == std::string::npos);
  state.code[0] = 0x4c000000 | (127u << 12);
  state.code[1] = 0x4c000000 | (34u << 12);
  const auto packed = TranslateVertexShader(key, &constants);
  assert(constants.count == 2 && constants.source[0] == 95 && constants.source[1] == 2);
  assert(packed.find("uniform vec4 c[2]") != std::string::npos);
  assert(packed.find("c[95]") == std::string::npos);
  state.code[1] |= 1u << 19;
  const auto relative = TranslateVertexShader(key, &constants);
  assert(constants.count == 96 && constants.source[95] == 95);
  assert(relative.find("c[2 + a0.x]") != std::string::npos);

}

static std::size_t CountStr(const std::string& hay, const std::string& needle) {
  std::size_t count = 0;
  for (std::size_t pos = 0; (pos = hay.find(needle, pos)) != std::string::npos;
       pos += needle.size()) {
    ++count;
  }
  return count;
}

std::string FragmentOf(const FragmentKey& key) {
  VertexTail tail;
  return GenerateFragmentShader(key, &tail);
}

std::uint32_t VaryingsOf(const FragmentKey& key) {
  VertexTail tail;
  GenerateFragmentShader(key, &tail);
  return tail.varyings;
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
  assert(replace == k2 && VaryingsOf(replace) == 1);
  const auto simple = FragmentOf(replace);
  assert(simple.find("c2 = ") == std::string::npos &&
         simple.find("a2 = ") == std::string::npos);
  assert(simple.find("buffer") == std::string::npos &&
         simple.find("tex1") == std::string::npos);

  regs[0xc1] = 0;
  regs[0xc2] = 1 | (4u << 16);
  const auto mix = FragmentOf(MakeFragmentKey(regs));
  assert(mix.find("vec4(tex0.rgb * tex1.rgb, ") != std::string::npos);
  // mix(tex1.a, tex0.a, tex2.a)
  assert(mix.find("tex2.a * (tex0.a - tex1.a) + tex1.a") != std::string::npos);
  std::ofstream("mix.frag") << mix;
  regs[0xc0] = 0x05550043;
  regs[0xc2] = 7 | (4u << 16);
  regs[0xc4] = 1u << 16;
  const auto dot = MakeFragmentKey(regs);
  assert(FragmentTexCoordMask(dot) == 3);
  const auto dot_source = FragmentOf(dot);
  assert(dot_source.find("gl_FragColor = vec4(vec3(f0), f0 * 2.0);") != std::string::npos);
  std::ofstream("dot.frag") << dot_source;

  regs[0xd0] = 0x000d000d;  // delayed buffer, across a pass-through stage
  auto buffered = FragmentOf(MakeFragmentKey(regs));
  std::ofstream("buffer.frag") << buffered;
  regs[kRegLightingEnable0] = 1;
  regs[kRegLightConfig] = (1u << 28) | (2u << 22);
  regs[kRegTexUnitConfig] = 4;
  assert(VaryingsOf(MakeFragmentKey(regs)) == 0);  // no stage reads the light
  regs[0xf8] = 0x000f0001;
  const auto lit = MakeFragmentKey(regs);
  assert((VaryingsOf(lit) & 7) == 4 && (VaryingsOf(lit) & kVaryTangent));
  assert(FragmentOf(lit).find("texture2D(u_tex2") !=
         std::string::npos);
  regs[kRegAlphaTest] = 1;
  assert(VaryingsOf(MakeFragmentKey(regs)) == 0);
  assert(FragmentOf(MakeFragmentKey(regs)).find("discard;") !=
         std::string::npos);
}

// Whole-burst paths against the same words written one at a time.
void BurstShapes() {
  auto write = [](std::uint32_t id, std::uint32_t word) {
    cmd[0] = word;
    cmd[1] = (15u << 16) | id;
    RunCommandList(0, 8);
  };
  std::mt19937 rng(5);
  for (int round = 0; round < 12; ++round) {
    std::uint32_t table[256];
    for (auto& w : table) w = rng() & 0xffffff;
    write(kRegLightIndex, 5 << 8);
    for (const auto w : table) write(kRegLightData0, w);
    const auto row = State().light_rows[6];
    for (int repeat = 0; repeat < 3; ++repeat) {
      write(kRegLightIndex, 6 << 8);
      for (int half = 0; half < 2; ++half) {
        cmd[0] = table[128 * half];
        cmd[1] = (127u << 20) | (15u << 16) | kRegLightData0;
        std::memcpy(cmd + 2, table + 128 * half + 1, 127 * 4);
        RunCommandList(0, 130 * 4);
        // Copied before the list's memory can be reused.
        assert(!std::memcmp(State().lighting_lut[6] + 128 * half, table + 128 * half, 512));
      }
      assert(State().regs[kRegLightIndex] == 6 << 8);
      assert(State().light_hash[6][0] && State().light_hash[6][1]);
    }
    assert(!std::memcmp(State().lighting_lut[5], State().lighting_lut[6], 1024));
    assert(State().light_rows[6] == row + 2);
    write(kRegLightIndex, (6 << 8) + 9);
    write(kRegLightData0, table[9] ^ 1);
    assert(!State().light_hash[6][0] && State().lighting_lut[6][9] == (table[9] ^ 1));
  }

  // An index and its vector in one command, with and without the GS mirror.
  for (std::uint32_t mode : {0u, 1u}) {
    write(kRegGeostageConfig, 0);
    write(kRegVsComMode, mode);
    for (std::uint32_t f32 : {0u, 1u << 31}) {
      const std::uint32_t n = f32 ? 4 : 3;
      std::uint32_t words[4];
      for (auto& w : words) w = rng() & 0x7f7fffff;
      write(kRegVsFloatUniformIndex, f32 | 40);
      for (std::uint32_t i = 0; i < n; ++i) write(kRegVsFloatUniformData0 + i, words[i]);
      cmd[0] = f32 | 41;
      cmd[1] = (1u << 31) | (n << 20) | (15u << 16) | kRegVsFloatUniformIndex;
      std::memcpy(cmd + 2, words, sizeof(words));
      const float old = State().gs_uniforms[41][0];
      RunCommandList(0, 24);
      const auto& st = State();
      assert(!std::memcmp(st.uniforms[40], st.uniforms[41], 16));
      if (mode) {
        assert(!std::memcmp(&old, &st.gs_uniforms[41][0], 4));
      } else {
        assert(!std::memcmp(st.uniforms[41], st.gs_uniforms[41], 16));
        assert(st.regs[kRegGsFloatIndex] == st.regs[kRegVsFloatUniformIndex]);
      }
      assert((st.regs[kRegVsFloatUniformIndex] & 127) == 42);
      for (std::uint32_t i = 0; i < n; ++i)
        assert(st.regs[kRegVsFloatUniformData0 + i] == words[i]);
    }
  }
  write(kRegVsComMode, 0);

  // The program hash depends on the content only, not on how it got there.
  write(kRegVsCodeOffset, 100);
  for (int i = 0; i < 8; ++i) write(kRegVsCodeData0, 0x1000 + i);
  const std::uint64_t hash = std::uint64_t{State().code_hash[0]} << 32 | State().code_hash[1];
  write(kRegVsCodeOffset, 103);
  write(kRegVsCodeData0, 77);
  assert((std::uint64_t{State().code_hash[0]} << 32 | State().code_hash[1]) != hash);
  write(kRegVsCodeOffset, 100);
  cmd[0] = 0x1000;
  cmd[1] = (7u << 20) | (15u << 16) | kRegVsCodeData0;
  for (int i = 1; i < 8; ++i) cmd[1 + i] = 0x1000 + i;
  RunCommandList(0, 40);
  assert((std::uint64_t{State().code_hash[0]} << 32 | State().code_hash[1]) == hash);
}

// Lit materials the fast path covers, written out for the GLSL validator.
// Materials as the game writes them, for the GLSL validator to link.
void Materials() {
  const std::uint32_t code[] = {0x4c000000, 0x4c020000, 0x4c040000, 0x4c060000, 0x88000000};
  const std::uint32_t swizzle[] = {0x36f};
  VertexShaderKey vs{};
  vs.code = code;
  vs.swizzle = swizzle;
  vs.output_mask = vs.input_mask = 15;
  vs.outmap[0] = 0x03020100;
  vs.outmap[1] = 0x07060504;
  vs.outmap[2] = 0x0b0a0908;
  vs.outmap[3] = 0x1f141312;
  std::mt19937 rng(9);
  const std::uint32_t sources[] = {0, 1, 2, 3, 4, 5, 13, 14, 15};
  const std::uint32_t color[] = {0, 1, 2, 3, 4, 5, 8, 9, 12, 13};
  const std::uint32_t ops[] = {0, 1, 2, 3, 4, 5, 6, 8, 9, 7};
  const auto pick = [&](const auto& list, unsigned n) { return list[rng() % n]; };
  for (int number = 0; number < 220; ++number) {
    // The last ones shape alpha from vertex and texture alpha alone.
    const bool edges = number >= 160;
    std::uint32_t regs[kRegCount]{};
    regs[kRegTexUnitConfig] = 7;
    const std::uint32_t lit = edges ? 0 : rng() % 3;
    regs[kRegLightingEnable0] = lit != 0;
    regs[kRegLightConfig] = (rng() % 2 << 28) | (2u << 22) | (8u << 4) | (rng() & 12);
    // Attenuation sends a material down the general path.
    regs[kRegLightDisable] = (lit == 2 && rng() % 4 ? 1u << 24 : 0) | (7u << 20) | (1u << 8);
    regs[kRegLight0 + 9] = rng() & 15;
    regs[kRegLightInput] = pick(std::array{0u, 0x2010u, 0x3123u, 0x3005u}, 4);
    regs[kRegLightAbs] = rng() & 0x2222;
    for (int i = 0; i < 3; ++i) regs[kRegLight0 + i] = rng() % 3 ? 0x0ff3fcff : 0;
    regs[kRegTexEnvUpdateBuffer] = (rng() & 0xff00) | pick(std::array{0u, 1u, 5u, 7u, 0x10005u}, 5);
    regs[kRegAlphaTest] = rng() % 2 ? 0 : 1 | (rng() % 8) << 4 | 128 << 8;
    if (edges) regs[kRegTexEnvUpdateBuffer] = rng() & 0xff00, regs[kRegAlphaTest] = 0;
    const int stages = 1 + rng() % 6;
    for (int i = 0; i < 6; ++i) {
      auto* s = regs + (i < 4 ? 0xc0 + 8 * i : 0xf0 + 8 * (i - 4));
      s[0] = 0x000f000f;
      if (i >= stages) continue;
      s[0] = s[1] = 0;
      for (int n = 0; n < 3; ++n) {
        s[0] |= pick(sources, 9) << (4 * n) | pick(sources, 9) << (16 + 4 * n);
        s[1] |= pick(color, 10) << (4 * n) | rng() % 8 << (12 + 4 * n);
      }
      s[2] = pick(ops, 10) | pick(ops, 6) << 16;
      if (edges) {
        s[1] &= 0x111fff;
        s[2] = 1 | pick(std::array{0u, 1u, 2u, 3u, 4u, 5u, 8u, 9u}, 8) << 16;
      }
      s[3] = rng();
      s[4] = rng() % 3 | (rng() % 3) << 16;
    }
    const auto key = MakeFragmentKey(regs);
    VertexTail tail;
    const auto name = "material" + std::to_string(number);
    const auto fragment = GenerateFragmentShader(key, &tail);
    assert(CountStr(fragment, "varying ") <= 8);
    std::ofstream(name + ".frag") << fragment;
    std::ofstream(name + ".vert")
        << TranslateVertexShader(vs, nullptr, tail);
    std::ofstream words(name + ".regs");
    for (std::uint32_t r : regs) words << r << "\n";
  }

  // A lit, normal mapped surface with a highlight and fog: three reads, and
  // products with vertex values for the rest.
  std::uint32_t regs[kRegCount]{};
  regs[kRegTexUnitConfig] = 7;
  regs[kRegLightingEnable0] = 1;
  regs[kRegLightConfig] = (1u << 28) | (2u << 22) | (8u << 4);
  regs[kRegLightDisable] = (1u << 24) | (7u << 20) | (1u << 8);
  regs[kRegLight0] = regs[kRegLight0 + 2] = 0x0ff3fcff;
  regs[kRegTexEnvUpdateBuffer] = 5;
  regs[0xc0] = 0x00030013;  // tex0 * primary
  regs[0xc2] = 1;
  regs[0xc8] = 0x000f0f42;  // secondary * tex1 + previous
  regs[0xca] = 8;
  for (std::uint32_t i = 2; i < 6; ++i) regs[i < 4 ? 0xc0 + 8 * i : 0xf0 + 8 * (i - 4)] = 0x000f000f;
  auto source = FragmentOf(MakeFragmentKey(regs));
  assert(CountStr(source, "texture2D(") == 3 && CountStr(source, "min(") == 2);
  assert(source.find("vec3(tex2.rg, 1.0)") != std::string::npos);
  regs[kRegLight0 + 2] = 0;  // a black light has no use for the map
  source = FragmentOf(MakeFragmentKey(regs));
  assert(source.find("tex2") == std::string::npos);
}

void Splines() {
  float y[256];
  const auto worst = [&](const Spline& s, float x0, float dx) {
    float d = 0;
    for (int i = 0; i < 256; ++i) d = std::max(d, std::abs(s.At(x0 + i * dx) - y[i]));
    return d;
  };
  for (float& v : y) v = 0.25f;
  assert(worst(FitSpline(y, 256, 0, 1 / 255.f), 0, 1 / 255.f) < 1e-5f);
  for (int i = 0; i < 256; ++i) y[i] = i < 100 ? 0 : i < 140 ? (i - 100) / 40.f : 1;
  assert(worst(FitSpline(y, 256, -1, 2 / 255.f), -1, 2 / 255.f) < 1e-3f);
  for (int i = 0; i < 256; ++i) y[i] = std::pow(i / 255.f, 8.f);
  const auto s = FitSpline(y, 256, 0, 1 / 255.f);
  assert(worst(s, 0, 1 / 255.f) < 0.05f);
  assert(s.At(-1) == y[0] && std::abs(s.At(2) - 1) < 1e-5f);
  assert(AlphaReference(6, 128) == 128.5f / 255 && AlphaReference(7, 128) == 127.5f / 255);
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
  const auto bone = State().uniform_versions[kPaletteBase];
  const std::uint32_t u0 = State().uniform_generation;
  const std::uint32_t s0 = State().static_uniform_generation;
  cmd[0] = 0x3F000000u;
  cmd[1] = (2u << 20) | (15u << 16) | kRegVsFloatUniformData0;
  cmd[2] = 0u;
  cmd[3] = 0u;
  cmd[4] = 0u;
  cmd[5] = 0u;
  RunCommandList(0, 24);
  assert(State().uniform_generation == u0 + 1);
  assert(State().static_uniform_generation == s0 + 1);

  // Rewriting identical bits must still advance the cursor.
  cmd[0] = 5;
  cmd[1] = (15u << 16) | kRegVsFloatUniformIndex;
  RunCommandList(0, 8);
  cmd[0] = 0x3f000000;
  cmd[1] = (2u << 20) | (15u << 16) | kRegVsFloatUniformData0;
  RunCommandList(0, 16);
  assert(State().regs[kRegVsFloatUniformIndex] == 6);
  assert(State().uniform_generation == u0 + 1);

  // Float24 upload into the bone palette leaves the static generation alone.
  cmd[0] = kPaletteBase;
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
  assert(State().uniform_versions[kPaletteBase] == bone + 1);
  assert(State().uniform_generation == u0 + 2);
  assert(State().static_uniform_generation == s0 + 1);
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

  assert(st.regs[kRegVsFloatUniformIndex] == 1);
  assert(st.regs[kRegGsFloatIndex] == 1);
  assert(u_gen > s_gen);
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
  assert(pages.Stamp(0, 1) && pages.Stamp(4096, 1));
  assert(!pages.Stamp(8192, 1));
  auto version = pages.Stamp(4095, 2);
  pages.Mark(8192, 1);
  assert(pages.Stamp(4095, 2) == version);
  pages.Mark(5000, 1);
  assert(pages.Stamp(4095, 2) != version);
  pages.Mark(0, ~0u);
  assert(pages.Stamp(0xf0000000, 1) != 0);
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
    // One of eight at first, then ever fewer: the period doubles.
    assert(i <= 8 ? due == 1 : due <= 1);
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
    assert(due <= 1);
  }
  // Settles at one check in 32 frames, and starts over after a change.
  unsigned checks = 0;
  for (unsigned frame = 33; frame <= 224; ++frame) {
    if (batch[0].Clean(1, frame, frame)) continue;
    batch[0].Record(1, frame, true, 1024);
    checks += frame > 160;
  }
  assert(checks == 2);
  batch[0].Record(2, 224, false, 1024);
  batch[0].Record(2, 225, true, 1024);
  unsigned until = 226;
  while (batch[0].Clean(2, until, until)) ++until;
  assert(until <= 233);

  // Flushing most of the heap says nothing, but a refilled buffer is noticed.
  std::vector<std::uint32_t> words(1000, 7);
  const auto before = pages.Version(words.data(), 4000);
  const auto stamp = pages.Stamp(4096, 4000);
  pages.MarkFlush(0, 4u << 20);
  assert(pages.Stamp(4096, 4000) == stamp && pages.Version(words.data(), 4000) == before);
  pages.MarkFlush(4096, 64);
  assert(pages.Stamp(4096, 4000) != stamp);
  const auto clean = pages.Version(words.data(), 4000);
  for (auto& w : words) w = 9;
  assert(pages.Version(words.data(), 4000) != clean);
  // Any size and alignment stays inside the range.
  const auto* bytes = reinterpret_cast<const std::uint8_t*>(words.data());
  for (unsigned at = 0; at < 4; ++at)
    for (unsigned n = 0; n < 80; ++n) (void)pages.Version(bytes + at, n);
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
    return TranslateVertexShader(vs, &c, VertexTail{mask, {}, {}, {}});
  };
  const auto lit = translate(kVaryNormal);
  assert(lit.find("vec3 lN = ") != std::string::npos &&
         lit.find("r0.z = ") != std::string::npos);
  // Splat x in the final position read, leaving y and z dead.
  code[3] = 0x4c010005;
  const auto unlit = translate(0);
  assert(unlit.find("lN") == std::string::npos &&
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

  // Its rows are the clip matrix, and give the same boxes.
  std::uint8_t rows[4];
  assert(FindClipRows(key, slice, rows));
  {
    std::mt19937 rng(3);
    std::uniform_real_distribution<float> any(-4, 4);
    for (int round = 0; round < 200; ++round) {
      float u[96][4], a[4][4], b[4][4], lo[3], hi[3];
      for (auto& row : u) for (float& x : row) x = any(rng);
      for (int i = 0; i < 3; ++i) lo[i] = any(rng), hi[i] = lo[i] + std::abs(any(rng));
      const float* at[4];
      for (int i = 0; i < 4; ++i) assert(rows[i] == i), at[i] = u[rows[i]];
      assert(ClipOfBox(slice, u, lo, hi, a) && ClipOfRows(at, lo, hi, b));
      for (int i = 0; i < 16; ++i) assert(std::abs(a[i / 4][i % 4] - b[i / 4][i % 4]) < 1e-4f);
    }
    const float nan = std::nanf("");
    const float bad[4] = {1, nan, 0, 0}, zero[3] = {}, one[3] = {1, 1, 1};
    const float* at[4] = {bad, bad, bad, bad};
    float out[4][4];
    assert(!ClipOfRows(at, zero, one, out));
  }

  float c[96][4]{};
  for (int i = 0; i < 4; ++i) c[i][i] = 1;
  const float in_lo[3] = {-0.5f, -0.5f, 0}, in_hi[3] = {0.5f, 0.5f, 0};
  FogPlane fog{1, -0.5f};
  assert(ClassifyBox(slice, c, in_lo, in_hi, 0, &fog) == Coverage::Visible && fog.clear);
  c[2][3] = 0.5f;
  assert(ClassifyBox(slice, c, in_lo, in_hi, 0, &fog) == Coverage::Visible && !fog.clear);
  c[2][3] = 0;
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

// An IF whose body returns early: JMPC over a block ending in a JMPU past the
// code that follows it.
void EarlyReturn() {
  std::uint32_t code[kShaderCodeWords]{};
  std::uint32_t swizzle[128]{};
  swizzle[0] = 0x36f;
  const auto mov = [](std::uint32_t uniform) { return 0x4c000000 | uniform << 12; };
  code[0] = (0x2cu << 26) | (1u << 25) | (2u << 22) | (3u << 10);  // to 3
  code[1] = mov(32);
  code[2] = (0x2du << 26) | (4u << 10);  // JMPU b0 to 4
  code[3] = mov(33);
  code[4] = 0x88000000;
  VertexShaderKey key{};
  key.code = code;
  key.swizzle = swizzle;
  key.output_mask = key.input_mask = 1;
  key.outmap[0] = 0x03020100;
  key.bools = 1;
  const auto taken = TranslateVertexShader(key);
  assert(taken.find("} else {") != std::string::npos);
  std::ofstream("early_return.vert") << taken;
  key.bools = 0;
  assert(TranslateVertexShader(key).find("} else {") == std::string::npos);
}

void FixedInputs() {
  // MOV o0, v1 with v0 and v1 enabled, v1 a register constant.
  const std::uint32_t code[] = {0x4c000000 | (1u << 12), 0x88000000};
  const std::uint32_t swizzle[] = {0x36f};
  VertexShaderKey key{};
  key.code = code;
  key.swizzle = swizzle;
  key.output_mask = 1;
  key.input_mask = 3;
  key.outmap[0] = 0x03020100;
  key.fixed_mask = 2;
  const auto shader = TranslateVertexShader(key);
  assert(shader.find("uniform vec4 v1;") != std::string::npos);
  assert(shader.find("attribute") == std::string::npos);
  std::ofstream("fixed_input.vert") << shader;
}

// Builds random structured programs out of small integers, so that branches on
// uniforms, vertex data and mixtures of both all occur.
struct RandomProgram {
  std::mt19937 rng;
  PicaState& state;
  std::uint32_t size = 0, subroutine = 3000;
  bool direct = false;  // no relative reads

  std::uint32_t Pick(std::uint32_t n) { return rng() % n; }
  void Push(std::uint32_t word) { state.code[size++] = word; }
  std::uint32_t Source(bool wide) {
    const auto kind = Pick(wide ? 4 : 2);
    return kind == 0 ? Pick(4) : kind == 1 ? 16 + Pick(5) : 32 + Pick(12);
  }

  void Instruction() {
    static constexpr std::uint32_t kOps[] = {0, 1, 2, 3, 8, 8, 9, 10, 11, 12, 13, 14,
                                             0x13, 0x13, 0x13, 0x18, 0x1a, 0x1b};
    const auto kind = Pick(10);
    const auto wide = Source(true), narrow = Source(false);
    const auto rel = wide >= 32 && !direct && !Pick(3) ? Pick(4) : 0;
    if (kind < 2) {
      Push((0x2eu << 26) | Pick(6) << 24 | Pick(6) << 21 | rel << 19 | wide << 12 |
           narrow << 7 | Pick(32));
    } else if (kind == 2) {
      Push((0x12u << 26) | wide << 12 | Pick(32));
    } else if (kind == 3) {
      const auto dest = Pick(4) ? 16 + Pick(5) : Pick(3);
      const bool inverted = Pick(2);
      Push((inverted ? 0x30u : 0x38u) << 26 | dest << 24 | rel << 22 | narrow << 17 |
           Source(false) << (inverted ? 12 : 5) | wide << (inverted ? 5 : 10) | Pick(32));
    } else {
      const auto op = kOps[Pick(std::size(kOps))];
      const auto dest = Pick(4) ? 16 + Pick(5) : Pick(3);
      const bool inverted = op >= 0x18;
      Push(op << 26 | dest << 21 | rel << 19 | wide << (inverted ? 7 : 12) |
           narrow << (inverted ? 14 : 7) | Pick(32));
    }
  }

  // Scale, then up to three matrices, as model programs treat a position.
  void Transform() {
    const auto input = Pick(4), row = 33 + Pick(3);
    std::uint32_t from = 16 + Pick(5);
    Push(Pick(2) ? 0x4c000000 | from << 21 | input << 12 | 32
                 : 0x20000000 | from << 21 | row << 12 | input << 7 | 32);
    if (Pick(2)) Push(from << 21 | row << 12 | from << 7 | 32);
    for (auto n = 1 + Pick(3); n--;) {
      const auto to = n || Pick(2) ? 16 + (from - 15) % 5 : Pick(3);
      const auto base = 32 + Pick(8);
      for (std::uint32_t l = 0; l < 4; ++l) {
        if (l == 3 && Pick(2)) {
          Push(0x4c000000 | to << 21 | row << 12 | (36));
        } else {
          Push((Pick(5) ? 2u : 1u) << 26 | to << 21 | (base + l) << 12 | from << 7 | (33 + l));
        }
      }
      from = to;
      if (to < 16) break;
    }
  }

  void Block(int depth, bool loop) {
    for (auto n = 1 + Pick(5); n--;) {
      const auto kind = depth < 4 ? Pick(12) : 11;
      const auto condition = Pick(4) << 24 | Pick(4) << 22;
      const auto at = size;
      if (kind < 4) {
        Push(0);
        Block(depth + 1, loop);
        const auto dest = size;
        if (Pick(2)) Block(depth + 1, loop);
        state.code[at] = (kind ? 0x28u << 26 | condition : 0x27u << 26 | Pick(4) << 22) |
                         dest << 10 | (size - dest);
      } else if (kind == 4) {
        Push(0);
        Block(depth + 1, loop);
        state.code[at] = 0x2cu << 26 | condition | size << 10;
      } else if (kind == 5) {  // if/else built from jumps
        Push(0);
        Block(depth + 1, loop);
        const auto jump = size;
        Push(0);
        state.code[at] = 0x2cu << 26 | condition | size << 10;
        Block(depth + 1, loop);
        state.code[jump] = 0x2du << 26 | Pick(4) << 22 | size << 10 | Pick(2);
      } else if (kind == 6 && !loop) {
        Push(0);
        Block(depth + 1, true);
        state.code[at] = 0x29u << 26 | Pick(4) << 22 | (size - 1) << 10;
      } else if (kind == 7) {
        const auto main = size;
        size = subroutine;
        subroutine += 200;
        const auto start = size;
        for (auto m = 1 + Pick(3); m--;) Instruction();
        if (!Pick(4)) Push(0x88000000);
        const auto length = size - start;
        size = main;
        Push((0x24u + Pick(3)) << 26 | condition | start << 10 | length);
      } else if (kind == 8 && !Pick(4)) {
        Push(0x88000000);
      } else if (kind == 8 && loop) {
        Push((0x20u + 3 * Pick(2)) << 26 | condition);
      } else if (kind == 9) {
        Transform();
      } else {
        Instruction();
      }
    }
  }
};

void SpecializedPrograms() {
  static PicaState state;
  const auto small = [](std::mt19937& rng) { return float(int(rng() % 5) - 1); };
  std::uint32_t folded = 0, refused = 0, shorter = 0, forward = 0, dependent = 0;
  for (std::uint32_t seed = 0; seed < 6000; ++seed) {
    state = {};
    RandomProgram program{std::mt19937(seed), state};
    auto& rng = program.rng;
    for (auto& row : state.uniforms) {
      for (auto& x : row) x = small(rng);
    }
    for (auto& d : state.swizzle) d = (rng() & 0x7fffffef) | (rng() % 3 ? 15 : rng() % 16);
    state.swizzle[32] = 0x36f | 0x1bu << 14;
    for (int l = 0; l < 4; ++l) state.swizzle[33 + l] = 0x360 | 0x1bu << 14 | 8 >> l;
    program.direct = rng() % 2;
    state.regs[0x2b0] = rng() & 15;
    for (int i = 1; i < 5; ++i) state.regs[0x2b0 + i] = rng() % 3 | (rng() % 4) << 8 | 1 << 16;
    while (program.size < 12) program.Block(0, false);
    program.Push(0x88000000);
    if (program.subroutine > 4000 || program.size > 2900) continue;

    VertexShaderKey key{};
    key.code = state.code;
    key.swizzle = state.swizzle;
    key.bools = state.regs[0x2b0];
    for (int i = 0; i < 4; ++i) key.ints[i] = state.regs[0x2b1 + i];
    key.output_mask = 7;
    key.outmap[0] = 0x03020100;
    key.outmap[1] = 0x0b0a0908;
    key.outmap[2] = 0x1f1f0d0c;
    key.input_mask = 15;
    DrawConstants draw;
    draw.uniforms = state.uniforms;
    draw.fixed_mask = rng() & 15;
    draw.implied_w = rng() & 15 & ~draw.fixed_mask;
    float fixed[4][4];
    for (auto& row : fixed) {
      for (auto& x : row) x = small(rng);
    }
    for (int i = 0; i < 4; ++i) draw.fixed[i] = fixed[i];
    const std::uint32_t varyings = rng() % 2 ? kAllVaryings : kVaryColor;
    SpecializedVertex result;
    if (!SpecializeVertex(key, draw, varyings, &result)) { ++refused; continue; }
    assert(result.Matches(draw));
    static PicaState rewritten;
    rewritten = state;
    std::copy(result.swizzle.begin(), result.swizzle.end(), rewritten.swizzle);
    folded += result.derived.count;
    std::copy(result.code.begin(), result.code.end(), rewritten.code);
    shorter += result.code.size() < program.size;
    dependent += !result.dependencies.empty();
    forward += std::none_of(result.code.begin(), result.code.end(),
                            [](std::uint32_t w) { return (w >> 26) == 0x28; });

    // Constants outside the dependencies may change without a new translation.
    for (int round = 0; round < 3; ++round) {
      if (round) {
        std::vector<bool> pinned(4 * 112);
        for (const auto& d : result.dependencies) pinned[d.lane] = true;
        for (int lane = 0; lane < 4 * 96; ++lane) {
          if (!pinned[lane]) state.uniforms[lane / 4][lane % 4] = small(rng);
        }
        for (int lane = 0; lane < 16; ++lane) {
          if (!pinned[4 * 96 + lane]) fixed[lane / 4][lane % 4] = small(rng);
        }
        std::memcpy(rewritten.uniforms, state.uniforms, sizeof(state.uniforms));
        assert(result.Matches(draw));
      }
      float rows[DerivedRows::kMaxRows][4];
      result.derived.Evaluate(state.uniforms, rows);
      for (std::uint32_t i = 0; i < result.derived.count; ++i) {
        std::memcpy(rewritten.uniforms[result.derived_row[i]], rows[i], 16);
      }
      Machine a{state, nullptr}, b{rewritten, nullptr};
      for (int i = 0; i < 4; ++i) {
        for (int l = 0; l < 4; ++l) {
          a.input[i].v[l] = b.input[i].v[l] =
              draw.fixed_mask & (1u << i)              ? fixed[i][l]
              : l == 3 && draw.implied_w & (1u << i) ? 1.f
                                                     : small(rng);
        }
      }
      assert(a.Run(0, 4096) == Machine::End && b.Run(0, 4096) == Machine::End);
      for (int reg = 0; reg < (varyings == kVaryColor ? 2 : 3); ++reg) {
        for (int l = 0; l < (reg == 2 ? 2 : 4); ++l) {
          const float x = a.out[reg].v[l], y = b.out[reg].v[l];
          if (!(x == y || (x != x && y != y))) {
            std::fprintf(stderr, "seed %u round %d o%d.%d: %g, specialized %g\n", seed, round,
                         reg, l, x, y);
            std::abort();
          }
        }
      }
    }
    if (seed < 40) {
      key.code = result.code.data();
      key.swizzle = result.swizzle.data();
      VertexConstants constants;
      std::ofstream("specialized" + std::to_string(seed) + ".vert")
          << TranslateVertexShader(key, &constants, VertexTail{varyings, {}, {}, {}});
    }
  }
  assert(refused < 5 && folded > 300 && shorter > 2000 && forward > 300 && dependent > 1000);
}

void ClusterCulling() {
  std::mt19937 rng(7);
  const auto real = [&](float lo, float hi) {
    return std::uniform_real_distribution<float>(lo, hi)(rng);
  };
  std::uint32_t skipped = 0, empty = 0, split = 0, chosen[2] = {};
  for (int mesh = 0; mesh < 60; ++mesh) {
    // A bumpy grid; mesh 0 collapses to one point, which no split separates.
    const std::uint32_t side = mesh % 2 ? 15 : 40;
    const bool shorts = side > 16;
    std::vector<float> positions;
    for (std::uint32_t v = 0; v < side * side; ++v) {
      const float scale = mesh ? 10.f : 0.f;
      positions.push_back(scale * (v % side) + 3);
      positions.push_back(mesh ? real(-20, 20) : 1);
      positions.push_back(scale * (v / side) - 5);
    }
    std::vector<std::uint8_t> indices;
    std::vector<std::array<std::uint32_t, 3>> expected, actual;
    const auto add = [&](std::uint32_t a, std::uint32_t b, std::uint32_t c) {
      expected.push_back({a, b, c});
      for (const auto i : {a, b, c}) {
        indices.push_back(i & 255);
        if (shorts) indices.push_back(i >> 8);
      }
    };
    for (std::uint32_t y = 0; y + 1 < side; ++y) {
      for (std::uint32_t x = 0; x + 1 < side; ++x) {
        const auto v = y * side + x;
        add(v, v + 1, v + side);
        add(v + 1, v + side + 1, v + side);
      }
    }
    const auto count = std::uint32_t(3 * expected.size());
    IndexClusters clusters;
    const bool regroup = mesh % 3;
    clusters.Build(indices.data(), count, shorts, positions, regroup);
    assert(clusters.boxes.back().end == count);
    assert(clusters.indices.size() == (regroup ? indices.size() : 0));
    // What the element buffer holds: the original order, then the new one.
    auto buffer = indices;
    buffer.insert(buffer.end(), clusters.indices.begin(), clusters.indices.end());
    const std::uint32_t entries = buffer.size() / (shorts ? 2 : 1);
    for (std::uint32_t t = 0; t < entries / 3; ++t) {
      std::array<std::uint32_t, 3> triangle;
      for (int k = 0; k < 3; ++k) {
        const auto at = 3 * t + k;
        triangle[k] = shorts ? buffer[2 * at] + 256u * buffer[2 * at + 1] : buffer[at];
      }
      actual.push_back(triangle);
    }
    std::vector sorted(actual.end() - count / 3, actual.end());
    std::sort(sorted.begin(), sorted.end());
    std::sort(expected.begin(), expected.end());
    assert(sorted == expected);

    for (int view = 0; view < 50; ++view) {
      float clip[4][4];  // {constant, x, y, z}: a perspective of a random turn
      const float yaw = real(0, 6.28f), c = std::cos(yaw), s = std::sin(yaw);
      const float eye[3] = {real(-100, 500), real(5, 60), real(-100, 500)};
      const float axes[3][3] = {{c, 0, s}, {0, 1, 0}, {-s, 0, c}};
      for (int row = 0; row < 4; ++row) {
        const float* axis = axes[row == 3 ? 2 : row];
        const float scale = row < 2 ? 1.5f : 1.f;
        clip[row][0] = 0;
        for (int i = 0; i < 3; ++i) {
          clip[row][1 + i] = scale * axis[i];
          clip[row][0] -= scale * axis[i] * eye[i];
        }
      }
      IndexClusters::Range ranges[IndexClusters::kMaxRanges];
      const auto n = clusters.Select(clip, ranges);
      assert(n <= IndexClusters::kMaxRanges);
      const std::uint32_t base = n && ranges[0].first >= count ? count : 0;
      chosen[base != 0] += n != 0;
      std::vector<bool> drawn(count / 3);
      std::uint32_t total = 0, end = base;
      for (std::uint32_t i = 0; i < n; ++i) {
        assert(ranges[i].first >= end && ranges[i].count && ranges[i].count % 3 == 0);
        end = ranges[i].first + ranges[i].count;
        assert(end <= base + count);
        total += ranges[i].count;
        for (auto t = ranges[i].first / 3; t < end / 3; ++t) drawn[t - base / 3] = true;
      }
      skipped += count - total;
      empty += !n;
      split += n > 1;
      for (std::uint32_t t = 0; t < count / 3; ++t) {
        if (drawn[t]) continue;
        // Skipped, so one plane must have all three corners on its far side.
        bool outside[5] = {true, true, true, true, true};
        for (const auto v : actual[t + base / 3]) {
          float p[4];
          for (int row = 0; row < 4; ++row) {
            p[row] = clip[row][0];
            for (int i = 0; i < 3; ++i) p[row] += clip[row][1 + i] * positions[3 * v + i];
          }
          outside[0] &= p[0] > p[3];
          outside[1] &= -p[0] > p[3];
          outside[2] &= p[1] > p[3];
          outside[3] &= -p[1] > p[3];
          outside[4] &= p[3] < 0;
        }
        assert(outside[0] || outside[1] || outside[2] || outside[3] || outside[4]);
      }
    }
  }
  assert(skipped > 1000000 && empty > 100 && split > 100 && chosen[0] > 100 &&
         chosen[1] > 100);
}

int main() {
  EarlyReturn();
  FixedInputs();
  SpecializedPrograms();
  ClusterCulling();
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
  FragmentCanonicalization();
  Uploads();
  BurstShapes();
  Materials();
  Splines();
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
  for (std::uint32_t i = 1; i < 6; ++i) regs[i < 4 ? 0xc0 + 8 * i : 0xf0 + 8 * (i - 4)] = 0x000f000f;
  auto cube = FragmentOf(MakeFragmentKey(regs));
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
    auto source = FragmentOf(key);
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
