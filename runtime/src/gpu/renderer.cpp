// PICA draw calls on GLES2: render targets as FBOs, generated programs,
// client-side vertex arrays read straight from guest memory, fixed-function
// state mapped to GL.

#include "gpu/renderer.h"

#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

#include <e32debug.h>

#include "gpu/geometry.h"
#include "gpu/gpu.h"
#include "gpu/lookup.h"
#include "gpu/shader_dump.h"
#include "gpu/tev_shader_gen.h"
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
  uint32_t color_format = 0;
  uint32_t depth_format = 0;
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
  GLuint id = 0;
  GLint c = -1, cb = -1, cn = -1, depth = -1, constant = -1, buffer_color = -1,
        alpha_ref = -1, border = -1;
  GLint c_count = 96, cb_count = 0, cn_count = 0, constant_count = 6,
        border_count = 3;
  GLint tex[3] = {-1, -1, -1};
  GLint fog_color = -1, lights = -1, gas = -1;
  int location[16];  // GL attribute location of each input register, -1 if unused
  uint32_t uniform_generation = ~0u;
};

std::vector<Target> gTargets;
std::vector<Alias> gAliases;
std::unordered_map<uint64_t, Program> gPrograms;
std::unordered_map<uint64_t, uint32_t> gDecisionMasks;
uint32_t gCodeGeneration = ~0u;
uint64_t gCodeHash = 0;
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
  t.color_format = color_format;
  t.depth_format = depth_format;
  glGenTextures(1, &t.texture);
  glBindTexture(GL_TEXTURE_2D, t.texture);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE,
               nullptr);
  glGenFramebuffers(1, &t.fbo);
  glBindFramebuffer(GL_FRAMEBUFFER, t.fbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t.texture, 0);
  glGenRenderbuffers(1, &t.depth_rb);
  glBindRenderbuffer(GL_RENDERBUFFER, t.depth_rb);
  if (gHasPackedDepthStencil) {
    glRenderbufferStorage(GL_RENDERBUFFER, 0x88F0 /* DEPTH24_STENCIL8_OES */, width, height);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER,
                              t.depth_rb);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT, GL_RENDERBUFFER,
                              t.depth_rb);
  } else {
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT16, width, height);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER,
                              t.depth_rb);
  }
  const GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
  if (status != GL_FRAMEBUFFER_COMPLETE) {
    Fatal("render target incomplete", status);
  }
  RDebug::Printf("OOT3D gpu target %ux%u color 0x%08x format %u depth 0x%08x format %u",
                 width, height, regs[kRegColorBufferLoc] << 3, color_format,
                 regs[kRegDepthBufferLoc] << 3, depth_format);
  gTargets.push_back(t);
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
  uint64_t key = Fnv(&vs.entry, sizeof(vs) - offsetof(VertexShaderKey, entry),
                     expanded ? 0x4753454d4954ULL : gCodeHash);
  const FragmentKey fs = MakeFragmentKey(regs);
  key = Fnv(&fs, sizeof(fs), key);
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
      uint32_t bits =
          SkinDecisions::From(state.uniforms).bits & (decision_mask | (1u << 17));
      // TCj only reads UV-source bits when its mode (c92.xyz) is 0.
      for (int j = 0; j < 3; ++j) {
        if ((decision_mask & (3u << (5 + 2 * j))) &&
            (bits & (3u << (5 + 2 * j)))) {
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
  p.depth = glGetUniformLocation(p.id, "u_depth");
  p.constant = glGetUniformLocation(p.id, "u_const");
  p.buffer_color = glGetUniformLocation(p.id, "u_buffer_color");
  p.alpha_ref = glGetUniformLocation(p.id, "u_alpha_ref");
  p.border = glGetUniformLocation(p.id, "u_border");
  glUseProgram(p.id);
  for (int i = 0; i < 3; ++i) {
    const std::string name = "u_tex" + std::to_string(i);
    p.tex[i] = glGetUniformLocation(p.id, name.c_str());
    glUniform1i(p.tex[i], i);
  }
  glUniform1i(glGetUniformLocation(p.id, "u_fog"), kFogUnit);
  p.lights = glGetUniformLocation(p.id, "u_lights");
  if (p.lights >= 0) {
    glUniform1i(p.lights, 4);
  }
  p.gas = glGetUniformLocation(p.id, "u_gas");
  p.fog_color = glGetUniformLocation(p.id, "u_fog_color");
  RDebug::Printf("OOT3D gpu program %u: key %08x%08x", static_cast<uint32_t>(gPrograms.size()),
                 static_cast<uint32_t>(key >> 32), static_cast<uint32_t>(key));
  return gPrograms.emplace(key, p).first->second;
}

void Rgba(uint32_t v, GLfloat* out) {
  for (int i = 0; i < 4; ++i) {
    out[i] = Bits(v, 8 * i, 8) / 255.0f;
  }
}

void SetUniforms(Program& p, const PicaState& state) {
  const uint32_t* regs = state.regs;
  if (p.uniform_generation != state.uniform_generation) {
    p.uniform_generation = state.uniform_generation;
    if (p.c >= 0 && p.c_count > 0) {
      GLfloat packed[kFloatUniforms][4];
      for (int i = 0; i < p.c_count; ++i) {
        std::memcpy(packed[i], state.uniforms[p.constants.source[i]], sizeof(packed[i]));
      }
      glUniform4fv(p.c, p.c_count, &packed[0][0]);
    }
    if (p.constants.split_skin) {
      if (p.cb >= 0 && p.cb_count > 0) {
        glUniform4fv(p.cb, p.cb_count, &state.uniforms[p.constants.bone_base][0]);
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
        glUniform3fv(p.cn, rows, &norms[0][0]);
      }
    }
  }
  if (regs[kRegDepthTransform] & 1) {
    glUniform2f(p.depth, Float24(regs[kRegDepthScale]),
                Float24(regs[kRegDepthOffset]));
  } else {
    glUniform2f(p.depth, -1, 0);
  }
  static const uint32_t kStage[6] = {0xC0, 0xC8, 0xD0, 0xD8, 0xF0, 0xF8};
  GLfloat constants[6][4];
  for (int i = 0; i < 6; ++i) {
    Rgba(regs[kStage[i] + 3], constants[i]);
  }
  glUniform4fv(p.constant, p.constant_count, &constants[0][0]);
  GLfloat buffer[4];
  Rgba(regs[kRegTexEnvBufferColor], buffer);
  glUniform4fv(p.buffer_color, 1, buffer);
  glUniform1f(p.alpha_ref, static_cast<GLfloat>(Bits(regs[kRegAlphaTest], 8, 8)));
  GLfloat border[3][4];
  for (int i = 0; i < 3; ++i) {
    Rgba(regs[kTexUnitBase[i]], border[i]);
  }
  glUniform4fv(p.border, p.border_count, &border[0][0]);
  GLfloat fog[4];
  Rgba(regs[kRegFogColor], fog);
  glUniform3fv(p.fog_color, 1, fog);
  if (p.gas >= 0) {
    const float peak = Half(regs[kRegGasMax]);
    glUniform2f(p.gas, (peak > 0 ? 1.f / peak : 1.f),
                Half(regs[kRegGasAttenuation]));
  }
}

void BindLights(const PicaState& state) {
  static GLuint texture = 0;
  static uint32_t generation = ~0u;
  static uint8_t last[256 * 4];
  glActiveTexture(GL_TEXTURE4);
  if (!texture) {
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 256, 32, 0, GL_RGBA,
                 GL_UNSIGNED_BYTE, nullptr);
  }
  glBindTexture(GL_TEXTURE_2D, texture);
  uint8_t row[256 * 4] = {};
  if (generation != state.light_generation) {
    for (int j = 0; j < 24; ++j) {
      for (int x = 0; x < 256; ++x) {
        PackLightLut(row + 4 * x, state.lighting_lut[j][x]);
      }
      glTexSubImage2D(GL_TEXTURE_2D, 0, 0, j, 256, 1, GL_RGBA, GL_UNSIGNED_BYTE,
                      row);
    }
    generation = state.light_generation;
    std::memset(row, 0, sizeof(row));
  }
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
  if (std::memcmp(row, last, sizeof(row))) {
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 24, 256, 1, GL_RGBA, GL_UNSIGNED_BYTE,
                    row);
    std::memcpy(last, row, sizeof(row));
  }
}

// Fog LUT entry: bits 0-12 signed difference, 13-23 value, both / 2047.
void BindFog(const PicaState& state) {
  static GLuint texture = 0;
  static uint32_t generation = ~0u;
  glActiveTexture(GL_TEXTURE0 + kFogUnit);
  if (!texture) {
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  }
  glBindTexture(GL_TEXTURE_2D, texture);
  const uint32_t mode = state.regs[kRegTexEnvUpdateBuffer] & 7;
  static uint32_t last_mode = 0;
  if (mode == 7) {
    if (last_mode == 7 && generation == state.gas_generation) {
      return;
    }
    uint8_t table[256 * 4];
    for (int i = 0; i < 256; ++i) {
      GasColor(table + 4 * i, state.gas_lut, i);
    }
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 256, 1, 0, GL_RGBA,
                 GL_UNSIGNED_BYTE, table);
    generation = state.gas_generation;
    last_mode = 7;
    return;
  }
  if (mode == 5 && last_mode == 5 && generation == state.fog_generation) {
    return;
  }
  last_mode = mode;
  generation = state.fog_generation;
  uint8_t factors[kFogTexels];
  for (uint32_t i = 0; i < kFogTexels; ++i) {
    const float index = (i + 0.5f) * 128.0f / kFogTexels;
    const uint32_t entry = state.fog_lut[static_cast<uint32_t>(index)];
    const float value = Bits(entry, 13, 11) / 2047.0f;
    const float diff = static_cast<int32_t>(entry << 19) / 524288 / 2047.0f;
    float f = value + diff * (index - static_cast<uint32_t>(index));
    if (mode == 1) {
      f = (static_cast<int16_t>(state.regs[kRegFogSlope]) * index / 128.f +
           static_cast<int16_t>(state.regs[kRegFogOffset])) /
          2048.f;
    }
    f = f < 0 ? 0 : (f > 1 ? 1 : f);
    factors[i] = static_cast<uint8_t>(f * 255.0f + 0.5f);
  }
  glTexImage2D(GL_TEXTURE_2D, 0, GL_LUMINANCE, kFogTexels, 1, 0, GL_LUMINANCE, GL_UNSIGNED_BYTE,
               factors);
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
  const int vx = static_cast<int>(static_cast<int16_t>(Bits(xy, 0, 10) << 6) >> 6);
  const int vy = static_cast<int>(static_cast<int16_t>(Bits(xy, 16, 10) << 6) >> 6);
  glViewport(vx, vy, static_cast<GLsizei>(half_w * 2 + 0.5f),
             static_cast<GLsizei>(half_h * 2 + 0.5f));

  switch (Bits(regs[kRegCullMode], 0, 2)) {
    case 1:  // keep clockwise
      glEnable(GL_CULL_FACE);
      glCullFace(GL_FRONT);
      break;
    case 2:  // keep counter-clockwise
      glEnable(GL_CULL_FACE);
      glCullFace(GL_BACK);
      break;
    default:
      glDisable(GL_CULL_FACE);
      break;
  }
  glFrontFace(GL_CCW);

  const uint32_t scissor = Bits(regs[kRegScissorMode], 0, 2);
  if (scissor == 3) {
    const uint32_t pos = regs[kRegScissorPos];
    const uint32_t dim = regs[kRegScissorDim];
    const int x1 = Bits(pos, 0, 10), y1 = Bits(pos, 16, 10);
    const int x2 = Bits(dim, 0, 10), y2 = Bits(dim, 16, 10);
    glEnable(GL_SCISSOR_TEST);
    glScissor(x1, y1, x2 - x1 + 1, y2 - y1 + 1);
  } else {
    static bool logged = false;
    if (scissor == 1) {
      LogOnce(&logged, "exclusive scissor ignored", scissor);
    }
    glDisable(GL_SCISSOR_TEST);
  }

  const uint32_t mask = regs[kRegDepthColorMask];
  const bool color_write = regs[kRegColorBufferWrite] & 0xF;
  const bool depth_write = regs[kRegDepthBufferWrite] & 3;
  glColorMask(color_write && (mask & 0x100), color_write && (mask & 0x200),
              color_write && (mask & 0x400), color_write && (mask & 0x800));
  if (mask & 1) {
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(Compare(Bits(mask, 4, 3)));
  } else {
    glDisable(GL_DEPTH_TEST);
  }
  glDepthMask(depth_write && (mask & 0x1000));

  const uint32_t stencil = regs[kRegStencilTest];
  if ((stencil & 1) && target.depth_format == 3) {
    if (!gHasPackedDepthStencil) {
      static bool logged = false;
      LogOnce(&logged, "stencil test without a stencil buffer", stencil);
    }
    glEnable(GL_STENCIL_TEST);
    glStencilFunc(Compare(Bits(stencil, 4, 3)), Bits(stencil, 16, 8), Bits(stencil, 24, 8));
    glStencilMask(depth_write ? Bits(stencil, 8, 8) : 0);
    const uint32_t op = regs[kRegStencilOp];
    glStencilOp(StencilOp(Bits(op, 0, 3)), StencilOp(Bits(op, 4, 3)),
                StencilOp(Bits(op, 8, 3)));
  } else {
    glDisable(GL_STENCIL_TEST);
  }

  const uint32_t operation = regs[kRegColorOperation];
  if (Bits(operation, 0, 2) != 0) {
    static bool logged = false;
    LogOnce(&logged, "fragment operation mode", Bits(operation, 0, 2));
  }
  if (operation & 0x100) {
    const uint32_t blend = regs[kRegBlendFunc];
    glEnable(GL_BLEND);
    glBlendEquationSeparate(BlendEquation(Bits(blend, 0, 3)), BlendEquation(Bits(blend, 8, 3)));
    glBlendFuncSeparate(BlendFactor(Bits(blend, 16, 4)), BlendFactor(Bits(blend, 20, 4)),
                        BlendFactor(Bits(blend, 24, 4)), BlendFactor(Bits(blend, 28, 4)));
    GLfloat color[4];
    Rgba(regs[kRegBlendColor], color);
    glBlendColor(color[0], color[1], color[2], color[3]);
  } else {
    glDisable(GL_BLEND);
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

// Binds every vertex attribute for vertices [0, vertex_end).
void SetAttributes(const PicaState& state, const Program& p,
                   uint32_t vertex_end, Attribute* inputs = nullptr) {
  const uint32_t* regs = state.regs;
  const uint32_t base = (regs[kRegAttribBufferBase] & 0x1FFFFFFE) << 3;
  const uint64_t formats =
      static_cast<uint64_t>(regs[kRegAttribFormatHigh] & 0xFFFF) << 32 |
      regs[kRegAttribFormatLow];
  const uint32_t defaults = Bits(regs[kRegAttribFormatHigh], 16, 12);
  const uint32_t count = Bits(regs[kRegAttribFormatHigh], 28, 4) + 1;
  const uint64_t map =
      static_cast<uint64_t>(regs[kRegVsAttribMapHigh]) << 32 | regs[kRegVsAttribMapLow];
  bool bound[16] = {};
  for (uint32_t j = 0; j < 12; ++j) {
    const uint32_t* loader = regs + kRegAttribLoader0 + 3 * j;
    const uint32_t components = Bits(loader[2], 28, 4);
    const uint32_t stride = Bits(loader[2], 16, 8);
    const uint32_t start = base + Bits(loader[0], 0, 28);
    uint32_t offset = 0;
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
          const uint8_t* data =
              PhysicalPointer(start + offset, (vertex_end - 1) * stride + size * bytes);
          if (inputs) {
            inputs[location] = {data, stride, format, size};
          } else {
            glEnableVertexAttribArray(location);
            glVertexAttribPointer(location, size, AttribType(format), GL_FALSE,
                                  stride, data);
          }
          bound[location] = true;
        }
      }
      offset += size * bytes;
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
      glDisableVertexAttribArray(location);
      glVertexAttrib4fv(location, state.fixed[attr]);
      bound[location] = true;
    }
  }
  if (inputs) {
    return;
  }
  for (int location = 0; location < gMaxAttribs; ++location) {
    if (!bound[location]) {
      glDisableVertexAttribArray(location);
    }
  }
}

}  // namespace

int MaxVertexAttribs() { return gMaxAttribs; }

void SetGlAbortHandler(GlAbortFn handler) { gAbortHandler = handler; }

GlFailureInfo LastGlFailureInfo() { return gLastInfo; }

void InitRenderer() {
  const char* extensions = reinterpret_cast<const char*>(glGetString(GL_EXTENSIONS));
  gHasPackedDepthStencil = extensions && std::strstr(extensions, "GL_OES_packed_depth_stencil");
  RDebug::Printf("OOT3D gpu renderer: %s / packed depth-stencil %d",
                 reinterpret_cast<const char*>(glGetString(GL_RENDERER)),
                 gHasPackedDepthStencil);
  glGetIntegerv(GL_MAX_VERTEX_ATTRIBS, &gMaxAttribs);
  if (gMaxAttribs < 8) {
    Fatal("fewer than 8 vertex attributes", gMaxAttribs);
  }
  if (gMaxAttribs > 16) {
    gMaxAttribs = 16;
  }
}

void Draw(const PicaState& state, bool indexed) {
  ++gTotalDraws;
  const uint32_t* regs = state.regs;
  const bool expanded = (regs[kRegGeostageConfig] & 3) == 2;
  // Without a geometry shader, the shader topology assembles a triangle list.
  const uint32_t topology = Bits(regs[kRegPrimitiveConfig], 8, 2);
  static const GLenum kModes[] = {GL_TRIANGLES, GL_TRIANGLE_STRIP, GL_TRIANGLE_FAN,
                                  GL_TRIANGLES};
  Target& target = GetTarget(regs);
  glBindFramebuffer(GL_FRAMEBUFFER, target.fbo);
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

  Program& p = const_cast<Program&>(GetProgram(state));
  RecordProgramInfo(p);
  glUseProgram(p.id);
  SetUniforms(p, state);
  for (uint32_t unit = 0; unit < 3; ++unit) {
    if (regs[kRegTexUnitConfig] & (1u << unit)) {
      BindTexture(unit, regs);
    }
  }
  if (p.lights >= 0) {
    BindLights(state);
  }
  if (regs[kRegTexEnvUpdateBuffer] & 7) {
    BindFog(state);
  }
  SetFixedFunction(regs, target);
  if (!count) {
    return;
  }
  auto before = [&] {
    if (!p.tested) CheckGl("first_draw_pre");
  };
  auto after = [&] {
    if (!p.tested) {
      CheckGl("first_draw_post");
      p.tested = true;
    }
  };
  auto geometry = [&](uint32_t end, const uint8_t* indices, bool shorts,
                      uint32_t first) {
    Attribute attrs[16]{};
    SetAttributes(state, p, end, attrs);
    std::vector<Emitted> triangles;
    ExpandGeometry(state, attrs, indices, shorts, first, count, triangles);
    if (triangles.empty()) {
      return;
    }
    for (int i = 0; i < gMaxAttribs; ++i) {
      glDisableVertexAttribArray(i);
    }
    for (int i = 0; i < 7; ++i) {
      const int location = p.location[i];
      if (location < 0) {
        continue;
      }
      glEnableVertexAttribArray(location);
      glVertexAttribPointer(location, 4, GL_FLOAT, GL_FALSE, sizeof(Emitted),
                            triangles[0].output[i].v);
    }
    before();
    glDrawArrays(GL_TRIANGLES, 0, triangles.size());
    after();
  };
  if (indexed) {
    const uint32_t base = (regs[kRegAttribBufferBase] & 0x1FFFFFFE) << 3;
    const uint32_t index_reg = regs[kRegIndexBuffer];
    const bool shorts = index_reg >> 31;
    const uint8_t* indices =
        PhysicalPointer(base + Bits(index_reg, 0, 28), count * (shorts ? 2 : 1));
    uint32_t max = 0;
    for (uint32_t i = 0; i < count; ++i) {
      uint32_t v;
      if (shorts) {
        uint16_t s;
        std::memcpy(&s, indices + 2 * i, 2);
        v = s;
      } else {
        v = indices[i];
      }
      max = v > max ? v : max;
    }
    gLastInfo.max_index = max;
    if (expanded) {
      return geometry(max + 1, indices, shorts, 0);
    }
    SetAttributes(state, p, max + 1);
    before();
    glDrawElements(kModes[topology], count, shorts ? GL_UNSIGNED_SHORT : GL_UNSIGNED_BYTE,
                   indices);
    after();
  } else {
    const uint32_t first = regs[kRegVertexOffset];
    gLastInfo.max_index = first + count;
    if (expanded) {
      return geometry(first + count, nullptr, false, first);
    }
    SetAttributes(state, p, first + count);
    before();
    glDrawArrays(kModes[topology], first, count);
    after();
  }
}

void FillTargets(uint32_t start, uint32_t value, uint32_t end, uint32_t control) {
  auto* host = reinterpret_cast<uint8_t*>(start);
  for (Target& t : gTargets) {
    if (t.color == host) {
      // The fill value is laid out as the pixel bytes in memory.
      uint8_t pixel[4];
      std::memcpy(pixel, &value, 4);
      uint8_t rgba[4];
      DecodePixel(t.color_format, pixel, rgba);
      GLfloat c[4];
      for (int i = 0; i < 4; ++i) {
        c[i] = rgba[i] / 255.0f;
      }
      glBindFramebuffer(GL_FRAMEBUFFER, t.fbo);
      glDisable(GL_SCISSOR_TEST);
      glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
      glClearColor(c[0], c[1], c[2], c[3]);
      glClear(GL_COLOR_BUFFER_BIT);
    }
    if (t.depth == host) {
      float depth;
      uint32_t stencil = 0;
      if (control & 0x200) {  // D24S8
        depth = (value & 0xFFFFFF) / 16777215.0f;
        stencil = value >> 24;
      } else if (control & 0x100) {
        depth = (value & 0xFFFFFF) / 16777215.0f;
      } else {
        depth = (value & 0xFFFF) / 65535.0f;
      }
      glBindFramebuffer(GL_FRAMEBUFFER, t.fbo);
      glDisable(GL_SCISSOR_TEST);
      glDepthMask(GL_TRUE);
      glStencilMask(0xFF);
      glClearDepthf(depth);
      glClearStencil(static_cast<GLint>(stencil));
      glClear(GL_DEPTH_BUFFER_BIT | (gHasPackedDepthStencil ? GL_STENCIL_BUFFER_BIT : 0));
    }
  }
  (void)end;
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
