// From PICA registers to a linked GL program, and the list of programs that is
// linked at startup.

#include "game.h"
#include "gpu/renderer_internal.h"

#include <algorithm>
#include <bit>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <list>
#include <memory>
#include <set>
#include <string_view>
#include <utility>

#include "gpu/gpu.h"
#include "gpu/perf_stats.h"
#include "gpu/program_hash.h"
#include "gpu/shader_dump.h"
#include "gpu/stages.h"
#include "gpu/stall_trace.h"
#include "gpu/tev_shader_gen.h"
#include "gpu/vertex_specializer.h"
#include "runtime.h"

namespace ctr::gpu {

bool gCollectPrograms = false;

namespace {

// Many PICA keys may select one GL program. Its uniforms and the shadow
// copies tracking them must always have exactly one owner. Those dropped to save
// memory stay here without their GL object, as do the texts of their shaders.
std::list<Program> gLinked;
unsigned gLive = 0;  // with a GL object

ShaderCache gVertexShaders, gFragmentShaders;

}  // namespace

std::unordered_map<uint64_t, Program*> gPrograms;
uint32_t gDrawClock = 0;
uint32_t gStage = 0;

namespace {

// Position slices live for the GL context.
// unordered_map rehash preserves references. The short lookup tables below
// borrow those entries and never own a second copy of source or position code.
std::unordered_map<uint64_t, PositionSlice> gPositionSlices;

// One specialization of a vertex program. Different constants usually lead to
// the same code, so these are interned by the code itself.
struct VertexVariant {
  std::vector<uint32_t> code, swizzle;
  DerivedRows derived;
  uint8_t derived_row[DerivedRows::kMaxRows] = {};
  uint64_t id = 0, derived_id = 0;
  PositionSlice position;
  // Clip x, y, z and w as rows: of `derived` from kFloatUniforms on.
  uint8_t clip_row[4] = {};
  bool has_clip_rows = false;
};

std::unordered_map<uint64_t, VertexVariant> gVertexVariants;

struct VertexRecipe {
  SpecializedVertex vertex;  // all but the conditions is in the variant
  const VertexVariant* variant = nullptr;
};

// The latest specializations of a program and varying set, any order.
struct VertexRecipes {
  static constexpr uint32_t kMax = 32;
  std::vector<VertexRecipe> recent;
  uint32_t next = 0;
};

std::unordered_map<uint64_t, VertexRecipes> gVertexRecipes;

struct ProgramSlot : ProgramHashSlot {
  uint64_t vertex_hash = 0;
  uint32_t varyings = 0;
  VertexRecipe recipe;  // a copy: the shared list drops old entries
  const VertexVariant* variant = nullptr;
  bool skip_fog = false;
  const PositionSlice* position = nullptr;
  Program* program = nullptr;
};

struct VertexStage {
  const Program* program = nullptr;
  const PositionSlice* position = nullptr;
  uint32_t varyings = 0;
  std::string tail;
  const Shader* shader = nullptr;
};

struct FragmentStage {
  FragmentKey key{};
  VertexTail tail;
  const Shader* shader = nullptr;
};

VertexStage gVertices[64];

FragmentStage gFragments[64];

uint32_t gCodeGeneration = ~0u;

uint64_t gCodeHash = 0;

ProgramSlot gProgramHashes[256];

}  // namespace

uint32_t gProgramOrdinal = 0;

namespace {

uint64_t gLastCompiledKey = 0;

std::string gLastCompiledVs;

std::string gLastCompiledFs;

std::string gLastInfoLog;

}  // namespace

void RecordProgramInfo(const ProgramDesc& p) {
  gLastInfo.programs = static_cast<uint32_t>(gPrograms.size());
  gLastInfo.targets = static_cast<uint32_t>(gTargets.size());
  gLastInfo.program_number = p.number;
  gLastInfo.program_key = p.key;
  gLastInfo.vs_bytes = p.vs_bytes;
  gLastInfo.fs_bytes = p.fs_bytes;
  gLastInfo.vs_dyn_reads = p.vs_dyn_reads;
  gLastInfo.input_mask = p.input_mask;
  gLastInfo.output_mask = p.output_mask;
  gLastInfo.c_count = p.c_count > 0 ? static_cast<uint32_t>(p.c_count) : 0;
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
  auto& cache = type == GL_VERTEX_SHADER ? gVertexShaders : gFragmentShaders;
  const auto [it, fresh] = cache.try_emplace(source, 0);
  if (it->second) return &*it;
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
      if (fresh) cache.erase(it);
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
  it->second = shader;
  return &*it;
}

uint32_t InputMask(const PicaState& state) {
  const uint32_t* regs = state.regs;
  const uint32_t count = state.immediate
                             ? state.immediate_attributes
                             : Bits(regs[kRegAttribFormatHigh], 28, 4) + 1;
  const uint64_t map =
      static_cast<uint64_t>(regs[kRegVsAttribMapHigh]) << 32 | regs[kRegVsAttribMapLow];
  uint32_t mask = 0;
  for (uint32_t i = 0; i < count; ++i) {
    mask |= 1u << ((map >> (4 * i)) & 15);
  }
  return mask;
}

// Input registers whose attribute has a fixed value instead of a buffer.
// implied_w: those with a buffer of fewer than four components.
uint32_t FixedInputMask(const uint32_t* regs, uint32_t* implied_w = nullptr) {
  const uint32_t defaults = Bits(regs[kRegAttribFormatHigh], 16, 12);
  uint32_t buffered = 0;
  for (uint32_t j = 0; j < 12; ++j) {
    const uint32_t* loader = regs + kRegAttribLoader0 + 3 * j;
    for (uint32_t k = 0; k < Bits(loader[2], 28, 4); ++k) {
      buffered |= 1u << (k < 8 ? Bits(loader[1], 4 * k, 4)
                               : Bits(loader[2], 4 * (k - 8), 4));
    }
  }
  buffered &= ~defaults;
  const uint32_t count = Bits(regs[kRegAttribFormatHigh], 28, 4) + 1;
  const uint64_t map =
      static_cast<uint64_t>(regs[kRegVsAttribMapHigh]) << 32 | regs[kRegVsAttribMapLow];
  uint32_t mask = 0;
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t input = 1u << ((map >> (4 * i)) & 15);
    if (!(buffered & (1u << i))) {
      mask |= input;
    } else if (implied_w) {
      const uint32_t format = i < 8 ? regs[kRegAttribFormatLow] >> (4 * i)
                                    : regs[kRegAttribFormatHigh] >> (4 * (i - 8));
      if ((format >> 2 & 3) != 3) *implied_w |= input;
    }
  }
  return mask;
}

DrawConstants ConstantsOf(const PicaState& state) {
  DrawConstants draw;
  draw.uniforms = state.uniforms;
  if (state.immediate) return draw;
  const uint32_t* regs = state.regs;
  draw.fixed_mask = FixedInputMask(regs, &draw.implied_w);
  if (!draw.fixed_mask) return draw;
  const uint32_t count = Bits(regs[kRegAttribFormatHigh], 28, 4) + 1;
  const uint64_t map =
      static_cast<uint64_t>(regs[kRegVsAttribMapHigh]) << 32 | regs[kRegVsAttribMapLow];
  for (uint32_t i = 0; i < count; ++i) {
    draw.fixed[(map >> (4 * i)) & 15] = state.fixed[i];
  }
  return draw;
}

// Points the slot at the code specialized for this draw's constants, or at no
// variant when the program has to run as it is.
void SelectVariant(const PicaState& state, const VertexShaderKey& vs,
                   ProgramSlot& slot) {
  const DrawConstants draw = ConstantsOf(state);
  if (slot.recipe.variant && slot.recipe.vertex.Matches(draw)) {
    slot.variant = slot.recipe.variant;
    return;
  }
  auto& list = gVertexRecipes[Fnv(&slot.varyings, sizeof(slot.varyings), slot.vertex_hash)];
  for (const auto& recipe : list.recent) {
    if (recipe.vertex.Matches(draw)) {
      slot.recipe = recipe;
      slot.variant = recipe.variant;
      return;
    }
  }
  slot.variant = nullptr;
  VertexRecipe recipe;
  if (!SpecializeVertex(vs, draw, slot.varyings, &recipe.vertex)) return;
  auto& vertex = recipe.vertex;
  const auto& terms = vertex.derived.terms;
  const uint64_t derived_id =
      terms.empty() ? 0
                    : Fnv(vertex.derived.steps.data(),
                          sizeof(DerivedRows::Step) * vertex.derived.steps.size(),
                          Fnv(terms.data(), sizeof(terms[0]) * terms.size(), 1));
  const uint64_t id = Fnv(vertex.code.data(), 4 * vertex.code.size(),
                          Fnv(&derived_id, sizeof(derived_id), slot.vertex_hash));
  auto [it, created] = gVertexVariants.try_emplace(id);
  auto& variant = it->second;
  if (created) {
    variant.id = id;
    variant.derived_id = derived_id;
    VertexShaderKey key = vs;
    key.code = vertex.plain.data();
    key.entry = 0;
    variant.position = ExtractPositionSlice(key);
    variant.code = std::move(vertex.code);
    variant.swizzle = std::move(vertex.swizzle);
    variant.derived = std::move(vertex.derived);
    std::copy(std::begin(vertex.derived_row), std::end(vertex.derived_row),
              variant.derived_row);
    if (variant.position.valid) {
      key.code = variant.code.data();
      key.swizzle = variant.swizzle.data();
      variant.has_clip_rows =
          FindClipRows(key, variant.position, variant.clip_row);
      for (auto& row : variant.clip_row) {
        for (uint32_t k = 0; k < variant.derived.count; ++k) {
          if (row == variant.derived_row[k]) {
            row = static_cast<uint8_t>(kFloatUniforms + k);
            break;
          }
        }
      }
    }
  }
  vertex.plain = {};
  vertex.code = {};
  vertex.swizzle = {};
  vertex.derived = {};
  recipe.variant = &variant;
  if (list.recent.size() < VertexRecipes::kMax) {
    list.recent.push_back(recipe);
  } else {
    list.recent[list.next++ % VertexRecipes::kMax] = recipe;
  }
  slot.recipe = std::move(recipe);
  slot.variant = &variant;
}

uint32_t DeclaredAttributes(const std::string& source) {
  constexpr char kDeclaration[] = "attribute vec4 v";
  uint32_t mask = 0;
  for (size_t at = 0; (at = source.find(kDeclaration, at)) != std::string::npos;) {
    at += sizeof(kDeclaration) - 1;
    mask |= 1u << std::atoi(source.c_str() + at);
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
  vs.fixed_mask = 0;
}

bool PrepareDraw(const PicaState& state, const ProgramSlot& slot,
                 DrawPlan& plan, uint32_t fog);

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
  // Each question costs the 808 about 0.3 ms, so ask only for active names.
  std::vector<std::string> names;
  const auto locate = [&](const char* name) {
    return std::find(names.begin(), names.end(), name) != names.end()
               ? glGetUniformLocation(p.id, name)
               : -1;
  };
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
    names.emplace_back(name);
    if (type == GL_FLOAT_VEC4) {
      if (!std::strcmp(name, "c") && size < p.c_count) {
        p.c_count = size;
      } else if (!std::strcmp(name, "u_const") && size < p.constant_count) {
        p.constant_count = size;
      } else if (!std::strcmp(name, "u_border") && size < p.border_count) {
        p.border_count = size;
      }
    }
  }
  p.c = locate("c");
  p.rows_addressable = p.c >= 0 && glGetUniformLocation(p.id, "c[1]") >= 0;
  p.depth = locate("u_depth");
  p.constant = locate("u_const");
  p.buffer_color = locate("u_buffer_color");
  p.alpha_ref = locate("u_alpha_ref");
  p.border = locate("u_border");
  gGl.UseProgram(p.id);
  for (int i = 0; i < 3; ++i) {
    const std::string name = "u_tex" + std::to_string(i);
    p.tex[i] = locate(name.c_str());
    if (p.tex[i] >= 0) {
      glUniform1i(p.tex[i], i);
    }
  }
  p.fog_sampler = locate("u_fog");
  if (p.fog_sampler >= 0) {
    glUniform1i(p.fog_sampler, kFogUnit);
  }
  p.lights = locate("u_lights");
  if (p.lights >= 0) {
    glUniform1i(p.lights, 4);
  }
  static const char* const kLightNames[] = {"u_lpos", "u_lamb", "u_ldif", "u_spec0",
                                            "u_spec1"};
  for (int i = 0; i < Program::kLightVectors; ++i) {
    p.light_location[i] = locate(kLightNames[i]);
  }
  static const char* const kLutNames[] = {"u_lut0", "u_lut1", "u_lut2"};
  for (int i = 0; i < 3; ++i) {
    p.lut_locations[i] = locate(kLutNames[i]);
  }
  p.lut_base = locate("u_lutb");
  p.fog_table = locate("u_fogt");
  p.fog_base = locate("u_fogb");
  p.gas = locate("u_gas");
  p.fog_color = locate("u_fog_color");
}

bool Link(Program& p, bool warming) {
  p.id = glCreateProgram();
  ++gLive;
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
      p.id = 0;
      --gLive;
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
  if (!warming && PerfDetailed()) {
    ++acc.links;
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
        (p.pending || p.constants == constants)) {
      return &p;
    }
  }
  return nullptr;
}

void Unlink(Program& victim) {
  glDeleteProgram(victim.id);
  victim.id = 0;
  --gLive;
  ++gPerfGauges.dropped;
  gGl.program_valid = false;  // the name may come again
  for (const Shader* shader : {victim.vertex, victim.fragment}) {
    const bool used = std::any_of(gLinked.begin(), gLinked.end(), [&](const Program& p) {
      return p.id && (p.vertex == shader || p.fragment == shader);
    });
    if (used) continue;
    glDeleteShader(shader->second);
    const_cast<Shader*>(shader)->second = 0;
  }
}

// Makes room for one more program: the one whose last use is the longest ago
// goes. Call this before compiling, which may bring one of its shaders back.
void MakeRoom() {
  while (gLive >= warmup::kMaxLinked) {
    Program* victim = nullptr;
    for (auto& p : gLinked) {
      if (p.id && (!victim || p.last_use < victim->last_use)) victim = &p;
    }
    Unlink(*victim);
  }
}

void SetConstantLayout(Program& p, ProgramDesc& desc) {
  // A prewarmed program already knows the driver's active array bounds.
  desc.c_count = std::min(p.c_count, desc.c_count);
  static_cast<ProgramDesc&>(p) = desc;
  p.reads = p.constants.count == kFloatUniforms ? ConstantReads::Find(p.vertex->first, p.c_count)
                                                : ConstantReads::All(p.c_count);
  p.uses_palette = p.vs_dyn_reads > 0 || p.derived;
  for (int i = 0; !p.uses_palette && i < p.c_count; ++i) {
    p.uses_palette = InBonePalette(p.constants.source[i]);
  }
}

// Links a dropped program again. What is known of its uniforms is void.
bool Relink(Program& p, bool warming) {
  MakeRoom();
  ProgramDesc desc = p;
  Program fresh;
  static_cast<ProgramDesc&>(fresh) = desc;
  fresh.vertex = p.vertex;
  fresh.fragment = p.fragment;
  fresh.pending = p.pending;
  fresh.warmed = p.warmed;
  fresh.last_use = p.last_use;
  fresh.stage = p.stage;
  fresh.drawn = p.drawn;
  fresh.failed = p.failed;
  fresh.first_state = p.first_state;
  p = fresh;
  if (!Compile(GL_VERTEX_SHADER, p.vertex->first, warming) ||
      !Compile(GL_FRAGMENT_SHADER, p.fragment->first, warming)) {
    return false;
  }
  if (!p.pending) SetConstantLayout(p, desc);
  return Link(p, warming);
}

// The vertex outputs a material needs. Its shaders tell, so this is remembered.
std::unordered_map<uint64_t, uint32_t> gMaterialVaryings;

// The lists read at startup, with the programs they know by key, sorted.
struct KnownProgram {
  uint64_t key;
  const warmup::Key* desc;
  const warmup::Entry* entry;
};

struct KnownPrograms {
  warmup::Bytes shipped_bytes, learned_bytes;
  warmup::List shipped, learned;
  std::vector<KnownProgram, NativeAllocator<KnownProgram>> keys;

  const KnownProgram* Find(uint64_t key) const {
    const auto it = std::lower_bound(keys.begin(), keys.end(), key,
                                     [](const KnownProgram& k, uint64_t v) { return k.key < v; });
    return it != keys.end() && it->key == key ? &*it : nullptr;
  }

  void Index() {
    for (const auto* list : {&learned, &shipped}) {
      if (list->generator != CTR_GENERATOR) continue;
      for (const auto& key : list->keys) {
        keys.push_back({key.key, &key, &list->programs[key.program]});
      }
      for (const auto& m : list->materials) gMaterialVaryings.emplace(m.key, m.varyings);
    }
    std::sort(keys.begin(), keys.end(),
              [](const KnownProgram& a, const KnownProgram& b) { return a.key < b.key; });
  }
};

KnownPrograms gKnown;

uint32_t MaterialVaryings(const FragmentKey& fs) {
  const auto [it, created] = gMaterialVaryings.try_emplace(Fnv(&fs, sizeof(fs), 0));
  if (created) {
    VertexTail tail;
    GenerateFragmentShader(fs, &tail);
    it->second = tail.varyings;
  }
  return it->second;
}

}  // namespace

Program* GetProgram(const PicaState& state, DrawPlan& plan) {
  const uint32_t* regs = state.regs;
  if (gCodeGeneration != state.code_generation) {
    gCodeGeneration = state.code_generation;
    gCodeHash = static_cast<uint64_t>(state.code_hash[0]) << 32 | state.code_hash[1];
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
  vs.input_mask = InputMask(state);
  // Shaders may read up to 12 inputs, of which models often feed only a few.
  if (std::popcount(vs.input_mask) > gMaxAttribs && !state.immediate) {
    vs.fixed_mask = FixedInputMask(regs);
  }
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
  auto& slot = gProgramHashes[gProgramOrdinal++ & 255];
  if (!slot.Matches(seed, vs, fs)) {
    slot.vertex_hash = Fnv(&vs.entry, ProgramHashSlot::kVsSize, seed);
    slot.Store(seed, vs, fs, Fnv(&fs, sizeof(fs), slot.vertex_hash));
    slot.varyings = MaterialVaryings(fs);
    slot.recipe = {};
    slot.variant = nullptr;
    slot.position = nullptr;
    slot.program = nullptr;
  }
  if (!expanded) {
    const auto* previous = slot.variant;
    SelectVariant(state, vs, slot);
    if (slot.variant != previous) {
      slot.position = slot.variant ? &slot.variant->position : nullptr;
      slot.program = nullptr;
    }
    if (slot.variant) {
      vs.code = slot.variant->code.data();
      vs.swizzle = slot.variant->swizzle.data();
      vs.entry = 0;
    }
  }
  if (!slot.position) {
    auto [it, created] = gPositionSlices.try_emplace(slot.vertex_hash);
    if (created && !expanded) it->second = ExtractPositionSlice(vs);
    slot.position = &it->second;
    slot.program = nullptr;
  }
  if (plan.count && !expanded && !PrepareDraw(state, slot, plan, fs.fog)) {
    return nullptr;
  }
  if (slot.program && slot.program->id && slot.skip_fog == plan.skip_fog) {
    return slot.program;
  }
  slot.skip_fog = plan.skip_fog;
  uint64_t key = slot.hash;
  if (plan.skip_fog) {
    fs.fog = 0;
    key = Fnv(&fs, sizeof(fs), slot.vertex_hash);
  }
  if (slot.variant) {
    key = Fnv(&slot.variant->id, sizeof(slot.variant->id), key);
  }
  auto found = gPrograms.find(key);
  if (found != gPrograms.end()) {
    slot.program = found->second;
    if (!slot.program->id) Relink(*slot.program, false);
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
  VertexStage* vertex = nullptr;  // where to remember what was generated
  FragmentStage* fragment = nullptr;
  std::string tail_text;
  if (const auto* known = gKnown.Find(key)) {
    const auto& k = *known->desc;
    std::copy(std::begin(k.constants), std::end(k.constants), constants.source);
    constants.derived = k.derived;
    constants.count = k.constant_count;
    desc.vs_dyn_reads = k.dynamic_reads;
    desc.light_plan.bits = k.light_plan;
    gLastCompiledVs = known->entry->vertex;
    gLastCompiledFs = known->entry->fragment;
    desc.input_mask = known->entry->mask;
  } else {
    fragment = &gFragments[HashFragmentKey(fs) & 63];
    if (fragment->shader && fragment->key == fs) {
      gLastCompiledFs = fragment->shader->first;
    } else {
      fragment->shader = nullptr;
      gLastCompiledFs = GenerateFragmentShader(fs, &fragment->tail);
    }
    // The specialized program keeps the outputs of slot.varyings. Without fog a
    // material needs no more than those.
    const VertexTail& tail = fragment->tail;
    const uint32_t varyings = tail.varyings;
    tail_text = tail.declarations + tail.body;
    const uint32_t variant = static_cast<uint32_t>(slot.vertex_hash) ^ varyings;
    vertex = &gVertices[variant & 63];
    if (vertex->program && vertex->position == slot.position &&
        vertex->varyings == varyings && vertex->tail == tail_text) {
      constants = vertex->program->constants;
      desc.vs_dyn_reads = vertex->program->vs_dyn_reads;
      gLastCompiledVs = vertex->shader->first;
    } else {
      gLastCompiledVs = TranslateVertexShader(vs, &constants, tail);
      if (slot.variant && slot.variant->derived_id) {
        constants.derived = slot.variant->derived_id;
        for (uint32_t i = 0; i < constants.count; ++i) {
          for (uint32_t k = 0; k < slot.variant->derived.count; ++k) {
            if (constants.source[i] == slot.variant->derived_row[k]) {
              constants.source[i] = static_cast<uint8_t>(kFloatUniforms + k);
              break;
            }
          }
        }
      }
      desc.vs_dyn_reads = static_cast<uint32_t>(CountDynamicReads(gLastCompiledVs));
    }
    desc.light_plan = tail.light;
    desc.input_mask = DeclaredAttributes(gLastCompiledVs);
  }
  if (constants.derived) desc.derived = &slot.variant->derived;
  const auto& vs_source = gLastCompiledVs;
  const auto& fs_source = gLastCompiledFs;
  gLastCompiledKey = key;
  gLastInfoLog.clear();
  desc.number = static_cast<uint32_t>(gPrograms.size());
  desc.key = key;
  desc.vs_bytes = static_cast<uint32_t>(vs_source.size());
  desc.fs_bytes = static_cast<uint32_t>(fs_source.size());
  desc.fixed_mask = vs.fixed_mask;
  desc.output_mask = vs.output_mask;
  desc.c_count = constants.count;
  RecordProgramInfo(desc);
  DumpShader(key, "vert", vs_source);
  DumpShader(key, "frag", fs_source);
  if (desc.vs_dyn_reads > kMaxDynamicReads) {
    // Desktop drivers take these, so say it before the phone does.
    gLastInfoLog = "too many dynamic uniform reads for the 808";
    gLastInfo.info_log = gLastInfoLog.c_str();
    if (gAbortHandler) gAbortHandler("vertex shader limit", desc.vs_dyn_reads);
    Fatal("dynamic uniform reads", desc.vs_dyn_reads);
  }
  MakeRoom();
  const Shader* const vs_shader = Compile(GL_VERTEX_SHADER, vs_source);
  const Shader* const fs_shader = Compile(GL_FRAGMENT_SHADER, fs_source);
  auto* link = FindLink(vs_shader, fs_shader, desc.input_mask, constants);
  const bool cold = !link;
  if (cold) {
    link = &gLinked.emplace_back();
    link->vertex = vs_shader;
    link->fragment = fs_shader;
  } else {
    if (!link->id) Relink(*link, false);
    if (link->pending) ++gPerfGauges.warm_used;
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
  if (vertex) {
    fragment->key = fs;
    fragment->shader = fs_shader;
    *vertex = {link, slot.position, fragment->tail.varyings, std::move(tail_text), vs_shader};
  }
  return link;
}

namespace {

bool PrepareDraw(const PicaState& state, const ProgramSlot& slot,
                 DrawPlan& plan, uint32_t fog) {
  if (state.immediate) {
    return true;
  }
  const auto& position = *slot.position;
  if (position.valid) plan.position = &position;
  if (const auto* variant = slot.variant;
      variant && variant->has_clip_rows && slot.position == &variant->position) {
    if (variant->derived.count) {
      variant->derived.Update(state.uniforms, state.uniform_versions);
    }
    for (int i = 0; i < 4; ++i) {
      const auto row = variant->clip_row[i];
      plan.clip_rows[i] = row < kFloatUniforms
                              ? state.uniforms[row]
                              : variant->derived.rows[row - kFloatUniforms];
    }
  }
  FogPlane plane;
  if ((fog & 7) == 5 || (fog & 7) == 1) {
    gFogTable.Update(state);
    plane = gFogTable.Plane(state.regs);
    plan.skip_fog = plane.clear;
  }
  const bool check_fog = plane.z != 0 && !plane.clear;
  Coverage coverage = Coverage::Visible;
  const auto* c = state.uniforms;
  if (position.valid) {
    Attribute a;
    float lo[3], hi[3];
    bool verified = false;
    const auto classify = [&] {
      FogPlane* const fog_plane = check_fog ? &plane : nullptr;
      const auto small = static_cast<uint32_t>(gCullPx);
      if (!plan.clip_rows[0]) return ClassifyBox(position, c, lo, hi, small, fog_plane);
      float clip[4][4];
      if (!ClipOfRows(plan.clip_rows, lo, hi, clip)) {
        plane.clear = false;
        return Coverage::Visible;
      }
      return ClassifyClip(clip, small, fog_plane);
    };
    if (InputArray(state, position.input, plan.end, &a) && a.data &&
        (a.data += a.stride * plan.first,
         AttributeBounds(a, plan.end - plan.first, false, lo, hi, &verified))) {
      coverage = classify();
      // A stale bound can never justify discarding a draw.
      if ((coverage != Coverage::Visible || (check_fog && plane.clear)) && !verified &&
          AttributeBounds(a, plan.end - plan.first, true, lo, hi, &verified)) {
        coverage = classify();
      }
      if (verified && plane.clear) plan.skip_fog = true;
    }
  }
  return coverage == Coverage::Visible;
}

// A scratch render target like the game's, for the draws that make the driver
// finish a program.
class WarmupTarget {
 public:
  WarmupTarget() {
    target_.fb_width = target_.fb_height = 16;
    AllocateDepth(target_);
    AddImage(target_);
    const uint32_t white[4] = {~0u, ~0u, ~0u, ~0u};
    glGenTextures(1, &texture_);
    for (int unit = 3; unit >= 0; --unit) {
      glActiveTexture(GL_TEXTURE0 + unit);
      glBindTexture(GL_TEXTURE_2D, texture_);
    }
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 2, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, white);
  }

  ~WarmupTarget() {
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDeleteFramebuffers(1, &target_.fbo);
    glDeleteTextures(1, &target_.texture);
    glDeleteTextures(1, &texture_);
    glDeleteRenderbuffers(1, &target_.depth_rb);
  }

  // Draws one empty triangle with the state the program first drew with.
  // Linking alone leaves about 30 ms to that draw on the 808.
  GLenum Draw(const Program& p, const warmup::DrawState& s) {
    // Three vertices of the largest stride for each stream.
    static const uint8_t zeros[warmup::kMaxAttributes][3 * warmup::kMaxStride] = {};
    // The progress screen draws between two calls.
    glBindFramebuffer(GL_FRAMEBUFFER, target_.fbo);
    glViewport(0, 0, 16, 16);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, texture_);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glDisable(GL_SCISSOR_TEST);
    auto enable = [](GLenum what, bool on) { on ? glEnable(what) : glDisable(what); };
    enable(GL_BLEND, s.blend);
    enable(GL_DEPTH_TEST, s.depth_test);
    enable(GL_STENCIL_TEST, s.stencil_test);
    enable(GL_CULL_FACE, s.cull_face);
    if (s.cull_face) glCullFace(s.cull_face);
    glDepthFunc(s.depth_func);
    glDepthMask(s.depth_write);
    glBlendFuncSeparate(s.blend_func[0], s.blend_func[1], s.blend_func[2], s.blend_func[3]);
    glBlendEquationSeparate(s.blend_equation[0], s.blend_equation[1]);
    glColorMask(s.color_mask & 1, s.color_mask >> 1 & 1, s.color_mask >> 2 & 1,
                s.color_mask >> 3 & 1);
    for (int i = 0; i < gMaxAttribs; ++i) {
      const auto& a = s.attributes[i];
      if (a.enabled) {
        glEnableVertexAttribArray(i);
        glVertexAttribPointer(i, a.size, a.type, a.normalized, a.stride,
                              zeros[a.stream] + a.offset);
      } else {
        glDisableVertexAttribArray(i);
      }
    }
    glUseProgram(p.id);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    return glGetError();
  }

 private:
  Target target_;
  GLuint texture_ = 0;
};

}  // namespace

warmup::DrawState CurrentDrawState() {
  warmup::DrawState s{};
  auto get = [](GLenum what) {
    GLint value = 0;
    glGetIntegerv(what, &value);
    return static_cast<uint16_t>(value);
  };
  s.blend_func[0] = get(GL_BLEND_SRC_RGB);
  s.blend_func[1] = get(GL_BLEND_DST_RGB);
  s.blend_func[2] = get(GL_BLEND_SRC_ALPHA);
  s.blend_func[3] = get(GL_BLEND_DST_ALPHA);
  s.blend_equation[0] = get(GL_BLEND_EQUATION_RGB);
  s.blend_equation[1] = get(GL_BLEND_EQUATION_ALPHA);
  s.blend = glIsEnabled(GL_BLEND);
  s.depth_test = glIsEnabled(GL_DEPTH_TEST);
  s.stencil_test = glIsEnabled(GL_STENCIL_TEST);
  s.depth_func = get(GL_DEPTH_FUNC);
  s.cull_face = glIsEnabled(GL_CULL_FACE) ? get(GL_CULL_FACE_MODE) : 0;
  GLboolean mask[4] = {};
  glGetBooleanv(GL_DEPTH_WRITEMASK, mask);
  s.depth_write = mask[0] != 0;
  glGetBooleanv(GL_COLOR_WRITEMASK, mask);
  for (int i = 0; i < 4; ++i) s.color_mask |= (mask[i] ? 1 : 0) << i;
  uint32_t start[warmup::kMaxAttributes] = {}, buffer[warmup::kMaxAttributes] = {};
  for (int i = 0; i < gMaxAttribs; ++i) {
    auto attribute = [&](GLenum what) {
      GLint value = 0;
      glGetVertexAttribiv(i, what, &value);
      return value;
    };
    auto& a = s.attributes[i];
    a.enabled = attribute(GL_VERTEX_ATTRIB_ARRAY_ENABLED) != 0;
    if (!a.enabled) continue;
    a.size = attribute(GL_VERTEX_ATTRIB_ARRAY_SIZE);
    a.type = attribute(GL_VERTEX_ATTRIB_ARRAY_TYPE);
    a.normalized = attribute(GL_VERTEX_ATTRIB_ARRAY_NORMALIZED) != 0;
    a.stride = attribute(GL_VERTEX_ATTRIB_ARRAY_STRIDE);
    buffer[i] = attribute(GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING);
    void* pointer = nullptr;
    glGetVertexAttribPointerv(i, GL_VERTEX_ATTRIB_ARRAY_POINTER, &pointer);
    start[i] = reinterpret_cast<uintptr_t>(pointer);
  }
  warmup::SetStreams(s, start, buffer);
  return s;
}

// Set once a program was drawn since the list was saved.
bool gWarmupStale = false;

namespace {

// Programs that were drawn in a stage, in this session.
std::set<std::pair<uint32_t, const Program*>> gUses;

// The live program of a list entry.
Program* FindWarm(const warmup::Entry& e, bool live) {
  for (auto& p : gLinked) {
    if ((p.id != 0) == live && p.input_mask == e.mask && p.vertex->first == e.vertex &&
        p.fragment->first == e.fragment) {
      return &p;
    }
  }
  return nullptr;
}

// Links a program and draws it once. False if the driver refused.
bool Warm(const warmup::Entry& e, WarmupTarget& target) {
  if (std::popcount(e.mask) > gMaxAttribs) return true;
  Program* p = FindWarm(e, false);
  const bool fresh = !p;
  if (p) {
    if (!Relink(*p, true)) return false;
  } else {
    MakeRoom();
    const auto* vs = Compile(GL_VERTEX_SHADER, std::string(e.vertex), true);
    const auto* fs = vs ? Compile(GL_FRAGMENT_SHADER, std::string(e.fragment), true) : nullptr;
    if (!fs) return false;
    p = &gLinked.emplace_back();
    p->vertex = vs;
    p->fragment = fs;
    p->input_mask = e.mask;
    p->pending = true;
    p->warmed = true;
    p->first_state = e.state;
    if (!Link(*p, true)) {
      gLinked.pop_back();
      return false;
    }
  }
  p->last_use = gDrawClock;
  glGetError();  // not one of the game's
  if (const GLenum error = target.Draw(*p, e.state)) {
    RDebug::Printf(GAME_TAG " gpu warmup draw failed: 0x%04x", error);
    if (fresh) {
      glDeleteProgram(p->id);
      --gLive;
      gLinked.pop_back();
    }
    return false;
  }
  ++gPerfGauges.prewarmed;
  return true;
}

// What is left to do for gStage.
struct StageWork {
  std::vector<const warmup::Entry*> entries;
  size_t next = 0;
  uint64_t start = 0;
  std::unique_ptr<WarmupTarget> target;
} gStageWork;

}  // namespace

ProgramLists PrewarmPrograms(const std::function<bool(unsigned, unsigned)>& progress) {
  ProgramLists lists{};
  lists.stages = LoadStages();
  if (gCollectPrograms) return lists;
  const auto start = PerfNowUs();
  const auto load = [](int err, const warmup::Bytes& bytes,
                       std::string_view build, warmup::List& out) {
    if (!err && !warmup::Decode(warmup::View(bytes), build, out)) err = KErrCorrupt;
    return err ? err : static_cast<int>(out.programs.size());
  };
  lists.shipped = load(warmup::ReadShipped(gKnown.shipped_bytes), gKnown.shipped_bytes,
                       warmup::kShippedBuild, gKnown.shipped);
  lists.learned = load(warmup::Read(gKnown.learned_bytes), gKnown.learned_bytes, GAME_VERSION,
                       gKnown.learned);
  gKnown.Index();
  lists.keys = static_cast<int>(gKnown.keys.size());
  // What is drawn before the player does anything.
  std::vector<const warmup::Entry*> entries;
  for (const uint32_t stage : {uint32_t{0}, GetStages().title, GetStages().demo}) {
    for (const auto* e : warmup::Select(gKnown.learned, gKnown.shipped, stage)) {
      entries.push_back(e);
    }
  }
  // What most courses need, so that entering one takes less.
  for (const auto* e : warmup::SelectCommon(gKnown.shipped, warmup::kCommonStages)) {
    const bool there = std::any_of(entries.begin(), entries.end(), [&](const auto* other) {
      return other->mask == e->mask && other->vertex == e->vertex &&
             other->fragment == e->fragment;
    });
    if (!there) entries.push_back(e);
  }
  if (entries.empty()) return lists;
  {
    WarmupTarget target;
    unsigned done = 0;
    for (const auto* e : entries) {
      if (!progress(done++, entries.size())) break;
      if (!FindWarm(*e, true) && !Warm(*e, target)) break;
    }
    progress(entries.size(), entries.size());
  }
  gGl.Invalidate();
  gPerfGauges.prewarm_ms = (PerfNowUs() - start) / 1000;
  return lists;
}

StageStep PrepareStage() {
  StageStep step;
  auto& work = gStageWork;
  if (const uint32_t stage = RequestedStage(); stage != gStage) {
    gStage = stage;
    work = {};
    gGl.Invalidate();  // that may have deleted the target
    work.start = PerfNowUs();
    for (const auto* e : warmup::Select(gKnown.learned, gKnown.shipped, stage)) {
      // Those that are there count as used, so that they stay.
      if (Program* p = FindWarm(*e, true)) {
        p->last_use = gDrawClock;
      } else {
        work.entries.push_back(e);
      }
    }
    step.entered = true;
    step.programs = static_cast<int>(work.entries.size());
  }
  if (work.next < work.entries.size()) {
    if (!work.target) work.target = std::make_unique<WarmupTarget>();
    const auto& e = *work.entries[work.next++];
    // A draw may have been faster.
    if (!FindWarm(e, true) && !Warm(e, *work.target)) work.next = work.entries.size();
    step.busy = work.next < work.entries.size();
    if (!step.busy) {
      step.done = true;
      step.ms = static_cast<int>((PerfNowUs() - work.start) / 1000);
      work = {};
    }
    gGl.Invalidate();
  }
  return step;
}

void RecordStage(Program& p) {
  p.stage = gStage;
  if (gUses.emplace(gStage, &p).second) gWarmupStale = true;
}

void ReportFirstDraw(Program& p) {
  const uint64_t start = PerfDetailed() ? PerfNowUs() : 0;
  const GLenum error = glGetError();  // waits for the draw
  if (start) {
    auto& acc = PerfAccum();
    (p.warmed ? acc.warm_check_us : acc.first_check_us) += PerfNowUs() - start;
  }
  p.failed = error != 0;
  if (!p.warmed) p.first_state = CurrentDrawState();
  gWarmupStale = true;
  if (!error) return;
  RDebug::Printf(GAME_TAG " gpu first draw of program %u failed: 0x%04x", p.number, error);
  char name[40];
  for (const Shader* shader : {p.vertex, p.fragment}) {
    std::snprintf(name, sizeof(name), "draw%04x_%u.%s", error, p.number,
                  shader == p.vertex ? "vert" : "frag");
    DumpShader(name, shader->first);
  }
}

void SaveProgramWarmup() {
  if (!gWarmupStale) return;
  warmup::List list, older;
  list.generator = CTR_GENERATOR;
  std::unordered_map<const Program*, uint32_t> places;
  for (const auto& p : gLinked) {
    if (p.drawn && !p.failed) {
      places.emplace(&p, list.programs.size());
      list.programs.push_back({p.vertex->first, p.fragment->first, p.input_mask, p.first_state});
    }
  }
  for (const auto& [key, p] : gPrograms) {
    const auto place = places.find(p);
    if (place == places.end()) continue;
    warmup::Key k{.key = key, .derived = p->constants.derived, .program = place->second,
                  .light_plan = p->light_plan.bits, .dynamic_reads = p->vs_dyn_reads,
                  .constant_count = p->constants.count};
    std::copy(std::begin(p->constants.source), std::end(p->constants.source), k.constants);
    list.keys.push_back(k);
  }
  for (const auto& [stage, p] : gUses) {
    const auto place = places.find(p);
    if (place != places.end()) list.uses.push_back({stage, place->second});
  }
  for (const auto& [key, varyings] : gMaterialVaryings) list.materials.push_back({key, varyings, 0});
  // Programs of places not visited this time stay in the cache.
  warmup::Bytes previous, bytes;
  if (gCollectPrograms || warmup::Read(previous) ||
      !warmup::Decode(warmup::View(previous), GAME_VERSION, older)) {
    older = {};
  }
  const auto n = warmup::Encode(list, older, GAME_VERSION, bytes,
                                warmup::kMaxPrograms, warmup::kMaxBytes);
  if (!n) {
    return;
  }
  const int err = warmup::Write(bytes);
  if (!err) gWarmupStale = false;
  RDebug::Printf(GAME_TAG " gpu save %u warmup programs %u bytes rc %d", n,
                 static_cast<unsigned>(bytes.size()), err);
}

}  // namespace ctr::gpu
