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
#include "gpu/fog_table.h"
#include "gpu/geometry.h"
#include "gpu/index_clusters.h"
#include "gpu/lighting.h"
#include "gpu/pica_regs.h"
#include "gpu/position_bound.h"
#include "gpu/program_warmup.h"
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

// One color image of a target. All images of a target share its depth buffer.
struct TargetImage {
  GLuint fbo = 0;
  GLuint texture = 0;
};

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
  bool cleared = false;  // depth was cleared and nothing drawn since
  // Both screens are rendered into one color buffer in turn, so an image that
  // a display buffer shows is replaced before the next picture is drawn.
  std::vector<TargetImage> images;
  bool shown = false;  // a display buffer shows the current image
  GLuint fbo = 0;      // current image
  GLuint texture = 0;
  GLuint depth_rb = 0;
};

inline constexpr GLint kFogUnit = 3;

extern FogTable gFogTable;

using ShaderCache = std::unordered_map<std::string, GLuint>;

using Shader = ShaderCache::value_type;

struct ProgramDesc {
  VertexConstants constants;
  const DerivedRows* derived = nullptr;
  uint32_t number = 0;
  uint64_t key = 0;
  uint32_t vs_bytes = 0, fs_bytes = 0, vs_dyn_reads = 0;
  uint32_t input_mask = 0, output_mask = 0;
  uint32_t fixed_mask = 0;  // inputs passed as uniforms
  LightPlan light_plan;
  GLint c_count = kFloatUniforms;
};

struct Program : ProgramDesc {
  const Shader* vertex = nullptr;
  const Shader* fragment = nullptr;
  bool pending = false;
  bool warmed = false;   // drawn once ahead of its use
  uint32_t last_use = 0;  // gDrawClock
  uint32_t stage = ~0u;   // where it was drawn last
  bool drawn = false;
  bool failed = false;  // its first draw gave a GL error
  warmup::DrawState first_state{};
  bool uses_palette = false;
  ConstantReads reads;
  bool rows_addressable = false;  // the driver knows the locations of c[n]
  ConstantUpload upload;
  GLint row_locations[kFloatUniforms] = {};  // Encoded as location + 2.
  bool misc_valid = false;
  GLuint id = 0;
  GLint c = -1, depth = -1, constant = -1, buffer_color = -1,
        alpha_ref = -1, border = -1, fog_sampler = -1;
  GLint constant_count = 6, border_count = 3;
  GLint tex[3] = {-1, -1, -1};
  GLint fog_color = -1, lights = -1, gas = -1;
  // Lighting per vertex (lighting.h): position, ambient, diffuse and two
  // specular colors, then the tables.
  static constexpr int kLightVectors = 5;
  GLint light_location[kLightVectors] = {-1, -1, -1, -1, -1};
  GLint lut_locations[3] = {-1, -1, -1}, lut_base = -1;
  GLint fog_table = -1, fog_base = -1;
  bool light_valid = false, lut_valid = false;
  uint32_t light_generation = 0, light_order = 0, light_scale = 0;
  uint32_t lut_versions[3] = {}, lut_scale = 0, fog_version = 0;
  uint64_t lut_key = 0;
  float light_vectors[kLightVectors][3] = {};
  int location
      [16];  // GL attribute location of each input register, -1 if unused
  GLint fixed_location[16] = {};  // uniform for a fixed input, encoded as + 2
  float fixed_value[16][4] = {};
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
extern uint32_t gDrawClock;  // draws so far
extern uint32_t gStage;      // id of the stage being drawn, see stages.h
void RecordStage(Program& p);  // the first draw of `p` in this stage

extern GlStateCache gGl;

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
  bool skip_fog = false;
  const PositionSlice* position = nullptr;
  const float* clip_rows[4] = {};  // null when only the slice is known
};

// What a held draw does to the depth buffer; see HeldDraws.
enum class DepthUse { kNormal, kTestOnly, kFarthest, kWriteOnly };

extern DepthUse gDepthUse;

struct ElementBuffer : IndexSnapshot {
  GLuint id = 0;
  Validation validation;
  bool eligible = false;
  uint32_t buffered_frame = 0;
  IndexClusters clusters;
  uint32_t cluster_source = 0;  // serial of the vertex buffer it was built from
  uint32_t cluster_builds = 0;
  bool ordered = false;  // some draw depends on the order: never regroup
};

extern int gCullPx;

// render_target.cpp

// Keep the hidden bottom screen's last complete image for layout changes.
bool KeepHiddenBottom(const Target& t);
void AllocateDepth(Target& t);
// Creates a color image and makes it current.
void AddImage(Target& t);
// Leaves the shown image to its display buffers and continues on another one,
// with the same content if `keep`.
void ReplaceShownImage(Target& t, bool keep);
Target& GetTarget(const uint32_t* regs);

// program_cache.cpp

void RecordProgramInfo(const ProgramDesc& p);
Program* GetProgram(const PicaState& state, DrawPlan& plan);
// The 808 links some programs and then fails to draw them, which only shows as
// missing geometry. Leaves their source in the shader folder and goes on, so
// that one session finds all of them.
void ReportFirstDraw(Program& p);

// uniforms.cpp

void Rgba(uint32_t v, GLfloat* out);
void SetUniforms(Program& p, const PicaState& state, const DrawPlan& plan);
void BindLights(const PicaState& state);
void SetFastLight(Program& p, const PicaState& state);
// The fog factor over depth for the vertex shader.
void SetFog(Program& p, const PicaState& state);
// The colors of gas over density.
void BindFog(const PicaState& state);

// fixed_function.cpp

// Blending off and logic op NOOP: only the depth or stencil buffer changes.
bool LeavesColor(const uint32_t* regs);
// The 808 has no stencil buffer to render with. The game clears it to zero
// and only shadow volumes change it, so tests go by that value: volumes leave
// no mark and the quads darkening what they mark are not drawn.
bool FailsClearedStencil(const uint32_t* regs);
void SetFixedFunction(const uint32_t* regs, const Target& target);
// The order of triangles is free where each pixel keeps the nearest one.
bool OrderIndependent(const uint32_t* regs);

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
int BoneRows(const PicaState& state, uint32_t end);
bool SetAttributes(const PicaState& state, Program& p,
                   uint32_t vertex_end, Attribute* inputs = nullptr,
                   int position = -1);
// Ends a frame: drops the buffers that no draw has used for a while.
void EvictBuffers();
void AddBufferCacheSize(GlFailureInfo& info);
// Notes an index range drawn from vertex buffers, so that an element buffer
// can take over once it comes again unchanged.
void TrackElements(ElementBuffer* tracked, bool buffered, const uint8_t* indices, uint32_t count,
                   bool shorts, uint32_t max);
// Binds the element buffer of a draw, filling it first if needed. Returns the
// number of index ranges left after culling.
uint32_t BindClusters(ElementBuffer& entry, const PicaState& state, const DrawPlan& plan,
                      bool triangles, IndexClusters::Range* ranges);

}  // namespace ctr::gpu
