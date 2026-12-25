// Shared by the parts of the renderer. Everything here runs on the render thread.
#pragma once

#include <cstdint>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

#include <e32debug.h>

#include "game.h"
#include "gpu/constant_upload.h"
#include "gpu/dirty_pages.h"
#include "gpu/draw_specialization.h"
#include "gpu/geometry.h"
#include "gpu/pica_regs.h"
#include "gpu/renderer.h"
#include "gpu/vertex_cache.h"
#include "gpu/vshader_trans.h"

namespace ctr::gpu {

using std::uint32_t;

inline uint32_t Bits(uint32_t v, uint32_t pos, uint32_t len) {
  return (v >> pos) & ((1u << len) - 1);
}

inline void LogOnce(bool* logged, const char* what, uint32_t value) {
  if (!*logged) {
    *logged = true;
    RDebug::Printf(GAME_TAG " gpu %s 0x%x", what, value);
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

inline constexpr GLint kFogUnit = 3;

extern FogTable gFogTable;

using ShaderCache = std::unordered_map<std::string, GLuint>;

using Shader = ShaderCache::value_type;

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

extern std::vector<Target> gTargets;

extern std::unordered_map<uint64_t, Program*> gPrograms;

extern GlStateCache gGl;

extern bool gBottomVisible;

extern uint32_t gProgramOrdinal;

extern GlAbortFn gAbortHandler;

extern GlFailureInfo gLastInfo;

extern bool gHasPackedDepthStencil;

extern GLint gMaxAttribs;

inline uint64_t Fnv(const void* data, size_t size, uint64_t h = 1469598103934665603ull) {
  const auto* p = static_cast<const uint8_t*>(data);
  for (size_t i = 0; i < size; ++i) {
    h = (h ^ p[i]) * 1099511628211ull;
  }
  return h;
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

struct ElementBuffer : IndexSnapshot {
  GLuint id = 0;
  Validation validation;
  bool eligible = false;
  uint32_t buffered_frame = 0;
};

extern int gCullPx;

// render_target.cpp

// Keep the hidden bottom screen's last complete image for layout changes.
bool KeepHiddenBottom(const Target& t);
Target& GetTarget(const uint32_t* regs);

// program_cache.cpp

void RecordProgramInfo(const ProgramDesc& p);
Program* GetProgram(const PicaState& state, DrawPlan& plan);

// uniforms.cpp

void Rgba(uint32_t v, GLfloat* out);
void SetUniforms(Program& p, const PicaState& state, const DrawPlan& plan);
void BindLights(const PicaState& state);
// Fog LUT entry: bits 0-12 signed difference, 13-23 value, both / 2047.
void BindFog(const PicaState& state);

// fixed_function.cpp

void SetFixedFunction(const uint32_t* regs, const Target& target);

// vertex_streams.cpp

uint32_t IndexLimit(const uint8_t* data, uint32_t count, bool shorts,
                    ElementBuffer** stable, ElementBuffer** tracked);
// Returns false when the attribute has no array or carries its own w.
// A box reused without re-reading guest memory is current unless a write was
// never flushed; *verified says whether that was ruled out as well, which a
// skipped draw needs (a visible one is checked by the vertex cache).
bool AttributeBounds(const Attribute& a, uint32_t vertices, bool reread,
                     float lo[3], float hi[3], bool* verified);
// The array feeding input register `reg`, as SetAttributes would find it;
// false for a fixed attribute or none.
bool InputArray(const PicaState& state, uint32_t reg, uint32_t vertex_end,
                Attribute* out);
void PrepareSkin(const PicaState& state, DrawPlan& plan, SkinDecisions& skin);
// Binds every vertex attribute for vertices [0, vertex_end), or fills `inputs`
// for the geometry stage. True when every array comes from a vertex buffer.
bool SetAttributes(const PicaState& state, const Program& p,
                   uint32_t vertex_end, Attribute* inputs = nullptr,
                   const SkinBatch* blend = nullptr);
// Ends a frame: drops the buffers that no draw has used for a while.
void EvictBuffers();
void AddBufferCacheSize(GlFailureInfo& info);
// Notes an index range drawn from vertex buffers, so that an element buffer
// can take over once it comes again unchanged.
void TrackElements(ElementBuffer* tracked, bool buffered, const uint8_t* indices, uint32_t count,
                   bool shorts, uint32_t max);

}  // namespace ctr::gpu
