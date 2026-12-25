// PICA draw calls on GLES2. The parts are in render_target, program_cache,
// uniforms, fixed_function and vertex_streams.

#include "game.h"
#include "gpu/renderer_internal.h"

#include <GLES2/gl2ext.h>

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

int gCullPx = 0;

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
  RDebug::Printf(GAME_TAG " gpu renderer: %s / packed depth-stencil %d / etc1 %d",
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
    TrackElements(tracked, buffered, indices, count, shorts, max);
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

}  // namespace ctr::gpu
