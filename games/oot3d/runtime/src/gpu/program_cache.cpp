// From PICA registers to a linked GL program, and the list of programs that is
// linked at startup.

#include "game.h"
#include "gpu/renderer_internal.h"

#include <algorithm>
#include <bit>
#include <deque>

#include "gpu/perf_stats.h"
#include "gpu/position_bound.h"
#include "gpu/program_hash.h"
#include "gpu/program_warmup.h"
#include "gpu/shader_dump.h"
#include "gpu/stall_trace.h"
#include "gpu/tev_shader_gen.h"
#include "runtime.h"

namespace ctr::gpu {

namespace {

struct VertexAnalysis {
  VertexPath path = VertexPath::Dynamic;
  uint32_t decisions = 0;
  PositionSlice position;
};

// Many PICA keys may select one GL program. Its uniforms and the shadow
// copies tracking them must always have exactly one owner.
std::deque<Program> gLinked;

}  // namespace

std::unordered_map<uint64_t, Program*> gPrograms;

namespace {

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

uint32_t gCodeGeneration = ~0u;

uint64_t gCodeHash = 0;

ProgramSlot gProgramHashes[128];

}  // namespace

uint32_t gProgramOrdinal = 0;

namespace {

uint64_t gLastCompiledKey = 0;

std::string gLastCompiledVs;

std::string gLastCompiledFs;

std::string gLastInfoLog;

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

}  // namespace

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

namespace {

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
    RDebug::Printf(GAME_TAG " gpu shader compile failed: %s", log);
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
    RDebug::Printf(GAME_TAG " gpu program link failed: %s", log);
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

}  // namespace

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
  RDebug::Printf(GAME_TAG " gpu program %u: key %08x%08x link %u",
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

namespace {

// The signature includes the code, swizzles, entry, control uniforms, input
// mapping mask and output map. Only this AQEW selector path uses the position
// equation assumed by the palette bound. Hash the fields, never host padding.
constexpr uint64_t kSmoothVertex = 0x15b6a474f7caaf67ull;

constexpr uint64_t kRigidVertex = 0x6cffe839b126bf9full;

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

}  // namespace

void PrewarmPrograms() {
  const auto start = PerfNowUs();
  std::string bytes;
  const int err = warmup::Read(bytes);
  if (err == KErrNotFound || err == KErrPathNotFound) {
    return;
  }
  std::vector<warmup::Entry> entries;
  if (err || !warmup::Decode(bytes, GAME_VERSION, entries)) {
    RDebug::Printf(GAME_TAG " gpu skip program cache %d", err ? err : KErrCorrupt);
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
  RDebug::Printf(GAME_TAG " gpu prewarmed %u of %u programs in %u ms",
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
  const auto n = warmup::Encode(entries, GAME_VERSION, bytes);
  if (!n) {
    return;
  }
  const int err = warmup::Write(bytes);
  RDebug::Printf(GAME_TAG " gpu save %u warmup programs %u bytes rc %d", n,
                 static_cast<unsigned>(bytes.size()), err);
}

}  // namespace ctr::gpu
