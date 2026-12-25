// Uniforms, light tables and fog of a draw.

#include "gpu/renderer_internal.h"

#include <algorithm>

#include "gpu/lookup.h"
#include "gpu/perf_stats.h"
#include "gpu/stall_trace.h"
#include "runtime.h"

namespace oot3d::gpu {

FogTable gFogTable;

void Rgba(uint32_t v, GLfloat* out) {
  for (int i = 0; i < 4; ++i) {
    out[i] = Bits(v, 8 * i, 8) / 255.0f;
  }
}

namespace {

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

}  // namespace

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

}  // namespace oot3d::gpu
