// PICA draw calls on GLES2: render targets as FBOs, generated programs,
// guest vertex arrays with bounded static buffer reuse, fixed-function
// state mapped to GL.

#include "gpu/renderer.h"

#include <algorithm>
#include <bit>
#include <cstring>
#include <deque>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <GLES2/gl2ext.h>
#include <e32debug.h>

#ifndef GL_ETC1_RGB8_OES
#define GL_ETC1_RGB8_OES 0x8D64
#endif

#include "gpu/constant_upload.h"
#include "gpu/dirty_pages.h"
#include "gpu/draw_specialization.h"
#include "gpu/geometry.h"
#include "gpu/gpu.h"
#include "gpu/lookup.h"
#include "gpu/perf_stats.h"
#include "gpu/position_bound.h"
#include "gpu/program_hash.h"
#include "gpu/program_warmup.h"
#include "gpu/shader_dump.h"
#include "gpu/stall_trace.h"
#include "gpu/tev_shader_gen.h"
#include "gpu/vertex_cache.h"
#include "gpu/vshader_trans.h"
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
FogTable gFogTable;

using ShaderCache = std::unordered_map<std::string, GLuint>;
using Shader = ShaderCache::value_type;

struct VertexAnalysis {
  VertexPath path = VertexPath::Dynamic;
  uint32_t decisions = 0;
  PositionSlice position;
};

struct ProgramDesc {
  VertexConstants constants;
  uint32_t number = 0;
  uint64_t key = 0;
  uint32_t vs_bytes = 0, fs_bytes = 0, vs_dyn_reads = 0;
  uint32_t skin_bits = 0, vs_path = 0, input_mask = 0, output_mask = 0;
  GLint c_count = kFloatUniforms, cb_count = kSkinBoneRows,
        cn_count = kSkinBoneRows;
};

struct Program : ProgramDesc {
  const Shader* vertex = nullptr;
  const Shader* fragment = nullptr;
  uint32_t link_cost = 0;
  bool pending = false;
  bool drawn = false;
  bool cs_uses_bones = false;
  ConstantUpload upload;
  GLint row_locations[kFloatUniforms] = {};  // Encoded as location + 2.
  bool bone_valid = false;
  uint32_t palette_version = 0, weight_version = 0;
  uint32_t bone_versions[kSkinBoneRows] = {};
  GLint cb_rows[kSkinBoneRows] = {};  // Encoded as location + 2.
  GLint cn_rows[kSkinBoneRows] = {};
  bool misc_valid = false;
  GLuint id = 0;
  GLint c = -1, cb = -1, cn = -1, depth = -1, constant = -1, buffer_color = -1,
        alpha_ref = -1, border = -1, fog_sampler = -1;
  GLint constant_count = 6, border_count = 3;
  GLint tex[3] = {-1, -1, -1};
  GLint fog_color = -1, lights = -1, gas = -1;
  int location
      [16];  // GL attribute location of each input register, -1 if unused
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
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, id);
    element_buffer = id;
  }

  GLuint array_buffer = 0;
  void BindArray(GLuint id) {
    if (array_buffer == id) return;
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
      glBindFramebuffer(GL_FRAMEBUFFER, next);
      fbo = next;
      fbo_valid = true;
    }
  }

  void UseProgram(GLuint id) {
    if (!program_valid || program != id) {
      glUseProgram(id);
      program = id;
      program_valid = true;
    }
  }

  void ActiveTexture(uint32_t unit) {
    if (!unit_valid || active_unit != unit) {
      glActiveTexture(GL_TEXTURE0 + unit);
      active_unit = unit;
      unit_valid = true;
    }
  }

  // Switches the active unit only when a bind is actually issued: callers that
  // upload or set parameters afterwards must call ActiveTexture themselves.
  void BindTexture(uint32_t unit, bool cube, GLuint texture) {
    if (cube) {
      if (!texcube0_valid || texcube0 != texture) {
        ActiveTexture(unit);
        glBindTexture(GL_TEXTURE_CUBE_MAP, texture);
        texcube0 = texture;
        texcube0_valid = true;
      }
      return;
    }
    if (unit < 5) {
      if (!tex2d_valid[unit] || tex2d[unit] != texture) {
        ActiveTexture(unit);
        glBindTexture(GL_TEXTURE_2D, texture);
        tex2d[unit] = texture;
        tex2d_valid[unit] = true;
      }
    } else {
      ActiveTexture(unit);
      glBindTexture(GL_TEXTURE_2D, texture);
    }
  }

  void EnableAttrib(int location) {
    const uint32_t bit = 1u << location;
    if (!attrib_mask_valid || !(attrib_enabled_mask & bit)) {
      glEnableVertexAttribArray(location);
      attrib_enabled_mask |= bit;
    }
  }

  void DisableAttrib(int location) {
    const uint32_t bit = 1u << location;
    if (!attrib_mask_valid || (attrib_enabled_mask & bit)) {
      glDisableVertexAttribArray(location);
      attrib_enabled_mask &= ~bit;
    }
  }
};

std::vector<Target> gTargets;
std::vector<Alias> gAliases;
// Many PICA keys may select one GL program. Its uniforms and the shadow
// copies tracking them must always have exactly one owner.
std::deque<Program> gLinked;
std::unordered_map<uint64_t, Program*> gPrograms;
// Programs, vertex analyses and compiled shaders live for the GL context.
// unordered_map rehash preserves references. The short lookup tables below
// borrow those entries and never own a second copy of source or position code.
std::unordered_map<uint64_t, VertexAnalysis> gVertexAnalyses;

struct ProgramSlot : ProgramHashSlot {
  uint64_t vertex_hash = 0;
  uint32_t skin_bits = 0;
  bool selector = false, skip_fog = false;
  uint32_t decision_mask = 0;
  const VertexAnalysis* analysis = nullptr;
  Program* program = nullptr;
};

struct VertexStage {
  const Program* program = nullptr;
  const VertexAnalysis* analysis = nullptr;
  uint32_t skin_bits = 0;
  uint32_t varyings = 0;
  const Shader* shader = nullptr;
};

struct FragmentStage {
  FragmentKey key{};
  const Shader* shader = nullptr;
};

VertexStage gVertices[64];
FragmentStage gFragments[64];
GlStateCache gGl;
bool gBottomVisible = false;

// Keep the hidden bottom screen's last complete image for layout changes.
bool KeepHiddenBottom(const Target& t) {
  return !gBottomVisible && t.is_bottom && t.has_rendered;
}
uint32_t gCodeGeneration = ~0u;
uint64_t gCodeHash = 0;
ProgramSlot gProgramHashes[128];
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

void RecordProgramInfo(const ProgramDesc& p) {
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
  uint8_t* color = PhysicalPointer(regs[kRegColorBufferLoc] << 3,
                                   width * height * BytesPerPixel(color_format));
  uint8_t* depth = regs[kRegDepthBufferLoc]
                       ? PhysicalPointer(regs[kRegDepthBufferLoc] << 3, width * height * 2)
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
  // The game renders the top screen with 2x horizontal AA; draw it at 1x.
  t.scale_x = (width == 480 && height == 400) ? 2 : 1;
  t.fb_width = width / t.scale_x;
  t.fb_height = height;
  t.is_bottom = (width == 240 && height == 320);
  t.color_format = color_format;
  t.depth_format = depth_format;
  glGenTextures(1, &t.texture);
  glBindTexture(GL_TEXTURE_2D, t.texture);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, t.fb_width, t.fb_height, 0, GL_RGBA,
               GL_UNSIGNED_BYTE, nullptr);
  glGenFramebuffers(1, &t.fbo);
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
  RecordGlAlloc("render target allocate", t.fb_width, t.fb_height, color_format,
               t.fb_width * t.fb_height * 8);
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

const Shader* Compile(GLenum type, const std::string& source,
                      bool warming = false) {
  // Each linked program keeps its own uniforms, but stages can be shared.
  static ShaderCache vertices, fragments;
  auto& cache = type == GL_VERTEX_SHADER ? vertices : fragments;
  const auto it = cache.find(source);
  if (it != cache.end()) {
    return &*it;
  }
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
    if (warming) {
      glDeleteShader(shader);
      return nullptr;
    }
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
  return &*cache.emplace(source, shader).first;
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

struct DrawPlan {
  const uint8_t* indices;
  uint32_t count, first, end;
  bool shorts;
  const SkinBatch* batch = nullptr;
  uint32_t palette_version = 0;
  uint32_t rigid_rows = 0;
  bool skip_fog = false;
};

bool PrepareDraw(const PicaState& state, const ProgramSlot& slot,
                 SkinDecisions& skin, DrawPlan& plan, uint32_t fog);

void Reflect(Program& p) {
  // Prebinding fixes the numbering but does not make a dead input active.
  for (uint32_t reg = 0; reg < 16; ++reg) {
    if (p.location[reg] < 0) {
      continue;
    }
    const std::string name = "v" + std::to_string(reg);
    p.location[reg] = glGetAttribLocation(p.id, name.c_str());
    if (p.location[reg] >= gMaxAttribs) {
      Fatal("invalid attribute location", reg);
    }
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
      glUniform1i(p.tex[i], i);
    }
  }
  p.fog_sampler = glGetUniformLocation(p.id, "u_fog");
  if (p.fog_sampler >= 0) {
    glUniform1i(p.fog_sampler, kFogUnit);
  }
  p.lights = glGetUniformLocation(p.id, "u_lights");
  if (p.lights >= 0) {
    glUniform1i(p.lights, 4);
  }
  p.gas = glGetUniformLocation(p.id, "u_gas");
  p.fog_color = glGetUniformLocation(p.id, "u_fog_color");
}

bool Link(Program& p, bool warming) {
  const auto begin = warming ? 0 : PerfNowUs();
  p.id = glCreateProgram();
  glAttachShader(p.id, p.vertex->second);
  glAttachShader(p.id, p.fragment->second);
  int next = 0;
  for (uint32_t reg = 0; reg < 16; ++reg) {
    p.location[reg] = -1;
    if (p.input_mask & (1u << reg)) {
      if (next >= gMaxAttribs) {
        Fatal("vertex shader needs more attributes than GL offers",
              p.input_mask);
      }
      p.location[reg] = next;
      const std::string name = "v" + std::to_string(reg);
      glBindAttribLocation(p.id, next++, name.c_str());
    }
  }
  auto measure = [&](stall::Kind kind, uint32_t& elapsed, auto call) {
    const bool detailed = !warming && PerfDetailed();
    const auto t0 = detailed ? PerfNowUs() : 0;
    stall::Measure(kind, p.number, stall::gEnabled ? ThreadCpuUs() : -1, call);
    if (detailed) {
      elapsed += PerfNowUs() - t0;
    }
  };
  auto& acc = PerfAccum();
  measure(stall::Kind::Link, acc.link_us, [&] { glLinkProgram(p.id); });
  GLint ok = 0;
  measure(stall::Kind::LinkStatus, acc.link_status_us,
          [&] { glGetProgramiv(p.id, GL_LINK_STATUS, &ok); });
  if (!ok) {
    char log[512] = {};
    glGetProgramInfoLog(p.id, sizeof(log), nullptr, log);
    RDebug::Printf("OOT3D gpu program link failed: %s", log);
    if (warming) {
      glDeleteProgram(p.id);
      return false;
    }
    gLastInfoLog = log;
    gLastInfo.info_log = gLastInfoLog.c_str();
    if (gAbortHandler) {
      gAbortHandler("link program", 0);
    }
    Fatal("link generated program", 0);
  }
  measure(stall::Kind::Reflect, acc.reflect_us, [&] { Reflect(p); });
  if (!warming) {
    const auto duration = PerfNowUs() - begin;
    p.link_cost = static_cast<uint32_t>(std::min<uint64_t>(duration, 10000000));
    if (PerfDetailed()) {
      ++acc.links;
    }
  }
  return true;
}

// Compiled stage pointers are interned by exact source text. A warm link has
// no PICA mapping until first use. Once assigned, only identical row mappings
// may share the same version checks and packed data.
Program* FindLink(const Shader* vs, const Shader* fs, uint32_t mask,
                  const VertexConstants& constants) {
  for (auto& p : gLinked) {
    if (p.vertex == vs && p.fragment == fs && p.input_mask == mask &&
        p.constants.split_skin == constants.split_skin &&
        (p.pending || p.constants == constants)) {
      return &p;
    }
  }
  return nullptr;
}

void SetConstantLayout(Program& p, ProgramDesc& desc) {
  // A prewarmed program already knows the driver's active array bounds.
  desc.c_count = std::min(p.c_count, desc.c_count);
  desc.cb_count = std::min(p.cb_count, desc.cb_count);
  desc.cn_count = std::min(p.cn_count, desc.cn_count);
  static_cast<ProgramDesc&>(p) = desc;
  p.cs_uses_bones = !p.constants.split_skin && p.vs_dyn_reads > 0;
  for (int i = 0; !p.cs_uses_bones && i < p.c_count; ++i) {
    const uint32_t src = p.constants.source[i];
    if (src >= kSkinBoneBase && src < kSkinBoneBase + kSkinBoneRows) {
      p.cs_uses_bones = true;
    }
  }
}

Program* GetProgram(const PicaState& state, DrawPlan& plan) {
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
  FragmentKey fs = MakeFragmentKey(regs);
  const auto seed = expanded ? 0x4753454d4954ULL : gCodeHash;
  auto& slot = gProgramHashes[gProgramOrdinal++ & 127];
  if (!slot.Matches(seed, vs, fs)) {
    slot.vertex_hash = Fnv(&vs.entry, ProgramHashSlot::kVsSize, seed);
    slot.Store(seed, vs, fs, Fnv(&fs, sizeof(fs), slot.vertex_hash));
    slot.selector = !expanded && HasVertexSelector(vs);
    slot.analysis = nullptr;
    slot.program = nullptr;
  }
  const VertexPath path =
      slot.selector
          ? SelectVertexPath(state.uniforms[89][3], state.uniforms[93][0],
                             state.uniforms[93][1])
          : VertexPath::Dynamic;
  if (!slot.analysis || slot.analysis->path != path) {
    const uint64_t id = Fnv(&path, sizeof(path), slot.vertex_hash);
    auto [it, created] = gVertexAnalyses.try_emplace(id);
    if (created) {
      auto& analysis = it->second;
      analysis.path = path;
      if (slot.selector) {
        analysis.decisions = SkinDecisionMask(vs, path);
      }
      if (!expanded) {
        analysis.position = ExtractPositionSlice(vs, path);
      }
    }
    slot.analysis = &it->second;
    slot.decision_mask = SkinDecisions::MaskForTexCoords(
        slot.analysis->decisions, FragmentTexCoordMask(fs));
    slot.program = nullptr;
  }
  SkinDecisions skin;
  if (slot.analysis->decisions) {
    skin = SkinDecisions::From(state.uniforms, slot.decision_mask);
    skin.Specialize(state.uniforms, FragmentTexCoordMask(fs) | kVaryColor);
  }
  if (plan.count && !expanded &&
      !PrepareDraw(state, slot, skin, plan, fs.fog)) {
    return nullptr;
  }
  if (slot.program && slot.skin_bits == skin.bits &&
      slot.skip_fog == plan.skip_fog) {
    return slot.program;
  }
  slot.skin_bits = skin.bits;
  slot.skip_fog = plan.skip_fog;
  uint64_t key = slot.hash;
  if (plan.skip_fog) {
    fs.fog = 0;
    key = Fnv(&fs, sizeof(fs), slot.vertex_hash);
  }
  if (slot.selector) {
    key = Fnv(&path, sizeof(path), key);
  }
  if (slot.analysis->decisions) {
    key = Fnv(&skin.bits, sizeof(skin.bits), key);
  }
  auto found = gPrograms.find(key);
  if (found != gPrograms.end()) {
    slot.program = found->second;
    return slot.program;
  }
  const bool detailed = PerfDetailed();
  const uint64_t compile_t0 = detailed ? PerfNowUs() : 0;
  if (detailed) {
    ++PerfAccum().compiles;
  }
  gPerfGauges.total_programs = gPrograms.size() + 1;
  ProgramDesc desc;
  auto& constants = desc.constants;
  const uint32_t varyings = FragmentVaryings(fs);
  const uint32_t variant = static_cast<uint32_t>(slot.vertex_hash) ^ skin.bits ^
                           (skin.bits >> 8) ^ varyings ^
                           static_cast<uint32_t>(path);
  auto& vertex = gVertices[variant & 63];
  auto& fragment = gFragments[HashFragmentKey(fs) & 63];
  const bool reuse_vs = vertex.program && vertex.analysis == slot.analysis &&
                        vertex.skin_bits == skin.bits &&
                        vertex.varyings == varyings;
  const bool reuse_fs = fragment.shader && fragment.key == fs;
  if (reuse_vs) {
    constants = vertex.program->constants;
    desc.vs_dyn_reads = vertex.program->vs_dyn_reads;
    gLastCompiledVs = vertex.shader->first;
  } else {
    gLastCompiledVs =
        TranslateVertexShader(vs, &constants, path, skin, varyings);
    desc.vs_dyn_reads =
        static_cast<uint32_t>(CountAnyDynReads(gLastCompiledVs));
  }
  if (reuse_fs) {
    gLastCompiledFs = fragment.shader->first;
  } else {
    gLastCompiledFs = GenerateFragmentShader(fs);
  }
  const auto& vs_source = gLastCompiledVs;
  const auto& fs_source = gLastCompiledFs;
  gLastCompiledKey = key;
  gLastInfoLog.clear();
  desc.number = static_cast<uint32_t>(gPrograms.size());
  desc.key = key;
  desc.vs_bytes = static_cast<uint32_t>(vs_source.size());
  desc.fs_bytes = static_cast<uint32_t>(fs_source.size());
  desc.skin_bits = skin.bits;
  desc.vs_path = static_cast<uint32_t>(path);
  desc.input_mask = vs.input_mask;
  desc.output_mask = vs.output_mask;
  desc.c_count = constants.count;
  desc.cb_count = desc.cn_count =
      constants.split_skin ? constants.bone_rows : 0;
  RecordProgramInfo(desc);
  DumpShader(key, "vert", vs_source);
  DumpShader(key, "frag", fs_source);
  if (!reuse_vs) {
    vertex.shader = Compile(GL_VERTEX_SHADER, vs_source);
  }
  if (!reuse_fs) {
    fragment.key = fs;
    fragment.shader = Compile(GL_FRAGMENT_SHADER, fs_source);
  }
  auto* link =
      FindLink(vertex.shader, fragment.shader, vs.input_mask, constants);
  const bool cold = !link;
  if (cold) {
    link = &gLinked.emplace_back();
    link->vertex = vertex.shader;
    link->fragment = fragment.shader;
  } else if (link->pending) {
    ++gPerfGauges.warm_used;
  }
  if (cold || link->pending) {
    SetConstantLayout(*link, desc);
    link->pending = false;
    if (cold) {
      Link(*link, false);
    }
  }
  RDebug::Printf("OOT3D gpu program %u: key %08x%08x link %u",
                 static_cast<uint32_t>(gPrograms.size()),
                 static_cast<uint32_t>(key >> 32), static_cast<uint32_t>(key),
                 link->number);
  if (detailed) {
    PerfAccum().compile_us += PerfNowUs() - compile_t0;
  }
  gPrograms.emplace(key, link);
  slot.program = link;
  vertex.program = link;
  vertex.analysis = slot.analysis;
  vertex.skin_bits = skin.bits;
  vertex.varyings = varyings;
  return link;
}

void Rgba(uint32_t v, GLfloat* out) {
  for (int i = 0; i < 4; ++i) {
    out[i] = Bits(v, 8 * i, 8) / 255.0f;
  }
}

// Location of name[*row]; falls back to row zero when the lookup fails.
GLint RowLocation(GLuint program, GLint base, const char* name, GLint* row,
                  GLint& encoded) {
  if (*row == 0) return base;
  if (!encoded) {
    const std::string text = std::string(name) + "[" + std::to_string(*row) + "]";
    encoded = glGetUniformLocation(program, text.c_str()) + 2;
  }
  if (encoded > 1) return encoded - 2;
  *row = 0;
  return base;
}

void SetUniforms(Program& p, const PicaState& state, const DrawPlan& plan) {
  const uint32_t* regs = state.regs;
  const uint32_t c_gen = p.cs_uses_bones ? state.uniform_generation
                                         : state.static_uniform_generation;
  if (p.c >= 0) {
    const auto span =
        p.upload.Prepare(state, p.constants, c_gen, p.c_count, plan.rigid_rows);
    if (span.end) {
      GLint first = span.first;
      const GLint location =
          RowLocation(p.id, p.c, p.constants.split_skin ? "cs" : "c", &first,
                      p.row_locations[first]);
      const GLint rows = span.end - first;
      const auto upload = [&] {
        glUniform4fv(location, rows, &p.upload.packed[first][0]);
      };
      if (rows >= 64 && PerfDetailed()) {
        const uint16_t detail = (std::min(p.number, 511u) << 7) | rows;
        stall::Measure(stall::Kind::LargeConstants, detail,
                       stall::gEnabled ? ThreadCpuUs() : -1, upload);
        PerfAccum().rows_93 += rows == 93;
      } else {
        upload();
      }
    }
  }
  if (p.constants.preblend) {
    if (!plan.batch || !plan.batch->blend) {
      Fatal("missing skin palette", p.number);
    }
    if (!p.bone_valid || p.bone_generation != state.bone_generation ||
        p.palette_version != plan.palette_version ||
        p.weight_version != state.uniform_versions[94]) {
      p.bone_valid = true;
      p.bone_generation = state.bone_generation;
      p.palette_version = plan.palette_version;
      p.weight_version = state.uniform_versions[94];
      GLfloat positions[kSkinBoneRows][4], normals[kSkinBoneRows][3];
      plan.batch->Compose(state.uniforms, positions, normals);
      const GLint rows = 3 * plan.batch->count;
      if (p.cb >= 0) {
        glUniform4fv(p.cb, std::min(rows, p.cb_count), positions[0]);
      }
      if (p.cn >= 0) {
        glUniform3fv(p.cn, std::min(rows, p.cn_count), normals[0]);
      }
    }
  } else if (p.constants.split_skin &&
             (!p.bone_valid || p.bone_generation != state.bone_generation)) {
    const bool first_bones = !p.bone_valid;
    p.bone_valid = true;
    p.bone_generation = state.bone_generation;
    // Upload only the span of bone rows that changed since this program's last
    // upload; models rewrite a few bones at a time.
    const uint32_t base = p.constants.bone_base;
    GLint lo = kSkinBoneRows, hi = 0;
    for (GLint i = 0; i < static_cast<GLint>(kSkinBoneRows); ++i) {
      const uint32_t v = state.uniform_versions[base + i];
      if (!first_bones && p.bone_versions[i] == v) {
        continue;
      }
      p.bone_versions[i] = v;
      if (lo > i) {
        lo = i;
      }
      hi = i + 1;
    }
    if (p.cb >= 0 && std::min(hi, p.cb_count) > lo) {
      GLint start = lo;
      const GLint end = std::min(hi, p.cb_count);
      const GLint loc = RowLocation(p.id, p.cb, "cb", &start, p.cb_rows[lo]);
      glUniform4fv(loc, end - start, &state.uniforms[base + start][0]);
    }
    if (p.cn >= 0 && std::min(hi, p.cn_count) > lo) {
      GLint start = lo;
      const GLint end = std::min(hi, p.cn_count);
      const GLint loc = RowLocation(p.id, p.cn, "cn", &start, p.cn_rows[lo]);
      GLfloat norms[kSkinBoneRows][3];
      for (GLint i = start; i < end; ++i) {
        const auto* row = state.uniforms[base + i];
        norms[i][0] = row[0];
        norms[i][1] = row[1];
        norms[i][2] = row[2];
      }
      glUniform3fv(loc, end - start, &norms[start][0]);
    }
  }
  const bool first = !p.misc_valid;
  if (p.depth >= 0) {
    const uint32_t dt = regs[kRegDepthTransform] & 1;
    const uint32_t ds = regs[kRegDepthScale];
    const uint32_t doff = regs[kRegDepthOffset];
    if (first || p.cached_depth_regs[0] != dt ||
        (dt &&
         (p.cached_depth_regs[1] != ds || p.cached_depth_regs[2] != doff))) {
      p.cached_depth_regs[0] = dt;
      p.cached_depth_regs[1] = ds;
      p.cached_depth_regs[2] = doff;
      if (dt) {
        glUniform2f(p.depth, Float24(ds), Float24(doff));
      } else {
        glUniform2f(p.depth, -1, 0);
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
      glUniform4fv(p.constant, p.constant_count, &constants[0][0]);
    }
  }
  if (p.buffer_color >= 0) {
    const uint32_t buf = regs[kRegTexEnvBufferColor];
    if (first || p.cached_buffer_color != buf) {
      p.cached_buffer_color = buf;
      GLfloat buffer[4];
      Rgba(buf, buffer);
      glUniform4fv(p.buffer_color, 1, buffer);
    }
  }
  if (p.alpha_ref >= 0) {
    const uint32_t aref = Bits(regs[kRegAlphaTest], 8, 8);
    if (first || p.cached_alpha_ref_val != aref) {
      p.cached_alpha_ref_val = aref;
      glUniform1f(p.alpha_ref, static_cast<GLfloat>(aref));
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
      glUniform4fv(p.border, p.border_count, &border[0][0]);
    }
  }
  if (p.fog_color >= 0) {
    const uint32_t fcol = regs[kRegFogColor] & 0xFFFFFFu;
    if (first || p.cached_fog_color != fcol) {
      p.cached_fog_color = fcol;
      GLfloat fog[4];
      Rgba(fcol, fog);
      glUniform3fv(p.fog_color, 1, fog);
    }
  }
  if (p.gas >= 0) {
    const uint32_t gmax = regs[kRegGasMax];
    const uint32_t gatt = regs[kRegGasAttenuation];
    if (first || p.cached_gas_regs[0] != gmax || p.cached_gas_regs[1] != gatt) {
      p.cached_gas_regs[0] = gmax;
      p.cached_gas_regs[1] = gatt;
      const float peak = Half(gmax);
      glUniform2f(p.gas, (peak > 0 ? 1.f / peak : 1.f), Half(gatt));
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
    gGl.ActiveTexture(4);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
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
      gGl.ActiveTexture(4);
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
      gGl.ActiveTexture(4);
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
    gGl.ActiveTexture(kFogUnit);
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
    gGl.ActiveTexture(kFogUnit);
    if (alloc_fmt == GL_RGBA) {
      glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 256, 1, GL_RGBA,
                      GL_UNSIGNED_BYTE, table);
    } else {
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
  gFogTable.Update(state);
  const auto* factors = gFogTable.factors;
  gGl.ActiveTexture(kFogUnit);
  if (alloc_fmt == GL_LUMINANCE) {
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, kFogTexels, 1, GL_LUMINANCE,
                    GL_UNSIGNED_BYTE, factors);
  } else {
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
      glDisable(GL_CULL_FACE);
    } else {
      if (!gGl.cull_valid || gGl.cull_mode == 0) {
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
      glEnable(GL_DEPTH_TEST);
    } else {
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
      glEnable(GL_STENCIL_TEST);
    } else {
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
      glEnable(GL_BLEND);
    } else {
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

uint32_t gVertexFrame = 1;
uint32_t gVertexBytes = 0;
std::unordered_map<uint64_t, VertexBuffer> gVertexBuffers;

struct ElementBuffer : IndexSnapshot {
  GLuint id = 0;
  Validation validation;
  bool eligible = false;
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

uint64_t IndexKey(uintptr_t addr, uint32_t count, bool shorts) {
  return (uint64_t{addr} << 32) | (count << 1) | shorts;
}

uint32_t IndexLimit(const uint8_t* data, uint32_t count, bool shorts,
                    ElementBuffer** stable, ElementBuffer** tracked) {
  const uint32_t size = count * (shorts ? 2u : 1u);
  const auto addr = reinterpret_cast<uintptr_t>(data);
  const auto it = CacheIndexRange(addr, count, shorts)
                      ? gIndices.find(IndexKey(addr, count, shorts))
                      : gIndices.end();
  if (it == gIndices.end() || !it->second.eligible) {
    return MaxIndex(data, count, shorts);
  }
  auto& entry = it->second;
  *tracked = &entry;
  const bool next_frame = entry.snapshot.frame != gVertexFrame;
  const uint32_t version = gDirtyPages.Version(addr, size);
  auto& check = entry.validation;
  bool same;
  if (check.Clean(version, gVertexFrame, gDrawFrame)) {
    entry.snapshot.frame = gVertexFrame;
    same = true;
  } else {
    same = entry.Update(data, count, shorts, gVertexFrame);
    check.Record(version, gVertexFrame, same, size);
  }
  if (same) {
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

GLuint BindStaticStream(const uint8_t* data, uint32_t bytes) {
  const auto address = reinterpret_cast<uintptr_t>(data);
  const uint64_t key = (uint64_t{address} << 32) | bytes;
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
  const auto version = gDirtyPages.Version(address, bytes);
  VertexSnapshot::Use use;
  // Packed (unaligned) streams are always compared.
  if (!(address & 3) &&
      entry.validation.Clean(version, gVertexFrame, gDrawFrame) && entry.id) {
    entry.snapshot.frame = gVertexFrame;
    use = VertexSnapshot::Use::Reuse;
  } else {
    use = entry.snapshot.Observe(data, bytes, gVertexFrame, entry.id != 0);
    // A change no flush announced: mark it so position bounds, which skip
    // the periodic re-read for visible draws, see it too.
    uint32_t seen = version;
    if (entry.snapshot.changed && version == entry.validation.version) {
      gDirtyPages.Mark(address, bytes);
      seen = gDirtyPages.Version(address, bytes);
    }
    entry.validation.Record(seen, gVertexFrame,
                            use != VertexSnapshot::Use::Client, bytes);
  }
  if (use == VertexSnapshot::Use::Client) {
    DropBuffer(entry);
    return 0;
  }
  if (use == VertexSnapshot::Use::Upload) {
    glGenBuffers(1, &entry.id);
    if (!entry.id) Fatal("generate vertex buffer", bytes);
    gGl.BindArray(entry.id);
    glBufferData(GL_ARRAY_BUFFER, bytes, entry.snapshot.bytes.data(), GL_STATIC_DRAW);
    if (PerfDetailed()) PerfAccum().vbo_upload_bytes += bytes;
  } else {
    gGl.BindArray(entry.id);
  }
  return entry.id;
}

// Position bounds per attribute range, revalidated like the vertex buffers.
struct Bounds {
  Validation validation;
  uint32_t layout = 0;
  float lo[3]{}, hi[3]{};
};
// Open addressing without division: ARMv6 has no divide instruction.
constexpr uint32_t kBoundsBits = 11, kBoundsProbe = 4;
struct BoundsSlot {
  uint64_t key = 0;
  Bounds bounds;
};
BoundsSlot gBounds[1u << kBoundsBits];

Bounds& FindBounds(uint64_t key) {
  const uint32_t mixed = static_cast<uint32_t>(key) ^ static_cast<uint32_t>(key >> 32) * 0x9E3779B1u;
  const uint32_t home = (mixed * 0x85EBCA6Bu) >> (32 - kBoundsBits);
  constexpr uint32_t kMask = (1u << kBoundsBits) - 1;
  for (uint32_t i = 0; i < kBoundsProbe; ++i) {
    BoundsSlot& slot = gBounds[(home + i) & kMask];
    if (slot.key == key) return slot.bounds;
    if (!slot.key) {
      slot.key = key;
      return slot.bounds;
    }
  }
  // Evict the probed slot drawn longest ago.
  BoundsSlot* victim = &gBounds[home];
  for (uint32_t i = 1; i < kBoundsProbe; ++i) {
    BoundsSlot& slot = gBounds[(home + i) & kMask];
    if (static_cast<int32_t>(slot.bounds.validation.last - victim->bounds.validation.last) < 0) {
      victim = &slot;
    }
  }
  victim->key = key;
  victim->bounds = {};
  return victim->bounds;
}

int gCullPx = 0;

// Returns false when the attribute has no array or carries its own w.
// A box reused without re-reading guest memory is current unless a write was
// never flushed; *verified says whether that was ruled out as well, which a
// skipped draw needs (a visible one is checked by the vertex cache).
__attribute__((noinline)) bool AttributeBounds(const Attribute& a, uint32_t vertices,
                                               bool reread, float lo[3], float hi[3],
                                               bool* verified) {
  if (!a.data || !a.stride || a.size > 3 || !vertices || vertices > 0xFFFF) return false;
  const auto addr = reinterpret_cast<uintptr_t>(a.data);
  const uint32_t bytes = (vertices - 1) * a.stride + a.size * AttribBytes(a.type);
  const uint32_t layout = a.type | a.size << 2 | a.stride << 4;
  Bounds& b = FindBounds(uint64_t{addr} << 32 | vertices);
  const uint32_t version = gDirtyPages.Version(addr, bytes);
  const bool consecutive = b.validation.Touch(gDrawFrame);
  if (b.layout != layout) {
    b = {};
    b.layout = layout;
  } else if (!reread && b.validation.Unchanged(version)) {
    for (int i = 0; i < 3; ++i) lo[i] = b.lo[i], hi[i] = b.hi[i];
    *verified = consecutive && !b.validation.Due(gVertexFrame);
    return true;
  }
  float mn[3] = {0, 0, 0}, mx[3] = {0, 0, 0};
  const uint32_t stride = a.stride, size = a.size;
  if (a.type == 3 && !((addr | stride) & 3)) {
    ScanBounds(a.data, stride, vertices, size, [](const uint8_t* q, uint32_t i) {
      uint32_t w;
      __builtin_memcpy(&w, __builtin_assume_aligned(q + 4 * i, 4), 4);
      return std::bit_cast<float>(w);
    }, mn, mx);
  } else if (a.type == 3) {
    ScanBounds(a.data, stride, vertices, size, [](const uint8_t* q, uint32_t i) {
      q += 4 * i;
      return std::bit_cast<float>(uint32_t{q[0]} | uint32_t{q[1]} << 8 |
                                  uint32_t{q[2]} << 16 | uint32_t{q[3]} << 24);
    }, mn, mx);
  } else if (a.type == 2) {
    ScanBounds(a.data, stride, vertices, size, [](const uint8_t* q, uint32_t i) {
      q += 2 * i;
      return static_cast<int16_t>(q[0] | q[1] << 8);
    }, mn, mx);
  } else if (a.type == 1) {
    ScanBounds(
        a.data, stride, vertices, size,
        [](const uint8_t* q, uint32_t i) { return q[i]; }, mn, mx);
  } else {
    ScanBounds(
        a.data, stride, vertices, size,
        [](const uint8_t* q, uint32_t i) { return static_cast<int8_t>(q[i]); },
        mn, mx);
  }
  bool same = true;
  for (int i = 0; i < 3; ++i) {
    same = same && std::bit_cast<uint32_t>(mn[i]) == std::bit_cast<uint32_t>(b.lo[i]) &&
           std::bit_cast<uint32_t>(mx[i]) == std::bit_cast<uint32_t>(b.hi[i]);
    b.lo[i] = lo[i] = mn[i];
    b.hi[i] = hi[i] = mx[i];
  }
  b.validation.Record(version, gVertexFrame, same, bytes);
  *verified = true;
  return true;
}


// The array feeding input register `reg`, as SetAttributes would find it;
// false for a fixed attribute or none.
__attribute__((noinline)) bool InputArray(const PicaState& state, uint32_t reg,
                                          uint32_t vertex_end, Attribute* out) {
  const uint32_t* regs = state.regs;
  const uint32_t count = Bits(regs[kRegAttribFormatHigh], 28, 4) + 1;
  const uint32_t defaults = Bits(regs[kRegAttribFormatHigh], 16, 12);
  const uint64_t map =
      static_cast<uint64_t>(regs[kRegVsAttribMapHigh]) << 32 | regs[kRegVsAttribMapLow];
  uint32_t attr = 0;
  while (attr < count && ((map >> (4 * attr)) & 15) != reg) ++attr;
  if (attr == count || (defaults & (1u << attr))) return false;
  const uint64_t formats =
      static_cast<uint64_t>(regs[kRegAttribFormatHigh] & 0xFFFF) << 32 |
      regs[kRegAttribFormatLow];
  const uint32_t base = (regs[kRegAttribBufferBase] & 0x1FFFFFFE) << 3;
  for (uint32_t j = 0; j < 12; ++j) {
    const uint32_t* loader = regs + kRegAttribLoader0 + 3 * j;
    const uint32_t components = Bits(loader[2], 28, 4);
    uint32_t offset = 0;
    for (uint32_t k = 0; k < components; ++k) {
      const uint32_t a = k < 8 ? Bits(loader[1], 4 * k, 4) : Bits(loader[2], 4 * (k - 8), 4);
      if (a >= 12) {
        offset = (offset + 3) & ~3u;
        offset += 4 * (a - 11);
        continue;
      }
      const uint32_t format = static_cast<uint32_t>(formats >> (4 * a)) & 3;
      const uint32_t size = (static_cast<uint32_t>(formats >> (4 * a + 2)) & 3) + 1;
      const uint32_t bytes = AttribBytes(format);
      offset = (offset + bytes - 1) & ~(bytes - 1);
      if (a == attr) {
        const uint32_t stride = Bits(loader[2], 16, 8);
        const uint32_t start = base + Bits(loader[0], 0, 28) + offset;
        *out = {PhysicalPointer(start, (vertex_end - 1) * stride + size * bytes), stride, format,
                size};
        return true;
      }
      offset += size * bytes;
    }
  }
  return false;
}

struct SkinEntry {
  const uint8_t* indices = nullptr;
  const uint8_t* ids = nullptr;
  const uint8_t* weights = nullptr;
  uint32_t refs = 0, end = 0, version = 0;
  bool shorts = false, valid = false;
  Validation validation;
  VertexSnapshot index_data, id_data, weight_data;
  SkinBatch batch;
};

// The signature includes the code, swizzles, entry, control uniforms, input
// mapping mask and output map. Only this AQEW selector path uses the position
// equation assumed by the palette bound. Hash the fields, never host padding.
constexpr uint64_t kSmoothVertex = 0x15b6a474f7caaf67ull;
constexpr uint64_t kRigidVertex = 0x6cffe839b126bf9full;

void PrepareSkin(const PicaState& state, DrawPlan& plan, SkinDecisions& skin) {
  if (!plan.indices || plan.end > 2048 || plan.count > 8192 ||
      plan.count < 48 || state.uniforms[93][3] != 3.f ||
      !(state.uniforms[94][3] > 0.f && state.uniforms[94][3] <= 1.f)) {
    return;
  }
  const uint32_t n = 2 + (skin.bits & 3);
  Attribute b, w;
  if (n > 3 || !InputArray(state, 6, plan.end, &b) ||
      !InputArray(state, 7, plan.end, &w) || b.type != 1 || w.type != 1 ||
      b.size != n || w.size != n || b.stride != n || w.stride != n) {
    return;
  }

  static SkinEntry cache[64];
  static uint32_t serial = 0;
  const auto address = reinterpret_cast<uintptr_t>(plan.indices);
  const auto hash = (uint32_t(address) ^ plan.count) * 0x9e3779b1u;
  auto* pick = &cache[hash >> 26];
  for (unsigned i = 0; i < 4; ++i) {
    auto& candidate = cache[((hash >> 26) + i) & 63];
    if (!candidate.indices || candidate.indices == plan.indices) {
      pick = &candidate;
      break;
    }
    if (candidate.validation.last < pick->validation.last) {
      pick = &candidate;
    }
  }
  auto& entry = *pick;
  const uint32_t bytes = n * plan.end;
  const uint32_t length = plan.count * (plan.shorts ? 2 : 1);
  const bool match = entry.indices == plan.indices &&
                     entry.shorts == plan.shorts && entry.refs == plan.count &&
                     entry.end == plan.end && entry.batch.size == n &&
                     entry.ids == b.data && entry.weights == w.data;
  const uint32_t stamp = std::max(
      gDirtyPages.Version(address, length),
      std::max(
          gDirtyPages.Version(reinterpret_cast<uintptr_t>(b.data), bytes),
          gDirtyPages.Version(reinterpret_cast<uintptr_t>(w.data), bytes)));
  if (!match || !entry.validation.Clean(stamp, gVertexFrame, gDrawFrame)) {
    const bool same = match && entry.index_data.Matches(plan.indices, length) &&
                      entry.id_data.Matches(b.data, bytes) &&
                      entry.weight_data.Matches(w.data, bytes);
    if (!same) {
      entry.indices = plan.indices;
      entry.shorts = plan.shorts;
      entry.refs = plan.count;
      entry.end = plan.end;
      entry.ids = b.data;
      entry.weights = w.data;
      entry.index_data.bytes.assign(plan.indices, plan.indices + length);
      entry.id_data.bytes.assign(b.data, b.data + bytes);
      entry.weight_data.bytes.assign(w.data, w.data + bytes);
      entry.version = ++serial;
      entry.valid = entry.batch.Build(b.data, w.data, n, plan.end, plan.indices,
                                      plan.count, plan.shorts);
    }
    entry.validation.Touch(gDrawFrame);
    entry.validation.Record(stamp, gVertexFrame, same, length + 2 * bytes);
  }
  if (!entry.valid) {
    return;
  }
  plan.batch = &entry.batch;
  plan.palette_version = entry.version;
  if (entry.batch.blend) {
    skin.bits |= SkinDecisions::kPreblend;
  } else if (entry.batch.prefix < n) {
    skin.bits |= entry.batch.prefix << SkinDecisions::kPrefixShift;
  }
}

bool PrepareDraw(const PicaState& state, const ProgramSlot& slot,
                 SkinDecisions& skin, DrawPlan& plan, uint32_t fog) {
  if (slot.vertex_hash == kSmoothVertex &&
      slot.analysis->path == VertexPath::First) {
    PrepareSkin(state, plan, skin);
  } else if (slot.vertex_hash == kRigidVertex && slot.analysis->decisions &&
             slot.analysis->path == VertexPath::First &&
             state.uniforms[93][3] == 3.f && plan.end > plan.first &&
             plan.end - plan.first <= 256) {
    // The rigid AQEW path reads both position and normal from c20 + 3*v6.x.
    // Check a bounded packed byte stream with the ARM11 parallel max loop.
    Attribute ids;
    if (InputArray(state, 6, plan.end, &ids) && ids.data && ids.type == 1 &&
        ids.size == 1 && ids.stride == 1) {
      const auto last =
          MaxIndex(ids.data + plan.first, plan.end - plan.first, false);
      if (last < kSkinBoneRows / 3) {
        skin.bits |= SkinDecisions::kRigidPalette;
        plan.rigid_rows = 3 * (last + 1);
      }
    }
  }
  const auto& position = slot.analysis->position;
  FogPlane plane;
  if ((fog & 7) == 5 || (fog & 7) == 1) {
    gFogTable.Update(state);
    plane = gFogTable.Plane(state.regs);
    plan.skip_fog = plane.clear;
  }
  const bool check_fog = plane.z != 0 && !plane.clear;
  Coverage coverage = Coverage::Visible;
  const auto* c = state.uniforms;
  const bool skin_bound = plan.batch && check_fog &&
                          (skin.bits & SkinDecisions::kViewIdentity) &&
                          (skin.bits & SkinDecisions::kSparseProjection) &&
                          c[90][0] == 1 && c[93][0] == 0 && c[93][1] == 1;
  if (position.valid || skin_bound) {
    Attribute a;
    float lo[3], hi[3];
    bool verified = false;
    const auto reg = position.valid ? position.input : 0;
    if (InputArray(state, reg, plan.end, &a) && a.data &&
        (!skin_bound || (a.size == 3 && a.type == 3)) &&
        (a.data += a.stride * plan.first,
         AttributeBounds(a, plan.end - plan.first, false, lo, hi, &verified))) {
      if (position.valid) {
        coverage =
            ClassifyBox(position, c, lo, hi, static_cast<uint32_t>(gCullPx),
                        check_fog ? &plane : nullptr);
        // A stale bound can never justify discarding a draw.
        if ((coverage != Coverage::Visible || (check_fog && plane.clear)) &&
            !verified &&
            AttributeBounds(a, plan.end - plan.first, true, lo, hi,
                            &verified)) {
          coverage =
              ClassifyBox(position, c, lo, hi, static_cast<uint32_t>(gCullPx),
                          check_fog ? &plane : nullptr);
        }
        if (verified && plane.clear) {
          plan.skip_fog = true;
        }
      } else if (plan.batch->ClearFog(c, plane, lo, hi)) {
        plan.skip_fog = verified || (AttributeBounds(a, plan.end, true, lo, hi,
                                                     &verified) &&
                                     plan.batch->ClearFog(c, plane, lo, hi));
      }
    }
  }
  return coverage == Coverage::Visible;
}

// Binds every vertex attribute for vertices [0, vertex_end), or fills `inputs`
// for the geometry stage. True when every array comes from a vertex buffer.
bool SetAttributes(const PicaState& state, const Program& p,
                   uint32_t vertex_end, Attribute* inputs = nullptr,
                   const SkinBatch* blend = nullptr) {
  const uint32_t* regs = state.regs;
  const uint32_t base = (regs[kRegAttribBufferBase] & 0x1FFFFFFE) << 3;
  const uint64_t formats =
      static_cast<uint64_t>(regs[kRegAttribFormatHigh] & 0xFFFF) << 32 |
      regs[kRegAttribFormatLow];
  const uint32_t defaults = Bits(regs[kRegAttribFormatHigh], 16, 12);
  const uint32_t count = Bits(regs[kRegAttribFormatHigh], 28, 4) + 1;
  const uint64_t map =
      static_cast<uint64_t>(regs[kRegVsAttribMapHigh]) << 32 | regs[kRegVsAttribMapLow];
  bool buffered = true;
  bool bound[16] = {};
  for (uint32_t j = 0; j < 12; ++j) {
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
            const uint8_t* data = PhysicalPointer(
                start + offset, (vertex_end - 1) * stride + size * bytes);
            inputs[location] = {data, stride, format, size};
          } else if (reg == 6 && blend) {
            // The remap belongs to this exact set of indices and weights.
            buffered = false;
            gGl.BindArray(0);
            gGl.EnableAttrib(location);
            const void* ptr = blend->offsets.data();
            if (!gGl.bindings[location].ReuseArray(0, ptr, 1, 1, 1)) {
              glVertexAttribPointer(location, 1, GL_UNSIGNED_BYTE, GL_FALSE, 1, ptr);
            }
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
    // Byte triples may start anywhere; other streams must be word aligned.
    const bool packed = stride == 3 && extent == 3 && used == 1 &&
                        fields[0].format <= 1 && fields[0].size == 3;
    if (stride >= extent && (!(start & 3) || packed) &&
        length >= 1024 && length <= 128 * 1024) {
      buffer = BindStaticStream(stream, length);
    }
    if (!buffer) {
      buffered = false;
      gGl.BindArray(0);
    }
    for (unsigned i = 0; i < used; ++i) {
      const auto& field = fields[i];
      gGl.EnableAttrib(field.location);
      const void* ptr = buffer ? reinterpret_cast<const void*>(field.offset)
                               : stream + field.offset;
      if (!gGl.bindings[field.location].ReuseArray(
              buffer, ptr, field.format, field.size, stride)) {
        glVertexAttribPointer(field.location, field.size, AttribType(field.format),
                              GL_FALSE, stride, ptr);
      }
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
        glVertexAttrib4fv(location, state.fixed[attr]);
      }
      bound[location] = true;
    }
  }
  if (inputs) return false;
  for (int location = 0; location < gMaxAttribs; ++location) {
    if (!bound[location]) {
      gGl.DisableAttrib(location);
    }
  }
  gGl.attrib_mask_valid = true;
  return buffered;
}

}  // namespace

void SetBottomVisible(bool visible) { gBottomVisible = visible; }

void PrepareClientArrays() {
  gGl.BindElements(0);
  gGl.BindArray(0);
}

void InvalidateGlState() { gGl.Invalidate(); }

void RecordGlAlloc(const char* kind, uint32_t width, uint32_t height, uint32_t format,
                  uint32_t bytes) {
  ++gLastInfo.allocations;
  gLastInfo.alloc_kind = kind;
  gLastInfo.alloc_width = width;
  gLastInfo.alloc_height = height;
  gLastInfo.alloc_format = format;
  gLastInfo.alloc_bytes = bytes;
}

void BindCachedTexture(uint32_t unit, bool cube, GLuint texture) {
  gGl.BindTexture(unit, cube, texture);
}

void SelectTextureUnit(uint32_t unit) { gGl.ActiveTexture(unit); }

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

void EndFrame() {
  gGl.BindElements(0);
  if (gProgramOrdinal) ++gDrawFrame;
  gProgramOrdinal = 0;
  for (Target& t : gTargets) {
    if (t.drawn_this_frame) {
      t.has_rendered = true;
      t.drawn_this_frame = false;
    }
  }
  EndTextureFrame();
  gPerfGauges.vbo_bytes = gVertexBytes;
  gPerfGauges.ebo_bytes = gIndexBytes;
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

GlFailureInfo LastGlFailureInfo() {
  GlFailureInfo info = gLastInfo;
  info.vertex_bytes = gVertexBytes;
  info.vertex_buffers = static_cast<uint32_t>(gVertexBuffers.size());
  info.index_bytes = gIndexBytes;
  TextureCacheSize(&info.texture_count, &info.texture_bytes);
  return info;
}

bool HasExtension(const char* list, const char* name) {
  if (!list || !name) {
    return false;
  }
  const size_t len = std::strlen(name);
  for (const char* p = list; (p = std::strstr(p, name)) != nullptr; p += len) {
    const bool start_ok = p == list || p[-1] == ' ';
    const bool end_ok = p[len] == '\0' || p[len] == ' ';
    if (start_ok && end_ok) {
      return true;
    }
  }
  return false;
}

void InitRenderer() {
  gGl.Invalidate();
  const char* extensions =
      reinterpret_cast<const char*>(glGetString(GL_EXTENSIONS));
  gHasPackedDepthStencil =
      HasExtension(extensions, "GL_OES_packed_depth_stencil");
  bool has_etc1 =
      HasExtension(extensions, "GL_OES_compressed_ETC1_RGB8_texture");
  if (has_etc1) {
    GLint count = 0;
    glGetIntegerv(GL_NUM_COMPRESSED_TEXTURE_FORMATS, &count);
    has_etc1 = false;
    if (count > 0) {
      std::vector<GLint> formats(static_cast<size_t>(count));
      glGetIntegerv(GL_COMPRESSED_TEXTURE_FORMATS, formats.data());
      for (GLint fmt : formats) {
        if (fmt == GL_ETC1_RGB8_OES) {
          has_etc1 = true;
          break;
        }
      }
    }
  }
  SetEtc1Supported(has_etc1);
  RDebug::Printf("OOT3D gpu renderer: %s / packed depth-stencil %d / etc1 %d",
                 reinterpret_cast<const char*>(glGetString(GL_RENDERER)),
                 gHasPackedDepthStencil, has_etc1);
  glGetIntegerv(GL_MAX_VERTEX_ATTRIBS, &gMaxAttribs);
  if (gMaxAttribs < 8) {
    Fatal("fewer than 8 vertex attributes", gMaxAttribs);
  }
  if (gMaxAttribs > 16) {
    gMaxAttribs = 16;
  }
}

void PrewarmPrograms() {
  const auto start = PerfNowUs();
  std::string bytes;
  const int err = warmup::Read(bytes);
  if (err == KErrNotFound || err == KErrPathNotFound) {
    return;
  }
  std::vector<warmup::Entry> entries;
  if (err || !warmup::Decode(bytes, OOT3D_VERSION, entries)) {
    RDebug::Printf("OOT3D gpu skip program cache %d", err ? err : KErrCorrupt);
    return;
  }
  gGl.Invalidate();
  for (const auto& e : entries) {
    if (PerfNowUs() - start >= warmup::kBudgetUs) {
      break;
    }
    if (std::popcount(e.mask) > gMaxAttribs) {
      continue;
    }
    const auto* vs = Compile(GL_VERTEX_SHADER, std::string(e.vertex), true);
    if (!vs) {
      break;
    }
    const auto* fs = Compile(GL_FRAGMENT_SHADER, std::string(e.fragment), true);
    if (!fs || PerfNowUs() - start >= warmup::kBudgetUs) {
      break;
    }
    VertexConstants layout;
    layout.split_skin = e.split;
    if (FindLink(vs, fs, e.mask, layout)) {
      continue;
    }
    auto& p = gLinked.emplace_back();
    p.vertex = vs;
    p.fragment = fs;
    p.input_mask = e.mask;
    p.constants = layout;
    p.link_cost = e.cost_us;
    p.pending = true;
    if (!Link(p, true)) {
      gLinked.pop_back();
      break;
    }
    ++gPerfGauges.prewarmed;
  }
  gGl.Invalidate();
  gPerfGauges.prewarm_ms = (PerfNowUs() - start) / 1000;
  RDebug::Printf("OOT3D gpu prewarmed %u of %u programs in %u ms",
                 gPerfGauges.prewarmed, static_cast<unsigned>(entries.size()),
                 gPerfGauges.prewarm_ms);
}

void SaveProgramWarmup() {
  std::vector<warmup::Entry> entries;
  for (const auto& p : gLinked) {
    if (!p.drawn) {
      continue;
    }
    entries.push_back({p.vertex->first, p.fragment->first, p.input_mask,
                       p.link_cost, p.constants.split_skin});
  }
  std::sort(entries.begin(), entries.end(),
            [](const auto& a, const auto& b) { return a.cost_us > b.cost_us; });
  std::string bytes;
  const auto n = warmup::Encode(entries, OOT3D_VERSION, bytes);
  if (!n) {
    return;
  }
  const int err = warmup::Write(bytes);
  RDebug::Printf("OOT3D gpu save %u warmup programs %u bytes rc %d", n,
                 static_cast<unsigned>(bytes.size()), err);
}

void ConfigureCull(int pixels) {
  gCullPx = pixels > 0 ? pixels : 0;
  gPerfGauges.cull_px = static_cast<uint32_t>(gCullPx);
}

void Draw(const PicaState& state, bool indexed) {
  const uint32_t* regs = state.regs;
  Target& target = GetTarget(regs);
  if (KeepHiddenBottom(target)) {
    return;
  }
  target.drawn_this_frame = true;
  ++gTotalDraws;
  const bool perf = PerfDetailed();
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

  // Index range first: culling needs the vertex count before any GL state.
  const uint8_t* indices = nullptr;
  bool shorts = false;
  ElementBuffer* stable = nullptr;
  ElementBuffer* tracked = nullptr;
  uint32_t max = 0;
  if (indexed && count) {
    const uint32_t base = (regs[kRegAttribBufferBase] & 0x1FFFFFFE) << 3;
    const uint32_t index_reg = regs[kRegIndexBuffer];
    shorts = index_reg >> 31;
    indices = PhysicalPointer(base + Bits(index_reg, 0, 28), count * (shorts ? 2 : 1));
    max = expanded ? MaxIndex(indices, count, shorts)
                   : IndexLimit(indices, count, shorts, &stable, &tracked);
  }

  const uint64_t t_prog0 = detailed ? PerfNowUs() : 0;
  const uint32_t first = indexed ? 0 : regs[kRegVertexOffset];
  DrawPlan plan{indices, count, first, indexed ? max + 1 : first + count,
                shorts};
  Program* program = GetProgram(state, plan);
  if (!program) {
    return;
  }
  Program& p = *program;
  RecordProgramInfo(p);
  gGl.UseProgram(p.id);
  const uint64_t t_uni0 = detailed ? PerfNowUs() : 0;
  SetUniforms(p, state, plan);
  const uint64_t t_tex0 = detailed ? PerfNowUs() : 0;
  for (uint32_t unit = 0; unit < 3; ++unit) {
    if (p.tex[unit] >= 0 && (regs[kRegTexUnitConfig] & (1u << unit))) {
      BindTexture(unit, regs);
    }
  }
  if (p.lights >= 0) {
    BindLights(state);
  }
  const bool has_fog = p.fog_sampler >= 0 && (regs[kRegTexEnvUpdateBuffer] & 7);
  if (has_fog) {
    BindFog(state);
  }
  const uint64_t t_state0 = detailed ? PerfNowUs() : 0;
  SetFixedFunction(regs, target);
  const uint64_t t_attr0 = detailed ? PerfNowUs() : 0;
  if (detailed) {
    auto& acc = PerfAccum();
    acc.prog_us += t_uni0 - t_prog0;
    acc.uniform_us += t_tex0 - t_uni0;
    acc.tex_us += t_state0 - t_tex0;
    acc.state_us += t_attr0 - t_state0;
  }
  if (!count) {
    return;
  }
  if (perf) {
    auto& acc = PerfAccum();
    ++acc.draws;
    acc.verts += count;
  }
  auto submit = [&](auto call) {
    const bool time_draw = detailed || (perf && !p.drawn);
    const uint64_t start = time_draw ? PerfNowUs() : 0;
    call();
    const uint64_t end = time_draw ? PerfNowUs() : 0;
    if (detailed) {
      auto& acc = PerfAccum();
      acc.attr_us += start - t_attr0;
      acc.draw_us += end - start;
    }
    if (!p.drawn) {
      if (perf) {
        PerfAccum().first_draw_us += end - start;
      }
      p.drawn = true;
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
    if (triangles.empty()) return;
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
      glVertexAttribPointer(location, 4, GL_FLOAT, GL_FALSE, sizeof(Emitted),
                            triangles[0].output[i].v);
    }
    submit([&] { glDrawArrays(GL_TRIANGLES, 0, triangles.size()); });
  };
  if (indexed) {
    gLastInfo.max_index = max;
    if (expanded) {
      return geometry(max + 1, indices, shorts, 0);
    }
    const bool buffered =
        SetAttributes(state, p, max + 1, nullptr,
                      p.constants.preblend ? plan.batch : nullptr);
    const auto addr = reinterpret_cast<uintptr_t>(indices);
    if (tracked) {
      if (buffered) {
        tracked->buffered_frame = gVertexFrame;
      } else if (gVertexFrame - tracked->buffered_frame > 1) {
        tracked->eligible = false;
        DropElements(*tracked);
      }
    } else if (buffered && CacheIndexRange(addr, count, shorts)) {
      const uint32_t size = count * (shorts ? 2u : 1u);
      const uint64_t key = IndexKey(addr, count, shorts);
      auto it = gIndices.find(key);
      if (it == gIndices.end() && gIndexBytes + size <= kIndexBudget &&
          gIndices.size() < kIndexMaxEntries) {
        it = gIndices.try_emplace(key).first;
        gIndexBytes += size;
      }
      if (it != gIndices.end()) {
        auto& entry = it->second;
        entry.eligible = true;
        entry.buffered_frame = gVertexFrame;
        entry.shorts = shorts;
        entry.maximum = max;
        entry.snapshot.frame = gVertexFrame;
        if (!entry.snapshot.Matches(indices, size)) {
          entry.snapshot.bytes.assign(indices, indices + size);
          DropElements(entry);
        }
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
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, bytes,
                     stable->snapshot.bytes.data(), GL_STATIC_DRAW);
        if (perf) PerfAccum().ebo_upload_bytes += bytes;
      }
    } else {
      gGl.BindElements(0);
    }
    submit([&] {
      glDrawElements(kModes[topology], count,
                     shorts ? GL_UNSIGNED_SHORT : GL_UNSIGNED_BYTE,
                     use_elements ? nullptr : indices);
    });
    if (use_elements) gGl.BindElements(0);
  } else {
    const uint32_t first = regs[kRegVertexOffset];
    gLastInfo.max_index = first + count;
    if (expanded) {
      return geometry(first + count, nullptr, false, first);
    }
    SetAttributes(state, p, first + count);
    submit([&] { glDrawArrays(kModes[topology], first, count); });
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
    if (KeepHiddenBottom(t)) {
      continue;
    }
    GLbitfield mask = 0;
    gGl.BindFramebuffer(t.fbo);
    if (!gGl.scissor_mode_valid || gGl.scissor_enabled) {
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
