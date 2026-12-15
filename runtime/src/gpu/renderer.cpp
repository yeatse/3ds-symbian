// PICA draw calls on GLES2: render targets as FBOs, generated programs,
// guest vertex arrays with bounded static buffer reuse, fixed-function
// state mapped to GL.

#include "gpu/renderer.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

#include <EGL/egl.h>
#include <e32debug.h>

#include "gpu/geometry.h"
#include "gpu/dirty_pages.h"
#include "gpu/program_hash.h"
#include "gpu/gpu.h"
#include "gpu/trace.h"
#include "gpu/stream_group.h"
#include "gpu/lookup.h"
#include "gpu/perf_stats.h"
#include "gpu/shader_dump.h"
#include "gpu/tev_shader_gen.h"
#include "gpu/vertex_cache.h"
#include "gpu/vshader_trans.h"
#include "cpu_profile.h"
#include "runtime.h"

namespace oot3d::gpu {

namespace {

using std::uint32_t;

uint32_t Bits(uint32_t v, uint32_t pos, uint32_t len) {
  return (v >> pos) & ((1u << len) - 1);
}

void LogOnce(bool* logged, const char* what, uint32_t value) {
  if (!*logged) {
    *logged = true;
    RDebug::Printf("OOT3D gpu %s 0x%x", what, value);
  }
}

struct Target {
  uint8_t* color = nullptr;  // host address of the color buffer
  uint8_t* depth = nullptr;
  uint32_t width = 0;
  uint32_t height = 0;
  uint32_t fb_width = 0;
  uint32_t fb_height = 0;
  uint32_t scale_x = 1;
  uint32_t color_format = 0;
  uint32_t depth_format = 0;
  bool is_bottom = false;
  bool drawn_this_frame = false;
  bool has_rendered = false;
  GLuint fbo = 0;
  GLuint texture = 0;
  GLuint depth_rb = 0;
};

struct Alias {
  uint8_t* addr;  // display buffer, guest address
  GLuint texture;
  bool flipped;
};

constexpr GLint kFogUnit = 3;
constexpr uint32_t kFogTexels = 256;

struct Program {
  VertexConstants constants;
  uint32_t number = 0;
  uint64_t key = 0;
  uint32_t vs_bytes = 0, fs_bytes = 0, vs_dyn_reads = 0;
  uint32_t skin_bits = 0, vs_path = 0, input_mask = 0, output_mask = 0;
  bool tested = false;
  bool cs_uses_bones = false;
  bool c_valid = false;
  uint32_t c_versions[kFloatUniforms] = {};
  GLint row_locations[kFloatUniforms] = {};  // Encoded as location + 2.
  GLfloat packed[kFloatUniforms][4] = {};
  bool bone_valid = false;
  bool misc_valid = false;
  GLuint id = 0;
  GLint c = -1, cb = -1, cn = -1, depth = -1, constant = -1, buffer_color = -1,
        alpha_ref = -1, border = -1, fog_sampler = -1;
  GLint c_count = 96, cb_count = 0, cn_count = 0, constant_count = 6,
        border_count = 3;
  GLint tex[3] = {-1, -1, -1};
  GLint fog_color = -1, lights = -1, gas = -1;
  int location[16];  // GL attribute location of each input register, -1 if unused
  uint32_t uniform_generation = 0;
  uint32_t bone_generation = 0;
  uint32_t cached_depth_regs[3] = {};
  uint32_t cached_const_regs[6] = {};
  uint32_t cached_buffer_color = 0;
  uint32_t cached_alpha_ref_val = 0;
  uint32_t cached_border_regs[3] = {};
  uint32_t cached_fog_color = 0;
  uint32_t cached_gas_regs[2] = {};
};

struct GlStateCache {
  bool fbo_valid = false;
  GLuint fbo = 0;
  bool program_valid = false;
  GLuint program = 0;
  bool unit_valid = false;
  uint32_t active_unit = 0;
  bool tex2d_valid[5] = {};
  GLuint tex2d[5] = {};
  bool texcube0_valid = false;
  GLuint texcube0 = 0;
  GLuint element_buffer = 0;
  void BindElements(GLuint id) {
    if (element_buffer == id) return;
    if (trace::Counting()) ++trace::calls.buffer;
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, id);
    element_buffer = id;
  }

  GLuint array_buffer = 0;
  void BindArray(GLuint id) {
    if (array_buffer == id) return;
    if (trace::Counting()) ++trace::calls.buffer;
    glBindBuffer(GL_ARRAY_BUFFER, id);
    array_buffer = id;
  }

  AttribBinding bindings[16];
  void ResetBindings() {
    for (auto& binding : bindings) binding.kind = AttribBinding::Empty;
  }

  bool attrib_mask_valid = false;
  uint32_t attrib_enabled_mask = 0;

  bool viewport_valid = false;
  GLint vx = 0, vy = 0;
  GLsizei vw = 0, vh = 0;
  bool front_face_ccw = false;
  bool cull_valid = false;
  uint8_t cull_mode = 0;
  bool scissor_mode_valid = false;
  bool scissor_enabled = false;
  bool scissor_box_valid = false;
  GLint sx = 0, sy = 0;
  GLsizei sw = 0, sh = 0;
  bool color_mask_valid = false;
  uint8_t color_mask_bits = 0;
  bool depth_test_valid = false;
  bool depth_test_enabled = false;
  bool depth_func_valid = false;
  uint8_t depth_func_val = 0;
  bool depth_mask_valid = false;
  bool depth_mask_val = false;
  bool stencil_mode_valid = false;
  bool stencil_enabled = false;
  bool stencil_func_valid = false;
  uint32_t stencil_func_reg = 0;
  bool stencil_wmask_valid = false;
  uint32_t stencil_wmask_val = 0;
  bool stencil_op_valid = false;
  uint32_t stencil_op_reg = 0;
  bool blend_mode_valid = false;
  bool blend_enabled = false;
  bool blend_func_valid = false;
  uint32_t blend_func_reg = 0;
  bool blend_color_valid = false;
  uint32_t blend_color_reg = 0;

  void Invalidate() {
    fbo_valid = false;
    program_valid = false;
    unit_valid = false;
    for (bool& v : tex2d_valid) v = false;
    texcube0_valid = false;
    ResetBindings();
    attrib_mask_valid = false;
    viewport_valid = false;
    front_face_ccw = false;
    cull_valid = false;
    scissor_mode_valid = false;
    scissor_box_valid = false;
    color_mask_valid = false;
    depth_test_valid = false;
    depth_func_valid = false;
    depth_mask_valid = false;
    stencil_mode_valid = false;
    stencil_func_valid = false;
    stencil_wmask_valid = false;
    stencil_op_valid = false;
    blend_mode_valid = false;
    blend_func_valid = false;
    blend_color_valid = false;
  }

  void BindFramebuffer(GLuint next) {
    if (!fbo_valid || fbo != next) {
      if (trace::Counting()) ++trace::calls.fbo;
      glBindFramebuffer(GL_FRAMEBUFFER, next);
      fbo = next;
      fbo_valid = true;
    }
  }

  void UseProgram(GLuint id) {
    if (!program_valid || program != id) {
      if (trace::Counting()) ++trace::calls.program;
      glUseProgram(id);
      program = id;
      program_valid = true;
      if (PerfEnabled()) {
        ++PerfAccum().prog_switches;
      }
    }
  }

  void ActiveTexture(uint32_t unit) {
    if (!unit_valid || active_unit != unit) {
      glActiveTexture(GL_TEXTURE0 + unit);
      active_unit = unit;
      unit_valid = true;
    }
  }

  void BindTexture(uint32_t unit, bool cube, GLuint texture) {
    ActiveTexture(unit);
    if (cube) {
      if (!texcube0_valid || texcube0 != texture) {
        if (trace::Counting()) ++trace::calls.texture;
        glBindTexture(GL_TEXTURE_CUBE_MAP, texture);
        texcube0 = texture;
        texcube0_valid = true;
      }
      return;
    }
    if (unit < 5) {
      if (!tex2d_valid[unit] || tex2d[unit] != texture) {
        if (trace::Counting()) ++trace::calls.texture;
        glBindTexture(GL_TEXTURE_2D, texture);
        tex2d[unit] = texture;
        tex2d_valid[unit] = true;
      }
    } else {
      if (trace::Counting()) ++trace::calls.texture;
      glBindTexture(GL_TEXTURE_2D, texture);
    }
  }

  void EnableAttrib(int location) {
    const uint32_t bit = 1u << location;
    if (!attrib_mask_valid || !(attrib_enabled_mask & bit)) {
      if (trace::Counting()) ++trace::calls.toggle;
      glEnableVertexAttribArray(location);
      attrib_enabled_mask |= bit;
    }
  }

  void DisableAttrib(int location) {
    const uint32_t bit = 1u << location;
    if (!attrib_mask_valid || (attrib_enabled_mask & bit)) {
      if (trace::Counting()) ++trace::calls.toggle;
      glDisableVertexAttribArray(location);
      attrib_enabled_mask &= ~bit;
    }
  }
};

std::vector<Target> gTargets;
std::vector<Alias> gAliases;
std::unordered_map<uint64_t, Program> gPrograms;
std::unordered_map<uint64_t, uint32_t> gDecisionMasks;
GlStateCache gGl;
bool gTopHalfScale = true;
bool gBottomVisible = false;
uint32_t gCodeGeneration = ~0u;
uint64_t gCodeHash = 0;
ProgramHashSlot gProgramHashes[128];
uint32_t gProgramOrdinal = 0;
GlAbortFn gAbortHandler = nullptr;
uint32_t gTotalDraws = 0;
GlFailureInfo gLastInfo{};
uint64_t gLastCompiledKey = 0;
std::string gLastCompiledVs;
std::string gLastCompiledFs;
std::string gLastInfoLog;

bool gHasPackedDepthStencil = false;
GLint gMaxAttribs = 8;

size_t CountAnyDynReads(const std::string& src) {
  size_t n = CountDynamicReads(src);
  for (const char* pat : {"cb[a0.", "cn[a0."}) {
    for (size_t pos = 0; (pos = src.find(pat, pos)) != std::string::npos;
         pos += 6) {
      ++n;
    }
  }
  return n;
}

void RecordProgramInfo(const Program& p) {
  gLastInfo.programs = static_cast<uint32_t>(gPrograms.size());
  gLastInfo.targets = static_cast<uint32_t>(gTargets.size());
  gLastInfo.program_number = p.number;
  gLastInfo.program_key = p.key;
  gLastInfo.vs_bytes = p.vs_bytes;
  gLastInfo.fs_bytes = p.fs_bytes;
  gLastInfo.vs_dyn_reads = p.vs_dyn_reads;
  gLastInfo.skin_bits = p.skin_bits;
  gLastInfo.vs_path = p.vs_path;
  gLastInfo.input_mask = p.input_mask;
  gLastInfo.output_mask = p.output_mask;
  gLastInfo.split_skin = p.constants.split_skin;
  gLastInfo.c_count = p.c_count > 0 ? static_cast<uint32_t>(p.c_count) : 0;
  gLastInfo.cb_count = p.cb_count > 0 ? static_cast<uint32_t>(p.cb_count) : 0;
  gLastInfo.cn_count = p.cn_count > 0 ? static_cast<uint32_t>(p.cn_count) : 0;
  if (gLastCompiledKey == p.key) {
    gLastInfo.vs_source = gLastCompiledVs.empty() ? nullptr : gLastCompiledVs.c_str();
    gLastInfo.fs_source = gLastCompiledFs.empty() ? nullptr : gLastCompiledFs.c_str();
  } else {
    gLastInfo.vs_source = nullptr;
    gLastInfo.fs_source = nullptr;
  }
  gLastInfo.info_log = nullptr;
}

void CheckGl(const char* stage) {
  if (const GLenum err = glGetError()) {
    if (gAbortHandler) {
      gAbortHandler(stage, err);
    }
    Fatal(stage, err);
  }
}

uint64_t Fnv(const void* data, size_t size, uint64_t h = 1469598103934665603ull) {
  const auto* p = static_cast<const uint8_t*>(data);
  for (size_t i = 0; i < size; ++i) {
    h = (h ^ p[i]) * 1099511628211ull;
  }
  return h;
}

Target& GetTarget(const uint32_t* regs) {
  const uint32_t dims = regs[kRegFramebufferDims];
  const uint32_t width = Bits(dims, 0, 11);
  const uint32_t height = Bits(dims, 12, 10) + 1;
  const uint32_t color_format = Bits(regs[kRegColorBufferFormat], 16, 3);
  const uint32_t depth_format = Bits(regs[kRegDepthBufferFormat], 0, 2);
  uint8_t* color = RawPhysicalPointer(regs[kRegColorBufferLoc] << 3,
                                   width * height * BytesPerPixel(color_format));
  uint8_t* depth = regs[kRegDepthBufferLoc]
                       ? RawPhysicalPointer(regs[kRegDepthBufferLoc] << 3, width * height * 2)
                       : nullptr;
  for (Target& t : gTargets) {
    if (t.color == color && t.width == width && t.height == height) {
      if (t.depth != depth || t.depth_format != depth_format) {
        static bool logged = false;
        LogOnce(&logged, "render target depth buffer changed", depth_format);
      }
      return t;
    }
  }
  Target t;
  t.color = color;
  t.depth = depth;
  t.width = width;
  t.height = height;
  t.scale_x = (gTopHalfScale && width == 480 && height == 400) ? 2 : 1;
  t.fb_width = width / t.scale_x;
  t.fb_height = height;
  t.is_bottom = (width == 240 && height == 320);
  t.color_format = color_format;
  t.depth_format = depth_format;
  glGenTextures(1, &t.texture);
  if (trace::Counting()) ++trace::calls.texture;
  glBindTexture(GL_TEXTURE_2D, t.texture);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  if (trace::Counting()) ++trace::calls.upload;
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, t.fb_width, t.fb_height, 0, GL_RGBA,
               GL_UNSIGNED_BYTE, nullptr);
  glGenFramebuffers(1, &t.fbo);
  if (trace::Counting()) ++trace::calls.fbo;
  glBindFramebuffer(GL_FRAMEBUFFER, t.fbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                         t.texture, 0);
  glGenRenderbuffers(1, &t.depth_rb);
  glBindRenderbuffer(GL_RENDERBUFFER, t.depth_rb);
  if (gHasPackedDepthStencil) {
    glRenderbufferStorage(GL_RENDERBUFFER, 0x88F0 /* DEPTH24_STENCIL8_OES */,
                          t.fb_width, t.fb_height);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT,
                              GL_RENDERBUFFER, t.depth_rb);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT,
                              GL_RENDERBUFFER, t.depth_rb);
  } else {
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT16, t.fb_width,
                          t.fb_height);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT,
                              GL_RENDERBUFFER, t.depth_rb);
  }
  const GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
  if (status != GL_FRAMEBUFFER_COMPLETE) {
    Fatal("render target incomplete", status);
  }
  RDebug::Printf("OOT3D gpu target %ux%u (fb %ux%u) color 0x%08x format %u depth 0x%08x format %u",
                 width, height, t.fb_width, t.fb_height,
                 regs[kRegColorBufferLoc] << 3, color_format,
                 regs[kRegDepthBufferLoc] << 3, depth_format);
  gTargets.push_back(t);
  gGl.Invalidate();
  return gTargets.back();
}

GLuint Compile(GLenum type, const std::string& source) {
  // Each linked program keeps its own uniforms, but stages can be shared.
  static std::unordered_map<std::string, GLuint> vertices, fragments;
  auto& cache = type == GL_VERTEX_SHADER ? vertices : fragments;
  const auto it = cache.find(source);
  if (it != cache.end()) return it->second;
  const GLuint shader = glCreateShader(type);
  const char* text = source.c_str();
  glShaderSource(shader, 1, &text, nullptr);
  glCompileShader(shader);
  GLint ok = 0;
  glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
  if (!ok) {
    char log[512] = {};
    glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
    RDebug::Printf("OOT3D gpu shader compile failed: %s", log);
    DumpShader(type == GL_VERTEX_SHADER ? "fail.vert" : "fail.frag", source);
    gLastInfoLog = log;
    gLastInfo.info_log = gLastInfoLog.c_str();
    if (type == GL_VERTEX_SHADER) {
      gLastCompiledVs = source;
      gLastInfo.vs_source = gLastCompiledVs.c_str();
    } else {
      gLastCompiledFs = source;
      gLastInfo.fs_source = gLastCompiledFs.c_str();
    }
    if (gAbortHandler) {
      gAbortHandler(type == GL_VERTEX_SHADER ? "compile vs" : "compile fs", type);
    }
    Fatal("compile generated shader", type);
  }
  cache.emplace(source, shader);
  return shader;
}

uint32_t InputMask(const uint32_t* regs) {
  const uint32_t count = Bits(regs[kRegAttribFormatHigh], 28, 4) + 1;
  const uint64_t map =
      static_cast<uint64_t>(regs[kRegVsAttribMapHigh]) << 32 | regs[kRegVsAttribMapLow];
  uint32_t mask = 0;
  for (uint32_t i = 0; i < count; ++i) {
    mask |= 1u << ((map >> (4 * i)) & 15);
  }
  return mask;
}

void UsePassthrough(VertexShaderKey& vs, uint32_t outputs) {
  static constexpr uint32_t moves[] = {0x4c000000, 0x4c201000, 0x4c402000,
                                       0x4c603000, 0x4c804000, 0x4ca05000,
                                       0x4cc06000, 0x88000000};
  static constexpr uint32_t identity[] = {0x36f};
  vs.code = moves;
  vs.swizzle = identity;
  vs.entry = 0;
  vs.output_mask = vs.input_mask = (1u << outputs) - 1;
}

const Program& GetProgram(const PicaState& state) {
  const uint32_t* regs = state.regs;
  if (gCodeGeneration != state.code_generation) {
    gCodeGeneration = state.code_generation;
    gCodeHash = Fnv(state.swizzle, sizeof(state.swizzle), Fnv(state.code, sizeof(state.code)));
  }
  VertexShaderKey vs{};
  vs.code = state.code;
  vs.swizzle = state.swizzle;
  vs.entry = regs[kRegVsEntryPoint] & 0xFFFF;
  vs.bools = regs[kRegVsBoolUniform] & 0xFFFF;
  for (uint32_t i = 0; i < 4; ++i) {
    vs.ints[i] = regs[kRegVsIntUniform0 + i] & 0xFFFFFF;
  }
  vs.output_mask = regs[kRegVsOutputMask] & 0xFFFF;
  for (uint32_t i = 0; i < 7; ++i) {
    vs.outmap[i] = regs[kRegOutmap0 + i];
  }
  vs.input_mask = InputMask(regs);
  // A geometry draw uploads one already transformed attribute per outmap.
  const bool expanded = (regs[kRegGeostageConfig] & 3) == 2;
  if (expanded) {
    uint32_t outputs = 0;
    for (unsigned m = regs[kRegGsMask] & 65535; m; m >>= 1) {
      outputs += m & 1;
    }
    if (!outputs || outputs > 7) {
      Fatal("geometry outmap size", outputs);
    }
    UsePassthrough(vs, outputs);
  }
  const FragmentKey fs = MakeFragmentKey(regs);
  const auto seed = expanded ? 0x4753454d4954ULL : gCodeHash;
  auto& slot = gProgramHashes[gProgramOrdinal++ & 127];
  uint64_t key = slot.hash;
  if (!slot.Matches(seed, vs, fs)) {
    key = Fnv(&vs.entry, sizeof(vs) - offsetof(VertexShaderKey, entry), seed);
    key = Fnv(&fs, sizeof(fs), key);
    slot.Store(seed, vs, fs, key);
  } else if (PerfEnabled()) {
    ++PerfAccum().program_hash_hits;
  }
  VertexPath path = VertexPath::Dynamic;
  SkinDecisions skin;
  if (!expanded && HasVertexSelector(vs)) {
    // The first two IFs compare c89.w with c93.x and c93.y for every vertex.
    path = SelectVertexPath(state.uniforms[89][3], state.uniforms[93][0],
                            state.uniforms[93][1]);
    key = Fnv(&path, sizeof(path), key);
    auto mask_it = gDecisionMasks.find(key);
    if (mask_it == gDecisionMasks.end()) {
      mask_it = gDecisionMasks.emplace(key, SkinDecisionMask(vs, path)).first;
    }
    const uint32_t decision_mask = mask_it->second;
    if (decision_mask != 0) {
      const uint32_t tc_mask = FragmentTexCoordMask(fs);
      uint32_t bits =
          SkinDecisions::From(state.uniforms).bits & (decision_mask | (1u << 17));
      for (int j = 0; j < 3; ++j) {
        if (!(tc_mask & (1u << j))) {
          bits &= ~(3u << (5 + 2 * j));
          bits &= ~(3u << (11 + 2 * j));
        } else if ((decision_mask & (3u << (5 + 2 * j))) &&
                   (bits & (3u << (5 + 2 * j)))) {
          // TCj only reads UV-source bits when its mode (c92.xyz) is 0.
          bits &= ~(3u << (11 + 2 * j));
        }
      }
      skin.bits = bits;
      key = Fnv(&skin.bits, sizeof(skin.bits), key);
    }
  }
  auto found = gPrograms.find(key);
  if (found != gPrograms.end()) {
    return found->second;
  }
  const bool detailed = PerfDetailed();
  const uint64_t compile_t0 = detailed ? PerfNowUs() : 0;
  if (PerfEnabled()) {
    auto& acc = PerfAccum();
    ++acc.compiles;
    acc.total_programs = static_cast<uint32_t>(gPrograms.size()) + 1u;
  }
  Program p;
  const std::string vs_source =
      TranslateVertexShader(vs, &p.constants, path, skin);
  p.c_count = static_cast<GLint>(p.constants.count);
  p.cb_count = p.constants.split_skin ? static_cast<GLint>(p.constants.bone_rows) : 0;
  p.cn_count = p.constants.split_skin ? static_cast<GLint>(p.constants.bone_rows) : 0;
  const std::string fs_source = GenerateFragmentShader(fs);
  p.number = static_cast<uint32_t>(gPrograms.size());
  p.key = key;
  p.vs_bytes = static_cast<uint32_t>(vs_source.size());
  p.fs_bytes = static_cast<uint32_t>(fs_source.size());
  p.vs_dyn_reads = static_cast<uint32_t>(CountAnyDynReads(vs_source));
  p.skin_bits = skin.bits;
  p.vs_path = static_cast<uint32_t>(path);
  p.input_mask = vs.input_mask;
  p.output_mask = vs.output_mask;
  gLastCompiledKey = key;
  gLastCompiledVs = vs_source;
  gLastCompiledFs = fs_source;
  gLastInfoLog.clear();
  RecordProgramInfo(p);
  DumpShader(key, "vert", vs_source);
  DumpShader(key, "frag", fs_source);
  p.id = glCreateProgram();
  glAttachShader(p.id, Compile(GL_VERTEX_SHADER, vs_source));
  glAttachShader(p.id, Compile(GL_FRAGMENT_SHADER, fs_source));
  int next = 0;
  for (uint32_t reg = 0; reg < 16; ++reg) {
    p.location[reg] = -1;
    if (vs.input_mask & (1u << reg)) {
      if (next >= gMaxAttribs) {
        Fatal("vertex shader needs more attributes than GL offers", vs.input_mask);
      }
      p.location[reg] = next;
      const std::string name = "v" + std::to_string(reg);
      glBindAttribLocation(p.id, next++, name.c_str());
    }
  }
  glLinkProgram(p.id);
  GLint ok = 0;
  glGetProgramiv(p.id, GL_LINK_STATUS, &ok);
  if (!ok) {
    char log[512] = {};
    glGetProgramInfoLog(p.id, sizeof(log), nullptr, log);
    RDebug::Printf("OOT3D gpu program link failed: %s", log);
    gLastInfoLog = log;
    gLastInfo.info_log = gLastInfoLog.c_str();
    if (gAbortHandler) {
      gAbortHandler("link program", 0);
    }
    Fatal("link generated program", 0);
  }
  // Some drivers reject uploads past the last active array element.
  GLint active = 0;
  glGetProgramiv(p.id, GL_ACTIVE_UNIFORMS, &active);
  for (GLint i = 0; i < active; ++i) {
    char name[64] = {};
    GLint size = 0;
    GLenum type = 0;
    GLsizei length = 0;
    glGetActiveUniform(p.id, i, sizeof(name), &length, &size, &type, name);
    if (size <= 0) {
      continue;
    }
    if (char* bracket = std::strchr(name, '[')) {
      *bracket = '\0';
    }
    if (type == GL_FLOAT_VEC4) {
      if ((!std::strcmp(name, "c") || !std::strcmp(name, "cs")) &&
          size < p.c_count) {
        p.c_count = size;
      } else if (!std::strcmp(name, "cb") && size < p.cb_count) {
        p.cb_count = size;
      } else if (!std::strcmp(name, "u_const") && size < p.constant_count) {
        p.constant_count = size;
      } else if (!std::strcmp(name, "u_border") && size < p.border_count) {
        p.border_count = size;
      }
    } else if (type == GL_FLOAT_VEC3) {
      if (!std::strcmp(name, "cn") && size < p.cn_count) {
        p.cn_count = size;
      }
    }
  }
  p.c = glGetUniformLocation(p.id, p.constants.split_skin ? "cs" : "c");
  if (p.constants.split_skin) {
    p.cb = glGetUniformLocation(p.id, "cb");
    p.cn = glGetUniformLocation(p.id, "cn");
  }
  p.cs_uses_bones = !p.constants.split_skin && p.vs_dyn_reads > 0;
  for (int i = 0; !p.cs_uses_bones && i < p.c_count; ++i) {
    const uint32_t src = p.constants.source[i];
    if (src >= kSkinBoneBase && src < kSkinBoneBase + kSkinBoneRows) {
      p.cs_uses_bones = true;
    }
  }
  p.depth = glGetUniformLocation(p.id, "u_depth");
  p.constant = glGetUniformLocation(p.id, "u_const");
  p.buffer_color = glGetUniformLocation(p.id, "u_buffer_color");
  p.alpha_ref = glGetUniformLocation(p.id, "u_alpha_ref");
  p.border = glGetUniformLocation(p.id, "u_border");
  gGl.UseProgram(p.id);
  for (int i = 0; i < 3; ++i) {
    const std::string name = "u_tex" + std::to_string(i);
    p.tex[i] = glGetUniformLocation(p.id, name.c_str());
    if (p.tex[i] >= 0) {
      if (trace::UniformEnabled()) {
        if (trace::Counting()) ++trace::calls.uniforms;
        glUniform1i(p.tex[i], i);
      }
    }
  }
  p.fog_sampler = glGetUniformLocation(p.id, "u_fog");
  if (p.fog_sampler >= 0) {
    if (trace::UniformEnabled()) {
      if (trace::Counting()) ++trace::calls.uniforms;
      glUniform1i(p.fog_sampler, kFogUnit);
    }
  }
  p.lights = glGetUniformLocation(p.id, "u_lights");
  if (p.lights >= 0) {
    if (trace::UniformEnabled()) {
      if (trace::Counting()) ++trace::calls.uniforms;
      glUniform1i(p.lights, 4);
    }
  }
  p.gas = glGetUniformLocation(p.id, "u_gas");
  p.fog_color = glGetUniformLocation(p.id, "u_fog_color");
  RDebug::Printf("OOT3D gpu program %u: key %08x%08x", static_cast<uint32_t>(gPrograms.size()),
                 static_cast<uint32_t>(key >> 32), static_cast<uint32_t>(key));
  if (detailed) {
    PerfAccum().compile_us += PerfNowUs() - compile_t0;
  }
  return gPrograms.emplace(key, p).first->second;
}

void Rgba(uint32_t v, GLfloat* out) {
  for (int i = 0; i < 4; ++i) {
    out[i] = Bits(v, 8 * i, 8) / 255.0f;
  }
}

enum class UniformKind { Constants, Bones, Misc };

// Times one glUniform call when per-draw timing is on.
template <typename Call>
inline void TimedUniform(UniformKind kind, uint32_t rows, Call call) {
  if (!PerfDrawTiming()) {
    call();
    return;
  }
  const uint64_t start = PerfNowUs();
  call();
  const uint64_t us = PerfNowUs() - start;
  auto& u = PerfAccum().uni;
  switch (kind) {
    case UniformKind::Constants:
      ++u.c_calls, u.c_rows += rows, u.c_us += us;
      break;
    case UniformKind::Bones:
      ++u.bone_calls, u.bone_rows += rows, u.bone_us += us;
      break;
    case UniformKind::Misc:
      ++u.misc_calls, u.misc_us += us;
      break;
  }
}

void SetUniforms(Program& p, const PicaState& state) {
  const uint32_t* regs = state.regs;
  const uint32_t c_gen = p.cs_uses_bones ? state.uniform_generation
                                         : state.static_uniform_generation;
  if (!p.c_valid || p.uniform_generation != c_gen) {
    const bool first_upload = !p.c_valid;
    GLint upload_rows = 0, first = 0;
    p.c_valid = true;
    p.uniform_generation = c_gen;
    if (p.c >= 0 && p.c_count > 0) {
      for (int i = 0; i < p.c_count; ++i) {
        const auto src = p.constants.source[i];
        if (!first_upload && p.c_versions[i] == state.uniform_versions[src])
          continue;
        p.c_versions[i] = state.uniform_versions[src];
        __builtin_memcpy(p.packed[i], state.uniforms[src], sizeof(p.packed[i]));
        if (!upload_rows) first = i;
        upload_rows = i + 1;
      }
      if (upload_rows) {
        GLint location = p.c;
        if (first) {
          // Array locations are opaque. Cache failed lookups and fall back to row zero.
          auto& encoded = p.row_locations[first];
          if (!encoded) {
            const std::string name = (p.constants.split_skin ? "cs[" : "c[") +
                                     std::to_string(first) + "]";
            encoded = glGetUniformLocation(p.id, name.c_str()) + 2;
            if (PerfEnabled()) ++PerfAccum().range_queries;
          }
          if (encoded > 1) location = encoded - 2;
          else first = 0;
        } else {
          first = 0;
        }
        if (trace::UniformEnabled()) {
          if (trace::Counting()) ++trace::calls.uniforms;
          TimedUniform(UniformKind::Constants, upload_rows - first, [&] {
            glUniform4fv(location, upload_rows - first, &p.packed[first][0]);
          });
        }
        if (PerfEnabled()) {
          auto& acc = PerfAccum();
          acc.uniform_rows += upload_rows - first;
          acc.saved_rows += p.c_count - upload_rows + first;
          acc.prefix_rows += first;
        }
      }
    }
  }
  if (p.constants.split_skin &&
      (!p.bone_valid || p.bone_generation != state.bone_generation)) {
    p.bone_valid = true;
    p.bone_generation = state.bone_generation;
    if (p.cb >= 0 && p.cb_count > 0) {
      if (trace::UniformEnabled()) {
        if (trace::Counting()) ++trace::calls.uniforms;
        TimedUniform(UniformKind::Bones, p.cb_count, [&] {
          glUniform4fv(p.cb, p.cb_count, &state.uniforms[p.constants.bone_base][0]);
        });
      }
    }
    if (p.cn >= 0 && p.cn_count > 0) {
      GLfloat norms[kSkinBoneRows][3];
      const GLint rows = p.cn_count > static_cast<GLint>(kSkinBoneRows)
                             ? static_cast<GLint>(kSkinBoneRows)
                             : p.cn_count;
      for (int i = 0; i < rows; ++i) {
        const auto* row = state.uniforms[p.constants.bone_base + i];
        norms[i][0] = row[0];
        norms[i][1] = row[1];
        norms[i][2] = row[2];
      }
      if (trace::UniformEnabled()) {
        if (trace::Counting()) ++trace::calls.uniforms;
        TimedUniform(UniformKind::Bones, rows, [&] { glUniform3fv(p.cn, rows, &norms[0][0]); });
      }
    }
  }
  const bool first = !p.misc_valid;
  if (p.depth >= 0) {
    const uint32_t dt = regs[kRegDepthTransform] & 1;
    const uint32_t ds = regs[kRegDepthScale];
    const uint32_t doff = regs[kRegDepthOffset];
    if (first || p.cached_depth_regs[0] != dt ||
        (dt && (p.cached_depth_regs[1] != ds ||
                p.cached_depth_regs[2] != doff))) {
      p.cached_depth_regs[0] = dt;
      p.cached_depth_regs[1] = ds;
      p.cached_depth_regs[2] = doff;
      if (dt) {
        if (trace::UniformEnabled()) {
          if (trace::Counting()) ++trace::calls.uniforms;
          TimedUniform(UniformKind::Misc, 1, [&] { glUniform2f(p.depth, Float24(ds), Float24(doff)); });
        }
      } else {
        if (trace::UniformEnabled()) {
          if (trace::Counting()) ++trace::calls.uniforms;
          TimedUniform(UniformKind::Misc, 1, [&] { glUniform2f(p.depth, -1, 0); });
        }
      }
    }
  }
  static const uint32_t kStage[6] = {0xC0, 0xC8, 0xD0, 0xD8, 0xF0, 0xF8};
  if (p.constant >= 0 && p.constant_count > 0) {
    bool changed = first;
    for (int i = 0; i < p.constant_count; ++i) {
      const uint32_t v = regs[kStage[i] + 3];
      if (p.cached_const_regs[i] != v) {
        p.cached_const_regs[i] = v;
        changed = true;
      }
    }
    if (changed) {
      GLfloat constants[6][4];
      for (int i = 0; i < p.constant_count; ++i) {
        Rgba(p.cached_const_regs[i], constants[i]);
      }
      if (trace::UniformEnabled()) {
        if (trace::Counting()) ++trace::calls.uniforms;
        TimedUniform(UniformKind::Misc, 1, [&] { glUniform4fv(p.constant, p.constant_count, &constants[0][0]); });
      }
    }
  }
  if (p.buffer_color >= 0) {
    const uint32_t buf = regs[kRegTexEnvBufferColor];
    if (first || p.cached_buffer_color != buf) {
      p.cached_buffer_color = buf;
      GLfloat buffer[4];
      Rgba(buf, buffer);
      if (trace::UniformEnabled()) {
        if (trace::Counting()) ++trace::calls.uniforms;
        TimedUniform(UniformKind::Misc, 1, [&] { glUniform4fv(p.buffer_color, 1, buffer); });
      }
    }
  }
  if (p.alpha_ref >= 0) {
    const uint32_t aref = Bits(regs[kRegAlphaTest], 8, 8);
    if (first || p.cached_alpha_ref_val != aref) {
      p.cached_alpha_ref_val = aref;
      if (trace::UniformEnabled()) {
        if (trace::Counting()) ++trace::calls.uniforms;
        TimedUniform(UniformKind::Misc, 1, [&] { glUniform1f(p.alpha_ref, static_cast<GLfloat>(aref)); });
      }
    }
  }
  if (p.border >= 0 && p.border_count > 0) {
    bool changed = first;
    for (int i = 0; i < p.border_count; ++i) {
      const uint32_t v = regs[kTexUnitBase[i]];
      if (p.cached_border_regs[i] != v) {
        p.cached_border_regs[i] = v;
        changed = true;
      }
    }
    if (changed) {
      GLfloat border[3][4];
      for (int i = 0; i < p.border_count; ++i) {
        Rgba(p.cached_border_regs[i], border[i]);
      }
      if (trace::UniformEnabled()) {
        if (trace::Counting()) ++trace::calls.uniforms;
        TimedUniform(UniformKind::Misc, 1, [&] { glUniform4fv(p.border, p.border_count, &border[0][0]); });
      }
    }
  }
  if (p.fog_color >= 0) {
    const uint32_t fcol = regs[kRegFogColor] & 0xFFFFFFu;
    if (first || p.cached_fog_color != fcol) {
      p.cached_fog_color = fcol;
      GLfloat fog[4];
      Rgba(fcol, fog);
      if (trace::UniformEnabled()) {
        if (trace::Counting()) ++trace::calls.uniforms;
        TimedUniform(UniformKind::Misc, 1, [&] { glUniform3fv(p.fog_color, 1, fog); });
      }
    }
  }
  if (p.gas >= 0) {
    const uint32_t gmax = regs[kRegGasMax];
    const uint32_t gatt = regs[kRegGasAttenuation];
    if (first || p.cached_gas_regs[0] != gmax ||
        p.cached_gas_regs[1] != gatt) {
      p.cached_gas_regs[0] = gmax;
      p.cached_gas_regs[1] = gatt;
      const float peak = Half(gmax);
      if (trace::UniformEnabled()) {
        if (trace::Counting()) ++trace::calls.uniforms;
        TimedUniform(UniformKind::Misc, 1, [&] { glUniform2f(p.gas, (peak > 0 ? 1.f / peak : 1.f), Half(gatt)); });
      }
    }
  }
  p.misc_valid = true;
}

void BindLights(const PicaState& state) {
  static GLuint texture = 0;
  static uint32_t generation = ~0u;
  static uint32_t reg_generation = ~0u;
  static uint32_t rows[24] = {};
  const bool first = !texture;
  static uint8_t last[256 * 4];
  if (!texture) {
    glGenTextures(1, &texture);
    gGl.BindTexture(4, false, texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    if (trace::Counting()) ++trace::calls.upload;
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 256, 32, 0, GL_RGBA,
                 GL_UNSIGNED_BYTE, nullptr);
  } else {
    gGl.BindTexture(4, false, texture);
  }
  uint8_t row[256 * 4];
  if (first || generation != state.light_generation) {
    for (int j = 0; j < 24; ++j) {
      if (!first && rows[j] == state.light_rows[j]) continue;
      rows[j] = state.light_rows[j];
      for (int x = 0; x < 256; ++x) {
        PackLightLut(row + 4 * x, state.lighting_lut[j][x]);
      }
      if (trace::Counting()) ++trace::calls.upload;
      glTexSubImage2D(GL_TEXTURE_2D, 0, 0, j, 256, 1, GL_RGBA, GL_UNSIGNED_BYTE,
                      row);
    }
    generation = state.light_generation;
  }
  if (reg_generation != state.light_reg_generation) {
    reg_generation = state.light_reg_generation;
    std::memset(row, 0, sizeof(row));
    LightColor(row, state.regs[kRegLightAmbient]);
    for (int id = 0; id < 8; ++id) {
      const auto* r = &state.regs[kRegLight0 + 16 * id];
      auto* data = row + 4 + 36 * id;
      for (int c = 0; c < 4; ++c) {
        LightColor(data + c * 4, r[c]);
      }
      PackVector(data + 16, Half(r[4]), Half(r[4] >> 16), Half(r[5]));
      for (int i = 0; i < 3; ++i) {
        const uint32_t bits = r[6 + i / 2] >> (16 * (i % 2));
        const int value = static_cast<int>((bits & 8191) ^ 4096) - 4096;
        data[24 + i] = Byte(0.5f + value / 4096.f);
      }
      PackVector(data + 28, Float24(r[10] << 4), Float24(r[11] << 4), 0);
    }
    if (first || std::memcmp(row, last, sizeof(row))) {
      if (trace::Counting()) ++trace::calls.upload;
      glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 24, 256, 1, GL_RGBA,
                      GL_UNSIGNED_BYTE, row);
      std::memcpy(last, row, sizeof(row));
    }
  }
}

// Fog LUT entry: bits 0-12 signed difference, 13-23 value, both / 2047.
void BindFog(const PicaState& state) {
  static GLuint texture = 0;
  static uint32_t generation = ~0u;
  static uint32_t last_mode = 0;
  static uint32_t last_slope = 0;
  static uint32_t last_offset = 0;
  static GLenum alloc_fmt = 0;
  if (!texture) {
    glGenTextures(1, &texture);
    gGl.BindTexture(kFogUnit, false, texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  } else {
    gGl.BindTexture(kFogUnit, false, texture);
  }
  const uint32_t mode = state.regs[kRegTexEnvUpdateBuffer] & 7;
  if (mode == 7) {
    if (last_mode == 7 && generation == state.gas_generation) {
      return;
    }
    uint8_t table[256 * 4];
    for (int i = 0; i < 256; ++i) {
      GasColor(table + 4 * i, state.gas_lut, i);
    }
    if (alloc_fmt == GL_RGBA) {
      if (trace::Counting()) ++trace::calls.upload;
      glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 256, 1, GL_RGBA,
                      GL_UNSIGNED_BYTE, table);
    } else {
      if (trace::Counting()) ++trace::calls.upload;
      glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 256, 1, 0, GL_RGBA,
                   GL_UNSIGNED_BYTE, table);
      alloc_fmt = GL_RGBA;
    }
    generation = state.gas_generation;
    last_mode = 7;
    return;
  }
  const uint32_t slope = state.regs[kRegFogSlope] & 0xFFFF;
  const uint32_t offset = state.regs[kRegFogOffset] & 0xFFFF;
  if (mode == 5 && last_mode == 5 && generation == state.fog_generation) {
    return;
  }
  if (mode == 1 && last_mode == 1 && last_slope == slope &&
      last_offset == offset) {
    return;
  }
  last_mode = mode;
  last_slope = slope;
  last_offset = offset;
  generation = state.fog_generation;
  uint8_t factors[kFogTexels];
  for (uint32_t i = 0; i < kFogTexels; ++i) {
    const float index = (i + 0.5f) * 128.0f / kFogTexels;
    float f;
    if (mode == 1) {
      f = (static_cast<int16_t>(slope) * index / 128.f +
           static_cast<int16_t>(offset)) /
          2048.f;
    } else {
      const uint32_t entry = state.fog_lut[static_cast<uint32_t>(index)];
      const float value = Bits(entry, 13, 11) / 2047.0f;
      const float diff =
          static_cast<int32_t>(entry << 19) / 524288 / 2047.0f;
      f = value + diff * (index - static_cast<uint32_t>(index));
    }
    f = f < 0 ? 0 : (f > 1 ? 1 : f);
    factors[i] = static_cast<uint8_t>(f * 255.0f + 0.5f);
  }
  if (alloc_fmt == GL_LUMINANCE) {
    if (trace::Counting()) ++trace::calls.upload;
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, kFogTexels, 1, GL_LUMINANCE,
                    GL_UNSIGNED_BYTE, factors);
  } else {
    if (trace::Counting()) ++trace::calls.upload;
    glTexImage2D(GL_TEXTURE_2D, 0, GL_LUMINANCE, kFogTexels, 1, 0,
                 GL_LUMINANCE, GL_UNSIGNED_BYTE, factors);
    alloc_fmt = GL_LUMINANCE;
  }
}

GLenum Compare(uint32_t func) {
  static const GLenum kFuncs[] = {GL_NEVER, GL_ALWAYS, GL_EQUAL,   GL_NOTEQUAL,
                                  GL_LESS,  GL_LEQUAL, GL_GREATER, GL_GEQUAL};
  return kFuncs[func & 7];
}

GLenum BlendFactor(uint32_t f) {
  static const GLenum kFactors[] = {
      GL_ZERO,           GL_ONE,
      GL_SRC_COLOR,      GL_ONE_MINUS_SRC_COLOR,
      GL_DST_COLOR,      GL_ONE_MINUS_DST_COLOR,
      GL_SRC_ALPHA,      GL_ONE_MINUS_SRC_ALPHA,
      GL_DST_ALPHA,      GL_ONE_MINUS_DST_ALPHA,
      GL_CONSTANT_COLOR, GL_ONE_MINUS_CONSTANT_COLOR,
      GL_CONSTANT_ALPHA, GL_ONE_MINUS_CONSTANT_ALPHA,
      GL_SRC_ALPHA_SATURATE};
  if (f > 14) {
    Fatal("unknown blend factor", f);
  }
  return kFactors[f];
}

GLenum BlendEquation(uint32_t e) {
  static bool logged = false;
  switch (e) {
    case 0:
      return GL_FUNC_ADD;
    case 1:
      return GL_FUNC_SUBTRACT;
    case 2:
      return GL_FUNC_REVERSE_SUBTRACT;
    default:
      LogOnce(&logged, "blend min/max drawn as add", e);
      return GL_FUNC_ADD;
  }
}

GLenum StencilOp(uint32_t op) {
  static const GLenum kOps[] = {GL_KEEP, GL_ZERO,   GL_REPLACE,   GL_INCR,
                                GL_DECR, GL_INVERT, GL_INCR_WRAP, GL_DECR_WRAP};
  return kOps[op & 7];
}

void SetFixedFunction(const uint32_t* regs, const Target& target) {
  // Viewport: half extents as float24, origin in pixels.
  const float half_w = Float24(regs[kRegViewportWidth]);
  const float half_h = Float24(regs[kRegViewportHeight]);
  const uint32_t xy = regs[kRegViewportXY];
  const int raw_vx = static_cast<int>(static_cast<int16_t>(Bits(xy, 0, 10) << 6) >> 6);
  const int vy = static_cast<int>(static_cast<int16_t>(Bits(xy, 16, 10) << 6) >> 6);
  const GLint vx = target.scale_x == 2
                       ? (raw_vx < 0 ? (raw_vx - 1) / 2 : raw_vx / 2)
                       : raw_vx;
  const GLsizei vw = target.scale_x == 2
                         ? static_cast<GLsizei>(half_w + 0.5f)
                         : static_cast<GLsizei>(half_w * 2 + 0.5f);
  const GLsizei vh = static_cast<GLsizei>(half_h * 2 + 0.5f);
  if (!gGl.viewport_valid || gGl.vx != vx || gGl.vy != vy || gGl.vw != vw ||
      gGl.vh != vh) {
    if (trace::mode == trace::Small)
      glViewport(vx / 2, vy / 2, vw / 2, vh / 2);
    else
      glViewport(vx, vy, vw, vh);
    gGl.vx = vx;
    gGl.vy = vy;
    gGl.vw = vw;
    gGl.vh = vh;
    gGl.viewport_valid = true;
  }

  const uint32_t cull_bits = Bits(regs[kRegCullMode], 0, 2);
  const uint8_t desired_cull =
      (cull_bits == 1 || cull_bits == 2) ? static_cast<uint8_t>(cull_bits) : 0;
  if (!gGl.cull_valid || gGl.cull_mode != desired_cull) {
    if (desired_cull == 0) {
      if (trace::Counting()) ++trace::calls.toggle;
      glDisable(GL_CULL_FACE);
    } else {
      if (!gGl.cull_valid || gGl.cull_mode == 0) {
        if (trace::Counting()) ++trace::calls.toggle;
        glEnable(GL_CULL_FACE);
      }
      glCullFace(desired_cull == 1 ? GL_FRONT : GL_BACK);
    }
    gGl.cull_mode = desired_cull;
    gGl.cull_valid = true;
  }
  if (!gGl.front_face_ccw) {
    glFrontFace(GL_CCW);
    gGl.front_face_ccw = true;
  }

  const uint32_t scissor = Bits(regs[kRegScissorMode], 0, 2);
  if (scissor == 3) {
    const uint32_t pos = regs[kRegScissorPos];
    const uint32_t dim = regs[kRegScissorDim];
    const int x1 = Bits(pos, 0, 10), y1 = Bits(pos, 16, 10);
    const int x2 = Bits(dim, 0, 10), y2 = Bits(dim, 16, 10);
    const GLint sx = target.scale_x == 2 ? (x1 >> 1) : x1;
    const int sx2 = target.scale_x == 2 ? (x2 >> 1) : x2;
    const GLsizei sw = sx2 >= sx ? (sx2 - sx + 1) : 0;
    const GLsizei sh = y2 - y1 + 1;
    if (!gGl.scissor_mode_valid || !gGl.scissor_enabled) {
      if (trace::Counting()) ++trace::calls.toggle;
      glEnable(GL_SCISSOR_TEST);
      gGl.scissor_mode_valid = true;
      gGl.scissor_enabled = true;
    }
    if (!gGl.scissor_box_valid || gGl.sx != sx || gGl.sy != y1 ||
        gGl.sw != sw || gGl.sh != sh) {
      glScissor(sx, y1, sw, sh);
      gGl.sx = sx;
      gGl.sy = y1;
      gGl.sw = sw;
      gGl.sh = sh;
      gGl.scissor_box_valid = true;
    }
  } else {
    static bool logged = false;
    if (scissor == 1) {
      LogOnce(&logged, "exclusive scissor ignored", scissor);
    }
    if (!gGl.scissor_mode_valid || gGl.scissor_enabled) {
      if (trace::Counting()) ++trace::calls.toggle;
      glDisable(GL_SCISSOR_TEST);
      gGl.scissor_mode_valid = true;
      gGl.scissor_enabled = false;
    }
  }

  const uint32_t mask = regs[kRegDepthColorMask];
  const bool color_write = regs[kRegColorBufferWrite] & 0xF;
  const bool depth_write = regs[kRegDepthBufferWrite] & 3;
  const uint8_t cmask =
      color_write ? static_cast<uint8_t>((mask >> 8) & 0xF) : 0;
  if (!gGl.color_mask_valid || gGl.color_mask_bits != cmask) {
    glColorMask(cmask & 1, cmask & 2, cmask & 4, cmask & 8);
    gGl.color_mask_bits = cmask;
    gGl.color_mask_valid = true;
  }
  const bool depth_enable = (mask & 1) != 0;
  if (!gGl.depth_test_valid || gGl.depth_test_enabled != depth_enable) {
    if (depth_enable) {
      if (trace::Counting()) ++trace::calls.toggle;
      glEnable(GL_DEPTH_TEST);
    } else {
      if (trace::Counting()) ++trace::calls.toggle;
      glDisable(GL_DEPTH_TEST);
    }
    gGl.depth_test_enabled = depth_enable;
    gGl.depth_test_valid = true;
  }
  if (depth_enable) {
    const uint8_t dfunc = static_cast<uint8_t>(Bits(mask, 4, 3));
    if (!gGl.depth_func_valid || gGl.depth_func_val != dfunc) {
      glDepthFunc(Compare(dfunc));
      gGl.depth_func_val = dfunc;
      gGl.depth_func_valid = true;
    }
  }
  const bool dmask = depth_write && (mask & 0x1000);
  if (!gGl.depth_mask_valid || gGl.depth_mask_val != dmask) {
    glDepthMask(dmask);
    gGl.depth_mask_val = dmask;
    gGl.depth_mask_valid = true;
  }

  const uint32_t stencil = regs[kRegStencilTest];
  const bool stencil_enable = (stencil & 1) && target.depth_format == 3;
  if (!gGl.stencil_mode_valid || gGl.stencil_enabled != stencil_enable) {
    if (stencil_enable) {
      if (!gHasPackedDepthStencil) {
        static bool logged = false;
        LogOnce(&logged, "stencil test without a stencil buffer", stencil);
      }
      if (trace::Counting()) ++trace::calls.toggle;
      glEnable(GL_STENCIL_TEST);
    } else {
      if (trace::Counting()) ++trace::calls.toggle;
      glDisable(GL_STENCIL_TEST);
    }
    gGl.stencil_enabled = stencil_enable;
    gGl.stencil_mode_valid = true;
  }
  if (stencil_enable) {
    const uint32_t sfunc_reg = stencil & 0xFFFF0070u;
    if (!gGl.stencil_func_valid || gGl.stencil_func_reg != sfunc_reg) {
      glStencilFunc(Compare(Bits(stencil, 4, 3)), Bits(stencil, 16, 8),
                    Bits(stencil, 24, 8));
      gGl.stencil_func_reg = sfunc_reg;
      gGl.stencil_func_valid = true;
    }
    const uint32_t smask = depth_write ? Bits(stencil, 8, 8) : 0;
    if (!gGl.stencil_wmask_valid || gGl.stencil_wmask_val != smask) {
      glStencilMask(smask);
      gGl.stencil_wmask_val = smask;
      gGl.stencil_wmask_valid = true;
    }
    const uint32_t op = regs[kRegStencilOp] & 0x777u;
    if (!gGl.stencil_op_valid || gGl.stencil_op_reg != op) {
      glStencilOp(StencilOp(Bits(op, 0, 3)), StencilOp(Bits(op, 4, 3)),
                  StencilOp(Bits(op, 8, 3)));
      gGl.stencil_op_reg = op;
      gGl.stencil_op_valid = true;
    }
  }

  const uint32_t operation = regs[kRegColorOperation];
  if (Bits(operation, 0, 2) != 0) {
    static bool logged = false;
    LogOnce(&logged, "fragment operation mode", Bits(operation, 0, 2));
  }
  const bool blend_enable = (operation & 0x100) != 0;
  if (!gGl.blend_mode_valid || gGl.blend_enabled != blend_enable) {
    if (blend_enable) {
      if (trace::Counting()) ++trace::calls.toggle;
      glEnable(GL_BLEND);
    } else {
      if (trace::Counting()) ++trace::calls.toggle;
      glDisable(GL_BLEND);
    }
    gGl.blend_enabled = blend_enable;
    gGl.blend_mode_valid = true;
  }
  if (blend_enable) {
    const uint32_t blend = regs[kRegBlendFunc];
    if (!gGl.blend_func_valid || gGl.blend_func_reg != blend) {
      glBlendEquationSeparate(BlendEquation(Bits(blend, 0, 3)),
                              BlendEquation(Bits(blend, 8, 3)));
      glBlendFuncSeparate(
          BlendFactor(Bits(blend, 16, 4)), BlendFactor(Bits(blend, 20, 4)),
          BlendFactor(Bits(blend, 24, 4)), BlendFactor(Bits(blend, 28, 4)));
      gGl.blend_func_reg = blend;
      gGl.blend_func_valid = true;
    }
    const uint32_t bcol = regs[kRegBlendColor];
    if (!gGl.blend_color_valid || gGl.blend_color_reg != bcol) {
      GLfloat color[4];
      Rgba(bcol, color);
      glBlendColor(color[0], color[1], color[2], color[3]);
      gGl.blend_color_reg = bcol;
      gGl.blend_color_valid = true;
    }
  } else {
    const uint32_t logic = Bits(regs[kRegLogicOp], 0, 4);
    if (logic != 3) {  // copy
      static bool logged = false;
      LogOnce(&logged, "logic op drawn as copy", logic);
    }
  }
}

GLenum AttribType(uint32_t format) {
  static const GLenum kTypes[] = {GL_BYTE, GL_UNSIGNED_BYTE, GL_SHORT, GL_FLOAT};
  return kTypes[format & 3];
}

uint32_t AttribBytes(uint32_t format) {
  static const uint32_t kBytes[] = {1, 1, 2, 4};
  return kBytes[format & 3];
}

struct VertexBuffer {
  Validation validation;
  VertexSnapshot snapshot;
  GLuint id = 0;
};

constexpr uint32_t kVertexBudget = 8u << 20;
constexpr uint32_t kVertexMaxEntries = 1024;
constexpr uint32_t kVertexEvictFrames = 180;
constexpr uint32_t kIndexBudget = 2u << 20;
constexpr uint32_t kIndexMaxEntries = 512;
constexpr uint32_t kIndexEvictFrames = 180;

bool gVertexCache = true;
uint32_t gVertexFrame = 1;
uint32_t gVertexBytes = 0;
std::unordered_map<uint64_t, VertexBuffer> gVertexBuffers;

bool gIndexCache = false;
int gStreamPolicy = 2;
struct ElementBuffer : IndexSnapshot {
  GLuint id = 0;
  bool eligible = false;
  bool extended = false;
  bool grouped = false;
  uint32_t buffered_frame = 0;
};
uint32_t gIndexBytes = 0;
std::unordered_map<uint64_t, ElementBuffer> gIndices;

void DropElements(ElementBuffer& entry) {
  if (!entry.id) return;
  if (gGl.element_buffer == entry.id) gGl.BindElements(0);
  glDeleteBuffers(1, &entry.id);
  entry.id = 0;
}

uint32_t IndexLimit(const uint8_t* data, uint32_t count, bool shorts,
                    ElementBuffer** stable, ElementBuffer** tracked) {
  const uint32_t size = count * (shorts ? 2u : 1u);
  const auto addr = reinterpret_cast<uintptr_t>(data);
  const bool cacheable =
      gIndexCache && CacheIndexRange(addr, count, shorts, gStreamPolicy == 2);
  const bool perf = PerfEnabled();
  if (!cacheable || gIndices.empty()) {
    if (perf) PerfAccum().index_scan_bytes += size;
    return MaxIndexFast(data, count, shorts);
  }
  const uint64_t key = (uint64_t{addr} << 32) | (count << 1) | shorts;
  auto it = gIndices.find(key);
  if (it == gIndices.end() || !it->second.eligible ||
      (it->second.extended && gStreamPolicy != 2) ||
      (it->second.grouped && !gGroupStreams)) {
    if (perf) PerfAccum().index_scan_bytes += size;
    return MaxIndexFast(data, count, shorts);
  }
  auto& entry = it->second;
  *tracked = &entry;
  if (perf) PerfAccum().index_cmp_bytes += size;
  const bool next_frame = entry.snapshot.frame != gVertexFrame;
  const bool matched = entry.UpdateFast(data, count, shorts, gVertexFrame);
  if (matched) {
    if (perf) PerfAccum().index_reuse += count;
    if (entry.id || next_frame) *stable = &entry;
  } else {
    DropElements(entry);
  }
  return entry.maximum;
}

void DropBuffer(VertexBuffer& entry) {
  if (entry.id) {
    for (auto& binding : gGl.bindings) {
      if (binding.kind == AttribBinding::Array && binding.buffer == entry.id) {
        binding.kind = AttribBinding::Empty;
      }
    }
    if (gGl.array_buffer == entry.id) gGl.BindArray(0);
    glDeleteBuffers(1, &entry.id);
    entry.id = 0;
  }
}

GLuint BindStaticStream(const uint8_t* data, uint32_t bytes,
                        const StreamGroup* group = nullptr) {
  const auto address = reinterpret_cast<uintptr_t>(data);
  const uint64_t key = (uint64_t{address} << 32) | bytes | (group ? 0x80000000u : 0);
  auto it = gVertexBuffers.find(key);
  if (it == gVertexBuffers.end()) {
    if (gVertexBytes + bytes > kVertexBudget ||
        gVertexBuffers.size() >= kVertexMaxEntries) {
      return 0;
    }
    it = gVertexBuffers.try_emplace(key).first;
    gVertexBytes += bytes;
  }
  auto& entry = it->second;
  const auto version = group ? 0 : gDirtyPages.Version(address, bytes);
  // Always compare the complete group, including on alternate replay passes.
  const bool clean = !group && !(address & 3) &&
                     entry.validation.Clean(version, gVertexFrame, gDrawFrame) &&
                     entry.id;
  VertexSnapshot::Use use;
  if (clean && gCacheMode == 1) {
    entry.snapshot.frame = gVertexFrame;
    use = VertexSnapshot::Use::Reuse;
  } else {
    use = group ? group->Observe(entry.snapshot, gVertexFrame, entry.id != 0)
                : entry.snapshot.ObserveFast(data, bytes, gVertexFrame, entry.id != 0);
    const bool changed = use == VertexSnapshot::Use::Client;
    if (clean && changed) RDebug::Printf("OOT3D cache audit vertex miss %u", bytes);
    if (!group && (!clean || changed))
      entry.validation.Record(version, gVertexFrame, !changed, bytes);
    if (PerfEnabled()) {
      auto& acc = PerfAccum();
      acc.vbo_check_bytes += bytes;
      if (entry.validation.reason == Validation::Gap) acc.gap_bytes += bytes;
      if (entry.validation.reason == Validation::Page) acc.page_bytes += bytes;
      if (entry.validation.reason == Validation::Periodic)
        acc.periodic_bytes += bytes;
    }
  }
  if (use == VertexSnapshot::Use::Client) {
    DropBuffer(entry);
    return 0;
  }
  if (use == VertexSnapshot::Use::Upload) {
    glGenBuffers(1, &entry.id);
    if (!entry.id) Fatal("generate vertex buffer", bytes);
    gGl.BindArray(entry.id);
    if (trace::Counting()) ++trace::calls.upload;
    glBufferData(GL_ARRAY_BUFFER, bytes, entry.snapshot.bytes.data(), GL_STATIC_DRAW);
    CheckGl("vertex buffer upload");
    if (PerfEnabled()) PerfAccum().vbo_upload_bytes += bytes;
  } else {
    gGl.BindArray(entry.id);
    if (PerfEnabled()) PerfAccum().vbo_reuse_bytes += bytes;
  }
  return entry.id;
}

enum class Storage { Client, Aligned, Packed, Grouped };

// Binds every vertex attribute for vertices [0, vertex_end).
Storage SetAttributes(const PicaState& state, const Program& p,
                      uint32_t vertex_end, Attribute* inputs = nullptr,
                      bool indexed = false) {
  const uint32_t* regs = state.regs;
  const uint32_t base = (regs[kRegAttribBufferBase] & 0x1FFFFFFE) << 3;
  const uint64_t formats =
      static_cast<uint64_t>(regs[kRegAttribFormatHigh] & 0xFFFF) << 32 |
      regs[kRegAttribFormatLow];
  const uint32_t defaults = Bits(regs[kRegAttribFormatHigh], 16, 12);
  const uint32_t count = Bits(regs[kRegAttribFormatHigh], 28, 4) + 1;
  const uint64_t map =
      static_cast<uint64_t>(regs[kRegVsAttribMapHigh]) << 32 | regs[kRegVsAttribMapLow];
  Storage storage = Storage::Aligned;
  const bool count_vbuf = !inputs && PerfEnabled();
  bool bound[16] = {};
  StreamGroup group;
  const bool combine = gGroupStreams && indexed && !inputs && gVertexCache &&
                       gIndexCache && gStreamPolicy == 2 &&
                       regs[kRegNumVertices] >= 128 &&
                       group.Plan(regs, p.location, vertex_end);
  if (combine) {
    group.Resolve(PhysicalPointer);
    const auto buffer = BindStaticStream(group.sources[0], group.bytes, &group);
    storage = buffer ? Storage::Grouped : Storage::Client;
    if (!buffer) gGl.BindArray(0);
    for (unsigned i = 0; i < group.used; ++i) {
      const auto& s = group.slices[i];
      const void* ptr = buffer ? reinterpret_cast<const void*>(s.offset) : group.sources[i];
      gGl.EnableAttrib(s.location);
      bound[s.location] = true;
      if (!gGl.bindings[s.location].ReuseArray(
              buffer, ptr, s.format, s.size, s.stride)) {
        if (trace::Counting()) ++trace::calls.attrib;
        glVertexAttribPointer(s.location, s.size, AttribType(s.format),
                              GL_FALSE, s.stride, ptr);
      }
      if (count_vbuf) PerfAccum().vbuf_bytes += s.bytes;
    }
    if (buffer) {
      if (trace::Counting()) {
        ++trace::calls.group_draws;
        trace::calls.group_indices += regs[kRegNumVertices];
        trace::calls.group_bytes += group.bytes;
      }
      if (PerfEnabled()) {
        ++PerfAccum().group_draws;
        PerfAccum().group_indices += regs[kRegNumVertices];
        PerfAccum().group_bytes += group.bytes;
      }
    }
  }
  for (uint32_t j = 0; !combine && j < 12; ++j) {
    const uint32_t* loader = regs + kRegAttribLoader0 + 3 * j;
    const uint32_t components = Bits(loader[2], 28, 4);
    const uint32_t stride = Bits(loader[2], 16, 8);
    const uint32_t start = base + Bits(loader[0], 0, 28);
    uint32_t offset = 0;
    bool loader_used = false;
    // Stage the live fields so the upload ends exactly at the last field.
    struct Field {
      int location;
      uint32_t size, format, offset;
    } fields[15];
    unsigned used = 0;
    uint32_t extent = 0;
    for (uint32_t k = 0; k < components; ++k) {
      const uint32_t attr = k < 8 ? Bits(loader[1], 4 * k, 4) : Bits(loader[2], 4 * (k - 8), 4);
      if (attr >= 12) {  // 4, 8, 12 or 16 bytes of padding
        offset = (offset + 3) & ~3u;
        offset += 4 * (attr - 11);
        continue;
      }
      const uint32_t format = static_cast<uint32_t>(formats >> (4 * attr)) & 3;
      const uint32_t size = (static_cast<uint32_t>(formats >> (4 * attr + 2)) & 3) + 1;
      const uint32_t bytes = AttribBytes(format);
      offset = (offset + bytes - 1) & ~(bytes - 1);
      if (attr < count && !(defaults & (1u << attr))) {
        const int reg = (map >> (4 * attr)) & 15;
        const int location = inputs ? reg : p.location[reg];
        if (location >= 0 && vertex_end) {
          if (inputs) {
            const uint8_t* data =
                PhysicalPointer(start + offset, (vertex_end - 1) * stride + size * bytes);
            inputs[location] = {data, stride, format, size};
          } else {
            fields[used++] = {location, size, format, offset};
            extent = offset + size * bytes;
            loader_used = true;
          }
          bound[location] = true;
        }
      }
      offset += size * bytes;
    }
    if (!loader_used) continue;
    const uint32_t length = (vertex_end - 1) * stride + extent;
    const uint8_t* stream = PhysicalPointer(start, length);
    GLuint buffer = 0;
    const bool packed = (start & 3) && gStreamPolicy && stride == 3 &&
                        extent == 3 && used == 1 && fields[0].format <= 1 &&
                        fields[0].size == 3 && !fields[0].offset;
    if (gVertexCache && stride >= extent && (!(start & 3) || packed) &&
        length >= 1024 && length <= 128 * 1024) {
      buffer = BindStaticStream(stream, length);
    }
    if (!buffer) {
      storage = Storage::Client;
      gGl.BindArray(0);
    } else if (packed) {
      if (storage != Storage::Client) storage = Storage::Packed;
      if (trace::Counting()) trace::calls.packed_bytes += length;
    }
    for (unsigned i = 0; i < used; ++i) {
      const auto& field = fields[i];
      gGl.EnableAttrib(field.location);
      const void* ptr = buffer ? reinterpret_cast<const void*>(field.offset)
                               : stream + field.offset;
      if (!gGl.bindings[field.location].ReuseArray(
              buffer, ptr, field.format, field.size, stride)) {
        if (trace::AttribEnabled()) {
          if (trace::Counting()) ++trace::calls.attrib;
          glVertexAttribPointer(field.location, field.size, AttribType(field.format),
                                GL_FALSE, stride, ptr);
        }
      }
    }
    if (count_vbuf) {
      PerfAccum().vbuf_bytes += vertex_end * stride;
    }
  }
  for (uint32_t attr = 0; attr < count; ++attr) {
    const int reg = (map >> (4 * attr)) & 15;
    const int location = inputs ? reg : p.location[reg];
    if (location >= 0 && !bound[location]) {
      if (inputs) {
        inputs[location] = {reinterpret_cast<const uint8_t*>(state.fixed[attr]),
                            0, 3, 4};
        continue;
      }
      gGl.DisableAttrib(location);
      if (!gGl.bindings[location].ReuseFixed(state.fixed[attr])) {
        if (trace::AttribEnabled()) {
          if (trace::Counting()) ++trace::calls.attrib;
          glVertexAttrib4fv(location, state.fixed[attr]);
        }
      }
      bound[location] = true;
    }
  }
  if (inputs) return Storage::Client;
  for (int location = 0; location < gMaxAttribs; ++location) {
    if (!bound[location]) {
      gGl.DisableAttrib(location);
    }
  }
  gGl.attrib_mask_valid = true;
  return storage;
}

}  // namespace

void trace::ClearTargets() {
  if (trace::Counting()) ++trace::calls.toggle;
  glDisable(GL_SCISSOR_TEST);
  glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
  glDepthMask(GL_TRUE);
  glStencilMask(0xff);
  for (auto& t : gTargets) {
    if (t.is_bottom) continue;
    if (trace::Counting()) ++trace::calls.fbo;
    glBindFramebuffer(GL_FRAMEBUFFER, t.fbo);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
  }
  InvalidateGlState();
}

void SetIndexCache(bool enabled) { gIndexCache = enabled; }

void SetVertexCache(bool enabled) { gVertexCache = enabled; }
void SetStreamPolicy(int policy) {
  gStreamPolicy = policy == 1 || policy == 2 ? policy : 0;
}

void SetTopHalfScale(bool enabled) { gTopHalfScale = enabled; }

void SetBottomVisible(bool visible) { gBottomVisible = visible; }

void PrepareClientArrays() {
  gGl.BindElements(0);
  gGl.BindArray(0);
}

void InvalidateGlState() { gGl.Invalidate(); }

void BindCachedTexture(uint32_t unit, bool cube, GLuint texture) {
  gGl.BindTexture(unit, cube, texture);
}

void InvalidateBoundTexture(GLuint texture) {
  if (gGl.texcube0_valid && gGl.texcube0 == texture) {
    gGl.texcube0_valid = false;
    gGl.texcube0 = 0;
  }
  for (int i = 0; i < 5; ++i) {
    if (gGl.tex2d_valid[i] && gGl.tex2d[i] == texture) {
      gGl.tex2d_valid[i] = false;
      gGl.tex2d[i] = 0;
    }
  }
}

// cmd_stats=4: program per draw this frame, and whether the draw could move
// within a run of opaque depth-tested draws to the same target.
struct ProgramUse {
  uint32_t program, target;
  bool opaque;
  uint32_t c_count, cb_count, vs_bytes, fs_bytes;
};
std::vector<ProgramUse> gProgramUses;
struct ProgramTotals {
  uint32_t frames = 0, draws = 0, switches = 0, sorted = 0, opaque = 0, distinct = 0;
} gProgramTotals;

void NoteProgram(const uint32_t* regs, const Program& p, const Target& t) {
  const uint32_t blend = regs[kRegBlendFunc];
  const bool replace = !(regs[kRegColorOperation] & 0x100) ||
                       ((blend & 0x707) == 0 && Bits(blend, 16, 4) == 1 &&
                        Bits(blend, 20, 4) == 0 && Bits(blend, 24, 4) == 1 &&
                        Bits(blend, 28, 4) == 0);
  const uint32_t depth = regs[kRegDepthColorMask];
  const uint32_t func = Bits(depth, 4, 3);
  const bool opaque = replace && (depth & 1) && (depth & 0x1000) && (func == 4 || func == 5) &&
                      !(regs[0x105] & 1);
  gProgramUses.push_back({p.number, t.fbo, opaque, uint32_t(p.c_count), uint32_t(p.cb_count),
                          p.vs_bytes, p.fs_bytes});
}

void ReportPrograms() {
  auto& uses = gProgramUses;
  if (uses.empty()) return;
  auto& t = gProgramTotals;
  ++t.frames;
  t.draws += uses.size();
  uint32_t last = ~0u;
  std::vector<uint32_t> seen;
  for (const auto& u : uses) {
    t.switches += u.program != last;
    last = u.program;
    t.opaque += u.opaque;
    if (std::find(seen.begin(), seen.end(), u.program) == seen.end()) seen.push_back(u.program);
  }
  t.distinct += seen.size();
  // Stable sort by program inside each opaque run, starting from the program
  // of the draw before the run.
  last = ~0u;
  for (size_t i = 0; i < uses.size();) {
    if (!uses[i].opaque) {
      t.sorted += uses[i].program != last;
      last = uses[i++].program;
      continue;
    }
    size_t j = i;
    while (j < uses.size() && uses[j].opaque && uses[j].target == uses[i].target) ++j;
    std::vector<uint32_t> run;
    for (size_t k = i; k < j; ++k)
      if (std::find(run.begin(), run.end(), uses[k].program) == run.end())
        run.push_back(uses[k].program);
    // The previous program first, then in order of first use.
    const auto prev = std::find(run.begin(), run.end(), last);
    t.sorted += run.size() - (prev != run.end());
    if (prev != run.end()) std::rotate(run.begin(), prev, prev + 1);
    last = run.back();
    i = j;
  }
  if (t.frames % 100 == 0) {
    RDebug::Printf("OOT3D programs frames=%u draws=%u switches=%u sorted=%u opaque=%u distinct=%u",
                   t.frames, t.draws, t.switches, t.sorted, t.opaque, t.distinct);
    char line[400];
    int len = 0;
    for (size_t i = 0; i < uses.size() && len < 380; ++i)
      len += std::snprintf(line + len, sizeof(line) - len, "%s%u", uses[i].opaque ? " " : " *",
                           uses[i].program);
    RDebug::Printf("OOT3D programs sample%s", line);
    // Size of each program used this frame, with its draws and switches into it.
    std::vector<uint32_t> done;
    for (const auto& u : uses) {
      if (std::find(done.begin(), done.end(), u.program) != done.end()) continue;
      done.push_back(u.program);
      uint32_t draws = 0, entries = 0, prev = ~0u;
      for (const auto& v : uses) {
        if (v.program == u.program) {
          ++draws;
          entries += prev != u.program;
        }
        prev = v.program;
      }
      RDebug::Printf("OOT3D programs size p=%u c=%u cb=%u vs=%u fs=%u draws=%u entries=%u",
                     u.program, u.c_count, u.cb_count, u.vs_bytes, u.fs_bytes, draws, entries);
    }
    t = ProgramTotals{};
  }
  uses.clear();
}

void EndFrame() {
  if (ProgramStats()) ReportPrograms();
  gGl.BindElements(0);
  if (gProgramOrdinal) {
    ++gDrawFrame;
  } else if (PerfEnabled()) {
    ++PerfAccum().empty_presents;
  }
  gProgramOrdinal = 0;
  for (Target& t : gTargets) {
    if (t.drawn_this_frame) {
      t.has_rendered = true;
      t.drawn_this_frame = false;
    }
  }
  EndTextureFrame();
  ++gVertexFrame;
  if ((gVertexFrame & 7u) == 0 || gIndexBytes > (kIndexBudget * 3) / 4 ||
      gVertexBytes > (kVertexBudget * 3) / 4) {
    const uint32_t index_age =
        gIndexBytes > (kIndexBudget * 3) / 4 ? 30u : kIndexEvictFrames;
    for (auto it = gIndices.begin(); it != gIndices.end();) {
      const auto& snapshot = it->second.snapshot;
      if (gVertexFrame - snapshot.frame > index_age) {
        DropElements(it->second);
        gIndexBytes -= snapshot.bytes.size();
        it = gIndices.erase(it);
      } else {
        ++it;
      }
    }
    const uint32_t vertex_age =
        gVertexBytes > (kVertexBudget * 3) / 4 ? 30u : kVertexEvictFrames;
    for (auto it = gVertexBuffers.begin(); it != gVertexBuffers.end();) {
      auto& entry = it->second;
      if (gVertexFrame - entry.snapshot.frame > vertex_age) {
        DropBuffer(entry);
        gVertexBytes -= entry.snapshot.bytes.size();
        it = gVertexBuffers.erase(it);
      } else {
        ++it;
      }
    }
  }
}

int MaxVertexAttribs() { return gMaxAttribs; }

void SetGlAbortHandler(GlAbortFn handler) { gAbortHandler = handler; }

GlFailureInfo LastGlFailureInfo() { return gLastInfo; }

void InitRenderer() {
  gGl.Invalidate();
  const char* extensions = reinterpret_cast<const char*>(glGetString(GL_EXTENSIONS));
  gHasPackedDepthStencil = extensions && std::strstr(extensions, "GL_OES_packed_depth_stencil");
  RDebug::Printf("OOT3D gpu renderer: %s / packed depth-stencil %d",
                 reinterpret_cast<const char*>(glGetString(GL_RENDERER)),
                 gHasPackedDepthStencil);
  if (profile::Enabled()) {
    std::string info = "renderer: ";
    auto add = [&](const char* label, const GLubyte* s) {
      info += label;
      info += s ? reinterpret_cast<const char*>(s) : "(null)";
      info += "\n";
    };
    add("", glGetString(GL_RENDERER));
    add("vendor: ", glGetString(GL_VENDOR));
    add("version: ", glGetString(GL_VERSION));
    add("extensions: ", glGetString(GL_EXTENSIONS));
    const EGLDisplay display = eglGetCurrentDisplay();
    add("egl vendor: ", reinterpret_cast<const GLubyte*>(eglQueryString(display, EGL_VENDOR)));
    add("egl version: ", reinterpret_cast<const GLubyte*>(eglQueryString(display, EGL_VERSION)));
    add("egl extensions: ",
        reinterpret_cast<const GLubyte*>(eglQueryString(display, EGL_EXTENSIONS)));
    profile::WriteInfo(info.c_str());
  }
  glGetIntegerv(GL_MAX_VERTEX_ATTRIBS, &gMaxAttribs);
  if (gMaxAttribs < 8) {
    Fatal("fewer than 8 vertex attributes", gMaxAttribs);
  }
  if (gMaxAttribs > 16) {
    gMaxAttribs = 16;
  }
}

namespace {
template <typename Submit>
inline void SubmitDraw(unsigned count, bool triangles, Submit submit) {
  if (!trace::Counting()) {
    submit(count);
    return;
  }
  const unsigned n = trace::DrawCount(count, triangles);
  const unsigned at = trace::calls.candidates;
  auto mark = [at](trace::Stage stage) {
    trace::segments.Mark({PerfNowUs(), PerfGpuCpuUs()}, stage, at);
  };
  if (trace::mode == trace::Profile) mark(trace::Prepare);
  if (n) submit(n);
  if (trace::mode == trace::Profile) {
    mark(trace::DriverDraw);
  } else if (trace::mode != trace::Capture && !(at & 15u)) {
    mark(trace::Block);
  }
}
}  // namespace

void Draw(const PicaState& state, bool indexed) {
  const uint32_t* regs = state.regs;
  Target& target = GetTarget(regs);
  if (!gBottomVisible && target.is_bottom && target.has_rendered) {
    if (PerfEnabled()) {
      ++PerfAccum().skipped_bottom;
    }
    return;
  }
  target.drawn_this_frame = true;
  ++gTotalDraws;
  const bool perf = PerfEnabled();
  const bool detailed = PerfDrawTiming();
  const bool expanded = (regs[kRegGeostageConfig] & 3) == 2;
  // Without a geometry shader, the shader topology assembles a triangle list.
  const uint32_t topology = Bits(regs[kRegPrimitiveConfig], 8, 2);
  static const GLenum kModes[] = {GL_TRIANGLES, GL_TRIANGLE_STRIP, GL_TRIANGLE_FAN,
                                  GL_TRIANGLES};
  gGl.BindFramebuffer(target.fbo);
  const uint32_t count = regs[kRegNumVertices];
  gLastInfo = {};
  gLastInfo.draws = gTotalDraws;
  gLastInfo.programs = static_cast<uint32_t>(gPrograms.size());
  gLastInfo.targets = static_cast<uint32_t>(gTargets.size());
  gLastInfo.indexed = indexed;
  gLastInfo.expanded_gs = expanded;
  gLastInfo.topology = topology;
  gLastInfo.count = count;
  gLastInfo.target_w = target.width;
  gLastInfo.target_h = target.height;
  gLastInfo.target_color_fmt = target.color_format;
  gLastInfo.target_depth_fmt = target.depth_format;

  const uint64_t t_prog0 = detailed ? PerfNowUs() : 0;
  Program& p = const_cast<Program&>(GetProgram(state));
  RecordProgramInfo(p);
  if (ProgramStats()) NoteProgram(regs, p, target);
  const bool switched = !gGl.program_valid || gGl.program != p.id;
  gGl.UseProgram(p.id);
  const int64_t c_uni0 = detailed ? PerfGpuCpuUs() : 0;
  const uint64_t t_uni0 = detailed ? PerfNowUs() : 0;
  SetUniforms(p, state);
  const uint64_t t_tex0 = detailed ? PerfNowUs() : 0;
  if (detailed) {
    const int64_t c_uni1 = PerfGpuCpuUs();
    auto& u = PerfAccum().uni;
    const uint64_t cpu = c_uni0 >= 0 && c_uni1 >= c_uni0 ? c_uni1 - c_uni0 : 0;
    u.cpu_us += cpu;
    if (switched) {
      ++u.switch_n;
      u.switch_us += t_tex0 - t_uni0;
      u.switch_cpu_us += cpu;
    }
  }
  for (uint32_t unit = 0; unit < 3; ++unit) {
    if (p.tex[unit] >= 0 && (regs[kRegTexUnitConfig] & (1u << unit))) {
      BindTexture(unit, regs);
    }
  }
  const uint64_t t_lut0 = detailed ? PerfNowUs() : 0;
  if (p.lights >= 0) {
    BindLights(state);
  }
  const bool has_fog = p.fog_sampler >= 0 && (regs[kRegTexEnvUpdateBuffer] & 7);
  if (has_fog) {
    BindFog(state);
  }
  const uint64_t t_state0 = detailed ? PerfNowUs() : 0;
  SetFixedFunction(regs, target);
  if (trace::mode == trace::Clip) {
    if (!gGl.scissor_enabled) {
      glEnable(GL_SCISSOR_TEST);
      ++trace::calls.toggle;
    }
    glScissor(0, 0, 0, 0);
    gGl.scissor_mode_valid = gGl.scissor_box_valid = false;
  }
  const uint64_t t_attr0 = detailed ? PerfNowUs() : 0;
  if (detailed) {
    auto& acc = PerfAccum();
    auto& peak = acc.peak;
    const auto at = gProgramOrdinal;
    acc.prog_us += peak.Record(DrawPeak::Program, at, p.number, t_prog0, t_uni0);
    acc.uniform_us += peak.Record(DrawPeak::Uniforms, at, p.number, t_uni0, t_tex0);
    acc.tex_us += peak.Record(DrawPeak::Texture, at, p.number, t_tex0, t_state0);
    if (t_state0 >= t_lut0) acc.lut_us += t_state0 - t_lut0;
    acc.state_us += peak.Record(DrawPeak::State, at, p.number, t_state0, t_attr0);
  }
  if (!count) {
    return;
  }
  if (perf) {
    auto& acc = PerfAccum();
    ++acc.draws;
    acc.verts += count;
    if (expanded) ++acc.gs_draws;
    if (p.constants.split_skin || p.vs_dyn_reads > 0) {
      ++acc.skin_draws;
      acc.skin_verts += count;
    }
    if (has_fog) ++acc.fog_draws;
    if (regs[kRegColorOperation] & 0x100) ++acc.blend_draws;
  }
  auto record_draw = [&](uint64_t start, uint64_t end, int64_t cpu0 = -1) {
    auto& acc = PerfAccum();
    if (cpu0 >= 0) {
      const int64_t cpu1 = PerfGpuCpuUs();
      if (cpu1 >= cpu0) acc.uni.draw_cpu_us += cpu1 - cpu0;
    }
    if (switched && end >= start) acc.uni.draw_switch_us += end - start;
    acc.attr_us += acc.peak.Record(DrawPeak::Attributes, gProgramOrdinal, p.number,
                                   t_attr0, start);
    acc.draw_us += acc.peak.Record(DrawPeak::Draw, gProgramOrdinal, p.number,
                                   start, end);
  };
  auto after = [&] {
    if (!p.tested) {
      CheckGl("first_draw_post");
      p.tested = true;
    }
  };
  auto geometry = [&](uint32_t end, const uint8_t* indices, bool shorts,
                      uint32_t first) {
    gGl.BindArray(0);
    Attribute attrs[16]{};
    SetAttributes(state, p, end, attrs);
    static std::vector<Emitted> triangles;
    triangles.clear();
    ExpandGeometry(state, attrs, indices, shorts, first, count, triangles);
    if (triangles.empty()) {
      if (detailed) {
        const auto end = PerfNowUs();
        record_draw(end, end);
      }
      return;
    }
    for (int i = 0; i < gMaxAttribs; ++i) {
      gGl.DisableAttrib(i);
    }
    gGl.attrib_mask_valid = true;
    gGl.ResetBindings();
    for (int i = 0; i < 7; ++i) {
      const int location = p.location[i];
      if (location < 0) {
        continue;
      }
      gGl.EnableAttrib(location);
      if (trace::AttribEnabled()) {
        if (trace::Counting()) ++trace::calls.attrib;
        glVertexAttribPointer(location, 4, GL_FLOAT, GL_FALSE, sizeof(Emitted),
                              triangles[0].output[i].v);
      }
    }
    const int64_t c_draw0 = detailed ? PerfGpuCpuUs() : -1;
    const uint64_t t_draw0 = detailed ? PerfNowUs() : 0;
    SubmitDraw(triangles.size(), true, [](unsigned n) {
      glDrawArrays(GL_TRIANGLES, 0, n);
    });
    if (detailed) {
      record_draw(t_draw0, PerfNowUs(), c_draw0);
    }
    after();
  };
  if (indexed) {
    const uint32_t base = (regs[kRegAttribBufferBase] & 0x1FFFFFFE) << 3;
    const uint32_t index_reg = regs[kRegIndexBuffer];
    const bool shorts = index_reg >> 31;
    const uint8_t* indices =
        PhysicalPointer(base + Bits(index_reg, 0, 28), count * (shorts ? 2 : 1));
    if (perf) {
      PerfAccum().vbuf_bytes += count * (shorts ? 2u : 1u);
    }
    ElementBuffer* stable = nullptr;
    ElementBuffer* tracked = nullptr;
    const uint32_t max = expanded
                             ? MaxIndexFast(indices, count, shorts)
                             : IndexLimit(indices, count, shorts, &stable, &tracked);
    gLastInfo.max_index = max;
    if (expanded) {
      return geometry(max + 1, indices, shorts, 0);
    }
    const auto storage = SetAttributes(
        state, p, max + 1, nullptr,
        CacheIndexRange(reinterpret_cast<uintptr_t>(indices), count, shorts, true));
    const auto addr = reinterpret_cast<uintptr_t>(indices);
    const bool extended = storage == Storage::Packed || (addr & 3);
    const bool buffered = storage != Storage::Client &&
                          (!extended || gStreamPolicy == 2);
    if (tracked) {
      if (buffered) {
        tracked->eligible = true;
        tracked->extended = extended;
        tracked->grouped = storage == Storage::Grouped;
        tracked->buffered_frame = gVertexFrame;
      } else if (gVertexFrame - tracked->buffered_frame > 1) {
        tracked->eligible = false;
        DropElements(*tracked);
      }
    } else if (buffered && gIndexCache &&
               CacheIndexRange(addr, count, shorts, gStreamPolicy == 2)) {
      const uint32_t size = count * (shorts ? 2u : 1u);
      const uint64_t key =
          (uint64_t{reinterpret_cast<uintptr_t>(indices)} << 32) |
          (count << 1) | shorts;
      auto it = gIndices.find(key);
      if (it != gIndices.end()) {
        auto& entry = it->second;
        entry.eligible = true;
        entry.extended = extended;
        entry.grouped = storage == Storage::Grouped;
        entry.buffered_frame = gVertexFrame;
        entry.shorts = shorts;
        entry.maximum = max;
        entry.snapshot.frame = gVertexFrame;
        if (!entry.snapshot.MatchesFast(indices, size)) {
          entry.snapshot.bytes.assign(indices, indices + size);
          DropElements(entry);
        }
      } else if (gIndexBytes + size <= kIndexBudget &&
                 gIndices.size() < kIndexMaxEntries) {
        auto& entry = gIndices.try_emplace(key).first->second;
        entry.eligible = true;
        entry.extended = extended;
        entry.grouped = storage == Storage::Grouped;
        entry.buffered_frame = gVertexFrame;
        entry.shorts = shorts;
        entry.maximum = max;
        entry.snapshot.frame = gVertexFrame;
        entry.snapshot.bytes.assign(indices, indices + size);
        gIndexBytes += size;
      }
    }
    // Avoid mixed client arrays and element buffers on the handset driver.
    const bool use_elements = buffered && stable;
    if (use_elements) {
      const auto bytes = stable->snapshot.bytes.size();
      const bool upload = !stable->id;
      if (upload) glGenBuffers(1, &stable->id);
      if (!stable->id) Fatal("generate element buffer", count);
      gGl.BindElements(stable->id);
      if (upload) {
        if (trace::Counting()) ++trace::calls.upload;
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, bytes,
                     stable->snapshot.bytes.data(), GL_STATIC_DRAW);
        CheckGl("element buffer upload");
        if (perf) PerfAccum().ebo_upload_bytes += bytes;
      } else if (perf) {
        PerfAccum().ebo_reuse_bytes += bytes;
      }
    } else {
      gGl.BindElements(0);
    }
    const int64_t c_draw0 = detailed ? PerfGpuCpuUs() : -1;
    const uint64_t t_draw0 = detailed ? PerfNowUs() : 0;
    SubmitDraw(count, kModes[topology] == GL_TRIANGLES, [&](unsigned n) {
      if (use_elements && trace::Counting()) {
        trace::calls.ebo_indices += n;
        ++trace::calls.ebo_draws;
      }
      glDrawElements(kModes[topology], n,
                     shorts ? GL_UNSIGNED_SHORT : GL_UNSIGNED_BYTE,
                     use_elements ? nullptr : indices);
    });
    if (use_elements && storage != Storage::Grouped) gGl.BindElements(0);
    if (detailed) {
      record_draw(t_draw0, PerfNowUs(), c_draw0);
    }
    after();
  } else {
    const uint32_t first = regs[kRegVertexOffset];
    gLastInfo.max_index = first + count;
    if (expanded) {
      return geometry(first + count, nullptr, false, first);
    }
    SetAttributes(state, p, first + count);
    const int64_t c_draw0 = detailed ? PerfGpuCpuUs() : -1;
    const uint64_t t_draw0 = detailed ? PerfNowUs() : 0;
    SubmitDraw(count, kModes[topology] == GL_TRIANGLES, [&](unsigned n) {
      glDrawArrays(kModes[topology], first, n);
    });
    if (detailed) {
      record_draw(t_draw0, PerfNowUs(), c_draw0);
    }
    after();
  }
}

void FillTargetsPair(uint32_t s0, uint32_t v0, uint32_t e0, uint32_t c0,
                     uint32_t s1, uint32_t v1, uint32_t e1, uint32_t c1,
                     bool* hit0, bool* hit1) {
  *hit0 = false;
  *hit1 = false;
  auto* host0 = (s0 && e0 > s0) ? reinterpret_cast<uint8_t*>(s0) : nullptr;
  auto* host1 = (s1 && e1 > s1) ? reinterpret_cast<uint8_t*>(s1) : nullptr;
  for (Target& t : gTargets) {
    const bool c0_hit = host0 && t.color == host0;
    const bool d0_hit = host0 && t.depth == host0;
    const bool c1_hit = host1 && t.color == host1;
    const bool d1_hit = host1 && t.depth == host1;
    if (c0_hit || d0_hit) {
      *hit0 = true;
    }
    if (c1_hit || d1_hit) {
      *hit1 = true;
    }
    if (!c0_hit && !d0_hit && !c1_hit && !d1_hit) {
      continue;
    }
    if (!gBottomVisible && t.is_bottom && t.has_rendered) {
      continue;
    }
    GLbitfield mask = 0;
    gGl.BindFramebuffer(t.fbo);
    if (!gGl.scissor_mode_valid || gGl.scissor_enabled) {
      if (trace::Counting()) ++trace::calls.toggle;
      glDisable(GL_SCISSOR_TEST);
      gGl.scissor_mode_valid = true;
      gGl.scissor_enabled = false;
    }
    if (c0_hit || c1_hit) {
      const uint32_t val = c1_hit ? v1 : v0;
      uint8_t pixel[4];
      std::memcpy(pixel, &val, 4);
      uint8_t rgba[4];
      DecodePixel(t.color_format, pixel, rgba);
      if (!gGl.color_mask_valid || gGl.color_mask_bits != 0xF) {
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        gGl.color_mask_valid = true;
        gGl.color_mask_bits = 0xF;
      }
      glClearColor(rgba[0] / 255.0f, rgba[1] / 255.0f, rgba[2] / 255.0f,
                   rgba[3] / 255.0f);
      mask |= GL_COLOR_BUFFER_BIT;
    }
    if (d0_hit || d1_hit) {
      const uint32_t val = d1_hit ? v1 : v0;
      const uint32_t ctl = d1_hit ? c1 : c0;
      float depth;
      uint32_t stencil = 0;
      if (ctl & 0x200) {  // D24S8
        depth = (val & 0xFFFFFF) / 16777215.0f;
        stencil = val >> 24;
      } else if (ctl & 0x100) {
        depth = (val & 0xFFFFFF) / 16777215.0f;
      } else {
        depth = (val & 0xFFFF) / 65535.0f;
      }
      if (!gGl.depth_mask_valid || !gGl.depth_mask_val) {
        glDepthMask(GL_TRUE);
        gGl.depth_mask_valid = true;
        gGl.depth_mask_val = true;
      }
      if (!gGl.stencil_wmask_valid || gGl.stencil_wmask_val != 0xFF) {
        glStencilMask(0xFF);
        gGl.stencil_wmask_valid = true;
        gGl.stencil_wmask_val = 0xFF;
      }
      glClearDepthf(depth);
      glClearStencil(static_cast<GLint>(stencil));
      mask |= GL_DEPTH_BUFFER_BIT |
              (gHasPackedDepthStencil ? GL_STENCIL_BUFFER_BIT : 0);
    }
    glClear(mask);
  }
}

bool TransferFromTarget(const uint32_t* command) {
  auto* src = reinterpret_cast<uint8_t*>(command[1]);
  for (const Target& t : gTargets) {
    if (t.color != src) {
      continue;
    }
    auto* dst = reinterpret_cast<uint8_t*>(command[2]);
    const bool flipped = command[5] & 1;
    for (Alias& a : gAliases) {
      if (a.addr == dst) {
        a.texture = t.texture;
        a.flipped = flipped;
        return true;
      }
    }
    RDebug::Printf("OOT3D gpu display buffer 0x%08x shows target 0x%08x (%ux%u) flags 0x%x",
                   command[2], command[1], t.width, t.height, command[5]);
    gAliases.push_back({dst, t.texture, flipped});
    return true;
  }
  return false;
}

bool DisplayAlias(uint32_t addr, GLuint* texture, bool* flipped) {
  for (const Alias& a : gAliases) {
    if (a.addr == reinterpret_cast<uint8_t*>(addr)) {
      *texture = a.texture;
      *flipped = a.flipped;
      return true;
    }
  }
  return false;
}

}  // namespace oot3d::gpu
