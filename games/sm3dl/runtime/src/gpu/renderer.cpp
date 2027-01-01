// PICA draw calls on GLES2. The parts are in render_target, program_cache,
// uniforms, fixed_function and vertex_streams.

#include "game.h"
#include "gpu/renderer_internal.h"

#include <memory>
#include <utility>

#include "gpu/gpu.h"
#include "gpu/perf_stats.h"
#include "runtime.h"

namespace ctr::gpu {

GlAbortFn gAbortHandler = nullptr;

namespace {

uint32_t gTotalDraws = 0;

}  // namespace

GlFailureInfo gLastInfo{};

GLint gMaxAttribs = 8;

DepthUse gDepthUse = DepthUse::kNormal;

int gCullPx = 0;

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
  EvictBuffers();
}

int MaxVertexAttribs() { return gMaxAttribs; }

void SetGlAbortHandler(GlAbortFn handler) { gAbortHandler = handler; }

GlFailureInfo LastGlFailureInfo() {
  GlFailureInfo info = gLastInfo;
  AddBufferCacheSize(info);
  TextureCacheSize(&info.texture_count, &info.texture_bytes);
  return info;
}

void InitRenderer() {
  gGl.Invalidate();
  const char* extensions = reinterpret_cast<const char*>(glGetString(GL_EXTENSIONS));
  gHasPackedDepthStencil = extensions && std::strstr(extensions, "GL_OES_packed_depth_stencil");
  RDebug::Printf(GAME_TAG " gpu renderer: %s / packed depth-stencil %d",
                 reinterpret_cast<const char*>(glGetString(GL_RENDERER)),
                 gHasPackedDepthStencil);
  glGetIntegerv(GL_MAX_VERTEX_ATTRIBS, &gMaxAttribs);
  if (gMaxAttribs < 8) {
    Fatal("fewer than 8 vertex attributes", gMaxAttribs);
  }
  if (gMaxAttribs > 16) {
    gMaxAttribs = 16;
  }
  if (gCollectPrograms) {
    gHasPackedDepthStencil = false;
    gMaxAttribs = 8;
  }
}

void ConfigureCull(int pixels) {
  gCullPx = pixels > 0 ? pixels : 0;
  gPerfGauges.cull_px = static_cast<uint32_t>(gCullPx);
}

namespace {

void DrawNow(const PicaState& state, bool indexed) {
  const uint32_t* regs = state.regs;
  Target& target = GetTarget(regs);
  if (target.shown) {
    ReplaceShownImage(target, true);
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
  const uint32_t count =
      state.immediate ? state.immediate_vertices : regs[kRegNumVertices];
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
  const uint32_t first =
      indexed || state.immediate ? 0 : regs[kRegVertexOffset];
  DrawPlan plan{indices, count, first, indexed ? max + 1 : first + count,
                shorts};
  Program* program = GetProgram(state, plan);
  if (!program) {
    return;
  }
  Program& p = *program;
  p.last_use = ++gDrawClock;
  if (p.stage != gStage) RecordStage(p);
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
  if (p.light_plan.bits) {
    SetFastLight(p, state);
  } else if (p.lights >= 0) {
    BindLights(state);
  }
  if (p.fog_sampler >= 0) BindFog(state);
  if (p.fog_table >= 0) SetFog(p, state);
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
    if (!p.drawn) glGetError();  // so that ReportFirstDraw sees only its own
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
      ReportFirstDraw(p);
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
                      plan.position ? plan.position->input : -1);
    TrackElements(tracked, buffered, indices, count, shorts, max);
    // Avoid mixed client arrays and element buffers on the handset driver.
    const bool use_elements = buffered && stable;
    const GLenum type = shorts ? GL_UNSIGNED_SHORT : GL_UNSIGNED_BYTE;
    IndexClusters::Range ranges[IndexClusters::kMaxRanges] = {{0, count}};
    uint32_t parts = 1;
    if (use_elements) {
      parts = BindClusters(*stable, state, plan, kModes[topology] == GL_TRIANGLES, ranges);
    } else {
      gGl.BindElements(0);
    }
    if (perf) {
      uint32_t left = 0;
      for (uint32_t i = 0; i < parts; ++i) left += ranges[i].count;
      PerfAccum().verts -= count - left;
    }
    if (parts) {
      submit([&] {
        for (uint32_t i = 0; i < parts; ++i) {
          const uint32_t offset = ranges[i].first * (shorts ? 2 : 1);
          glDrawElements(kModes[topology], ranges[i].count, type,
                         use_elements ? reinterpret_cast<const void*>(offset)
                                      : indices);
        }
      });
    }
    if (use_elements) gGl.BindElements(0);
  } else {
    gLastInfo.max_index = first + count;
    if (expanded) {
      return geometry(first + count, nullptr, false, first);
    }
    SetAttributes(state, p, first + count);
    submit([&] { glDrawArrays(kModes[topology], first, count); });
  }
}

// Draws held back until the opaque surfaces after them are in the depth buffer.
// The game paints the sky and its clouds first, over the whole screen, and then
// covers most of that.
class HeldDraws {
 public:
  // True if the draw was taken, to be drawn at Flush.
  bool Take(const PicaState& state, bool indexed, Target& target) {
    const uint32_t* regs = state.regs;
    const uint32_t color = regs[kRegColorBufferLoc];
    if (count_ && color != color_) Flush();
    const uint32_t mask = regs[kRegDepthColorMask];
    const bool tested = (mask & 1) && Bits(mask, 4, 3) == 4;  // less
    const bool stencil = gHasPackedDepthStencil && (regs[kRegStencilTest] & 1);
    const bool colored = (regs[kRegColorBufferWrite] & 15) && Bits(mask, 8, 4) == 15;
    const bool simple = tested && colored && !stencil && !state.immediate &&
                        (regs[kRegGeostageConfig] & 3) != 2 && !LeavesColor(regs) &&
                        (regs[kRegTexEnvUpdateBuffer] & 7) != 7;
    const bool opaque = simple && OrderIndependent(regs);
    const bool first = target.cleared;
    target.cleared = false;
    if (!simple) {
      Flush();
      return false;
    }
    if (opaque && !first) {
      // Solid surfaces come in any order; they are what the others wait for.
      behind_ = false;
      return false;
    }
    if (first) {
      if (!opaque) return false;
      behind_ = true;
    } else if (!count_) {
      return false;
    }
    if (count_ == kMax) {
      Flush();
      return false;
    }
    color_ = color;
    Held& held = held_[count_++];
    if (!held.state) held.state = std::make_unique<PicaState>();
    held.indexed = indexed;
    held.behind = behind_ && !(mask & 0x1000);
    Copy(state, held.state.get());
    return true;
  }

  void Flush() {
    const uint32_t count = std::exchange(count_, 0);
    behind_ = false;
    if (!count) return;
    // What came right after the sky was hidden by anything drawn later, however
    // far away. Its depth of one passes only where nothing else was drawn, which
    // takes a sky that leaves its own depth out until then.
    uint32_t backdrop = 1;
    while (backdrop < count && held_[backdrop].behind) ++backdrop;
    if (backdrop > 1) {
      gDepthUse = DepthUse::kTestOnly;
      DrawNow(*held_[0].state, held_[0].indexed);
      gDepthUse = DepthUse::kFarthest;
      glDepthRangef(1, 1);
      for (uint32_t i = 1; i < backdrop; ++i) DrawNow(*held_[i].state, held_[i].indexed);
      glDepthRangef(0, 1);
      gDepthUse = DepthUse::kWriteOnly;
      DrawNow(*held_[0].state, held_[0].indexed);
      gDepthUse = DepthUse::kNormal;
    } else {
      backdrop = 0;
    }
    for (uint32_t i = backdrop; i < count; ++i) DrawNow(*held_[i].state, held_[i].indexed);
  }

 private:
  static constexpr uint32_t kMax = 12;

  struct Held {
    std::unique_ptr<PicaState> state;
    bool indexed, behind;
  };

  // Everything a draw without geometry shader or gas reads. The same draws are
  // held every frame, so the big tables are mostly there already.
  static void Copy(const PicaState& from, PicaState* to) {
    if (std::memcmp(from.code_hash, to->code_hash, sizeof(from.code_hash)) ||
        !to->code_generation) {
      std::memcpy(to->code, from.code, sizeof(from.code));
      std::memcpy(to->swizzle, from.swizzle, sizeof(from.swizzle));
    }
    to->code_hash[0] = from.code_hash[0], to->code_hash[1] = from.code_hash[1];
    to->code_generation = from.code_generation;
    if (from.regs[kRegLightingEnable0] & 1) {
      for (uint32_t t = 0; t < 24; ++t) {
        const uint64_t* hash = from.light_hash[t];
        if (to->light_rows[t] == from.light_rows[t] && to->light_generation) continue;
        if (!hash[0] || !hash[1] || std::memcmp(hash, to->light_hash[t], 16)) {
          LoadLightTable(t);
          std::memcpy(to->lighting_lut[t], from.lighting_lut[t], sizeof(from.lighting_lut[t]));
        }
        std::memcpy(to->light_hash[t], hash, 16);
        to->light_rows[t] = from.light_rows[t];
      }
      to->light_generation = from.light_generation;
    }
    std::memcpy(to->regs, from.regs, sizeof(from.regs));
    std::memcpy(to->uniforms, from.uniforms, sizeof(from.uniforms));
    std::memcpy(to->uniform_versions, from.uniform_versions, sizeof(from.uniform_versions));
    std::memcpy(to->fixed, from.fixed, sizeof(from.fixed));
    if (to->fog_generation != from.fog_generation) {
      std::memcpy(to->fog_lut, from.fog_lut, sizeof(from.fog_lut));
    }
    to->immediate = nullptr;
    to->light_reg_generation = from.light_reg_generation;
    to->uniform_generation = from.uniform_generation;
    to->static_uniform_generation = from.static_uniform_generation;
    to->fog_generation = from.fog_generation;
  }

  Held held_[kMax];
  uint32_t count_ = 0, color_ = 0;
  bool behind_ = false;  // no solid surface since the sky
};

HeldDraws gHeld;

}  // namespace

void Draw(const PicaState& state, bool indexed) {
  Target& target = GetTarget(state.regs);
  const uint32_t* regs = state.regs;
  if (KeepHiddenBottom(target) || FailsClearedStencil(regs) ||
      (!gHasPackedDepthStencil && LeavesColor(regs) &&
       !(regs[kRegDepthColorMask] & 0x1000))) {
    return;
  }
  if (!gHeld.Take(state, indexed, target)) DrawNow(state, indexed);
}

void FinishDraws() { gHeld.Flush(); }

}  // namespace ctr::gpu
