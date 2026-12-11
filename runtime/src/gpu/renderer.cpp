// PICA draw calls on GLES2: render targets as FBOs, generated programs,
// client-side vertex arrays read straight from guest memory, fixed-function
// state mapped to GL.

#include "gpu/renderer.h"

#include <e32debug.h>

#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

#include "gpu/gpu.h"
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
  GLuint id = 0;
  GLint c = -1, depth = -1, constant = -1, buffer_color = -1, alpha_ref = -1, border = -1;
  GLint tex[3] = {-1, -1, -1};
  GLint fog_color = -1;
  int location[16];  // GL attribute location of each input register, -1 if unused
  uint32_t uniform_generation = ~0u;
};

std::vector<Target> gTargets;
std::vector<Alias> gAliases;
std::unordered_map<uint64_t, Program> gPrograms;
uint32_t gCodeGeneration = ~0u;
uint64_t gCodeHash = 0;
const Program* gCurrent = nullptr;
bool gHasPackedDepthStencil = false;
GLint gMaxAttribs = 8;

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
    Fatal("compile generated shader", type);
  }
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

const Program& GetProgram(const PicaState& state) {
  const uint32_t* regs = state.regs;
  if (gCodeGeneration != state.code_generation) {
    gCodeGeneration = state.code_generation;
    gCodeHash = Fnv(state.swizzle, sizeof(state.swizzle), Fnv(state.code, sizeof(state.code)));
  }
  VertexShaderKey vs;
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
  uint64_t key = Fnv(&vs.entry, sizeof(vs) - offsetof(VertexShaderKey, entry), gCodeHash);
  const FragmentKey fs = MakeFragmentKey(regs);
  key = Fnv(&fs, sizeof(fs), key);
  auto found = gPrograms.find(key);
  if (found != gPrograms.end()) {
    return found->second;
  }
  const std::string vs_source = TranslateVertexShader(vs);
  const std::string fs_source = GenerateFragmentShader(fs);
  DumpShader(key, "vert", vs_source);
  DumpShader(key, "frag", fs_source);
  Program p;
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
    Fatal("link generated program", 0);
  }
  p.c = glGetUniformLocation(p.id, "c");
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
    glUniform4fv(p.c, 96, &state.uniforms[0][0]);
  }
  glUniform2f(p.depth, Float24(regs[kRegDepthScale]), Float24(regs[kRegDepthOffset]));
  static const uint32_t kStage[6] = {0xC0, 0xC8, 0xD0, 0xD8, 0xF0, 0xF8};
  GLfloat constants[6][4];
  for (int i = 0; i < 6; ++i) {
    Rgba(regs[kStage[i] + 3], constants[i]);
  }
  glUniform4fv(p.constant, 6, &constants[0][0]);
  GLfloat buffer[4];
  Rgba(regs[kRegTexEnvBufferColor], buffer);
  glUniform4fv(p.buffer_color, 1, buffer);
  glUniform1f(p.alpha_ref, static_cast<GLfloat>(Bits(regs[kRegAlphaTest], 8, 8)));
  GLfloat border[3][4];
  for (int i = 0; i < 3; ++i) {
    Rgba(regs[kTexUnitBase[i]], border[i]);
  }
  glUniform4fv(p.border, 3, &border[0][0]);
  GLfloat fog[4];
  Rgba(regs[kRegFogColor], fog);
  glUniform3fv(p.fog_color, 1, fog);
}

// Fog LUT entry: bits 0-12 signed difference, 13-23 value, both / 2047.
void BindFog(const PicaState& state) {
  static GLuint texture = 0;
  static uint32_t generation = ~0u;
  if (!texture) {
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  }
  glActiveTexture(GL_TEXTURE0 + kFogUnit);
  glBindTexture(GL_TEXTURE_2D, texture);
  if (generation == state.fog_generation) {
    return;
  }
  generation = state.fog_generation;
  uint8_t factors[kFogTexels];
  for (uint32_t i = 0; i < kFogTexels; ++i) {
    const float index = (i + 0.5f) * 128.0f / kFogTexels;
    const uint32_t entry = state.fog_lut[static_cast<uint32_t>(index)];
    const float value = Bits(entry, 13, 11) / 2047.0f;
    const float diff = static_cast<int32_t>(entry << 19) / 524288 / 2047.0f;
    float f = value + diff * (index - static_cast<uint32_t>(index));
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
void SetAttributes(const PicaState& state, const Program& p, uint32_t vertex_end) {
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
        const int location = p.location[(map >> (4 * attr)) & 15];
        if (location >= 0 && vertex_end) {
          const uint8_t* data =
              PhysicalPointer(start + offset, (vertex_end - 1) * stride + size * bytes);
          glEnableVertexAttribArray(location);
          glVertexAttribPointer(location, size, AttribType(format), GL_FALSE, stride, data);
          bound[location] = true;
        }
      }
      offset += size * bytes;
    }
  }
  for (uint32_t attr = 0; attr < count; ++attr) {
    const int location = p.location[(map >> (4 * attr)) & 15];
    if (location >= 0 && !bound[location]) {
      glDisableVertexAttribArray(location);
      glVertexAttrib4fv(location, state.fixed[attr]);
      bound[location] = true;
    }
  }
  for (int location = 0; location < gMaxAttribs; ++location) {
    if (!bound[location]) {
      glDisableVertexAttribArray(location);
    }
  }
}

}  // namespace

int MaxVertexAttribs() { return gMaxAttribs; }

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
  const uint32_t* regs = state.regs;
  if (Bits(regs[kRegGeostageConfig], 0, 2) == 2) {
    static bool logged = false;
    LogOnce(&logged, "geometry shader draw skipped", regs[kRegGeostageConfig]);
    return;
  }
  // Without a geometry shader, the shader topology assembles a triangle list.
  const uint32_t topology = Bits(regs[kRegPrimitiveConfig], 8, 2);
  static const GLenum kModes[] = {GL_TRIANGLES, GL_TRIANGLE_STRIP, GL_TRIANGLE_FAN,
                                  GL_TRIANGLES};
  Target& target = GetTarget(regs);
  glBindFramebuffer(GL_FRAMEBUFFER, target.fbo);
  Program& p = const_cast<Program&>(GetProgram(state));
  glUseProgram(p.id);
  SetUniforms(p, state);
  for (uint32_t unit = 0; unit < 3; ++unit) {
    if (regs[kRegTexUnitConfig] & (1u << unit)) {
      BindTexture(unit, regs);
    }
  }
  if ((regs[kRegTexEnvUpdateBuffer] & 7) == 5) {
    BindFog(state);
  }
  SetFixedFunction(regs, target);
  const uint32_t count = regs[kRegNumVertices];
  if (!count) {
    return;
  }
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
    SetAttributes(state, p, max + 1);
    glDrawElements(kModes[topology], count, shorts ? GL_UNSIGNED_SHORT : GL_UNSIGNED_BYTE,
                   indices);
  } else {
    const uint32_t first = regs[kRegVertexOffset];
    SetAttributes(state, p, first + count);
    glDrawArrays(kModes[topology], first, count);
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
