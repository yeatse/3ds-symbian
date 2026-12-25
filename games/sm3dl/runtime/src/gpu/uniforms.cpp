// Uniforms, light tables and fog of a draw.

#include "gpu/renderer_internal.h"

#include <algorithm>
#include <cmath>

#include "gpu/lookup.h"
#include "gpu/perf_stats.h"
#include "gpu/tev_shader_gen.h"
#include "gpu/texture_hash.h"

namespace sm3dl::gpu {

FogTable gFogTable;

void Rgba(uint32_t v, GLfloat* out) {
  for (int i = 0; i < 4; ++i) {
    out[i] = Bits(v, 8 * i, 8) / 255.0f;
  }
}

namespace {

// Location of c[*row]; falls back to row zero when the lookup fails.
GLint RowLocation(Program& p, GLint* row) {
  if (*row == 0) return p.c;
  GLint& encoded = p.row_locations[*row];
  if (!encoded) {
    const std::string text = "c[" + std::to_string(*row) + "]";
    encoded = glGetUniformLocation(p.id, text.c_str()) + 2;
  }
  if (encoded > 1) return encoded - 2;
  *row = 0;
  return p.c;
}

}  // namespace

void SetUniforms(Program& p, const PicaState& state, const DrawPlan& plan) {
  const uint32_t* regs = state.regs;
  const uint32_t c_gen = p.uses_palette ? state.uniform_generation
                                         : state.static_uniform_generation;
  if (p.c >= 0) {
    const int bones = p.reads.palette >= 0 ? BoneRows(state, plan.end) : 0;
    const auto send = [&](GLint first, GLint end) {
      const GLint location = RowLocation(p, &first);
      glUniform4fv(location, end - first, &p.upload.packed[first][0]);
      if (PerfDetailed()) {
        ++PerfAccum().const_calls;
        PerfAccum().const_rows += end - first;
      }
    };
    GLint whole = 0;  // rows for one call from the first on
    p.upload.Update(state, p.constants, p.reads, c_gen, bones, p.derived,
                    [&](GLint first, GLint end) {
                      if (p.rows_addressable) {
                        send(first, end);
                      } else {
                        whole = end;
                      }
                    });
    if (whole) send(0, whole);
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
    const uint32_t aref = Bits(regs[kRegAlphaTest], 4, 12);  // function and value
    if (first || p.cached_alpha_ref_val != aref) {
      p.cached_alpha_ref_val = aref;
      glUniform1f(p.alpha_ref, AlphaReference(aref & 7, aref >> 4));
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
      LoadLightTable(j);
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

namespace {

// The lookup tables of the lights as splines, by content: materials take turns
// loading the hardware tables.
struct LutSplines {
  Spline table[3];
};

std::unordered_map<uint64_t, LutSplines> gLutSplines;

constexpr uint32_t kLutTables[] = {0, 1, 3};

uint64_t LutKey(const PicaState& state, LightPlan plan) {
  static uint64_t hashes[24];
  static uint32_t versions[24];
  static bool hashed[24];
  const uint32_t scale = state.regs[kRegLightScale];
  uint64_t key = 0x9E3779B97F4A7C15ull ^ plan.bits >> LightPlan::kArguments;
  for (unsigned i = 0; i < 3; ++i) {
    if (!plan.Arg(i)) continue;
    const uint32_t table = kLutTables[i];
    const uint64_t* halves = state.light_hash[table];
    uint64_t hash = (halves[0] ^ halves[1] >> 29) * 0x9E3779B97F4A7C15ull ^ halves[1];
    if (!halves[0] || !halves[1]) {  // written word by word
      if (!hashed[table] || versions[table] != state.light_rows[table]) {
        hashed[table] = true;
        versions[table] = state.light_rows[table];
        hashes[table] = FastHash(reinterpret_cast<const uint8_t*>(state.lighting_lut[table]),
                                 sizeof(state.lighting_lut[table]));
      }
      hash = hashes[table];
    }
    key = (key ^ hash) * 0xD6E8FEB86659FD93ull;
    key ^= key >> 32;
  }
  // Only the alpha table has its scale in the spline; see SetFastLight.
  if (plan.Arg(2)) key = (key ^ ((scale >> 12) & 7)) * 0xD6E8FEB86659FD93ull;
  return key;
}

const LutSplines& SplinesOf(const PicaState& state, LightPlan plan, uint64_t key) {
  if (gLutSplines.size() >= 1024) gLutSplines.clear();  // animated tables
  const auto [it, created] = gLutSplines.try_emplace(key);
  if (!created) return it->second;
  for (unsigned i = 0; i < 3; ++i) {
    if (!plan.Arg(i)) continue;
    const uint32_t table = kLutTables[i];
    LoadLightTable(table);
    const bool is_signed = plan.Signed(i);
    const float scale = i == 2 ? LightScale(state.regs[kRegLightScale], 3) : 1;
    float y[256];
    for (int x = 0; x < 256; ++x) {
      const float at = x / 255.f;
      y[x] = std::clamp(
          LightLut(state.lighting_lut[table], is_signed ? 2 * at - 1 : at, is_signed) * scale,
          0.f, 1.f);
    }
    it->second.table[i] =
        is_signed ? FitSpline(y, 256, -1, 2 / 255.f) : FitSpline(y, 256, 0, 1 / 255.f);
  }
  return it->second;
}

}  // namespace

void SetFastLight(Program& p, const PicaState& state) {
  const uint32_t* regs = state.regs;
  const LightPlan plan = p.light_plan;
  const uint32_t order = regs[kRegLightOrder], scale = regs[kRegLightScale];
  if (!p.light_valid || p.light_generation != state.light_reg_generation ||
      p.light_order != order || p.light_scale != scale) {
    p.light_generation = state.light_reg_generation;
    p.light_order = order;
    p.light_scale = scale;
    const uint32_t* light = regs + kRegLight0 + 16 * (order & 7);
    float next[Program::kLightVectors][3];
    float* at = next[0];
    at[0] = Half(light[4]), at[1] = Half(light[4] >> 16), at[2] = Half(light[5]);
    if (plan.Has(LightPlan::kDirectional)) {
      const float square = at[0] * at[0] + at[1] * at[1] + at[2] * at[2];
      const float scale = 1 / std::sqrt(std::max(square, 0.0001f));
      for (int i = 0; i < 3; ++i) at[i] *= scale;
    }
    for (int i = 0; i < 3; ++i) {
      const auto channel = [&](uint32_t word) {
        return ((word >> (20 - 10 * i)) & 255) / 255.f;
      };
      next[1][i] = channel(regs[kRegLightAmbient]) + channel(light[3]);
      next[2][i] = channel(light[2]);
      next[3][i] = channel(light[0]) * (plan.Arg(0) ? LightScale(scale, 0) : 1);
      next[4][i] = channel(light[1]) * (plan.Arg(1) ? LightScale(scale, 1) : 1);
    }
    for (int i = 0; i < Program::kLightVectors; ++i) {
      if (p.light_location[i] < 0 ||
          (p.light_valid && !std::memcmp(p.light_vectors[i], next[i], sizeof(next[i])))) {
        continue;
      }
      std::memcpy(p.light_vectors[i], next[i], sizeof(next[i]));
      glUniform3fv(p.light_location[i], 1, next[i]);
    }
    p.light_valid = true;
  }
  if (!(plan.Arg(0) | plan.Arg(1) | plan.Arg(2))) return;
  const uint32_t versions[3] = {state.light_rows[0], state.light_rows[1],
                                state.light_rows[3]};
  if (p.lut_valid && p.lut_scale == scale &&
      !std::memcmp(versions, p.lut_versions, sizeof(versions))) {
    return;
  }
  const uint64_t key = LutKey(state, plan);
  if (!p.lut_valid || key != p.lut_key) {
    const LutSplines& splines = SplinesOf(state, plan, key);
    float base[3];
    for (int i = 0; i < 3; ++i) {
      base[i] = splines.table[i].base;
      if (p.lut_locations[i] >= 0) glUniform4fv(p.lut_locations[i], 3, splines.table[i].scale);
    }
    if (p.lut_base >= 0) glUniform3fv(p.lut_base, 1, base);
  }
  p.lut_valid = true;
  p.lut_key = key;
  p.lut_scale = scale;
  std::memcpy(p.lut_versions, versions, sizeof(versions));
}

void SetFog(Program& p, const PicaState& state) {
  static uint32_t version = 0;
  static uint8_t last[kFogTexels];
  static Spline spline;
  gFogTable.Update(state);
  if (!version || std::memcmp(last, gFogTable.factors, sizeof(last))) {
    std::memcpy(last, gFogTable.factors, sizeof(last));
    ++version;
    float y[kFogTexels];
    for (unsigned i = 0; i < kFogTexels; ++i) y[i] = last[i] / 255.f;
    spline = FitSpline(y, kFogTexels, 0.5f / kFogTexels, 1.f / kFogTexels);
  }
  if (p.fog_version == version) return;
  p.fog_version = version;
  glUniform4fv(p.fog_table, 3, spline.scale);
  glUniform1f(p.fog_base, spline.base);
}

void BindFog(const PicaState& state) {
  static GLuint texture = 0;
  static uint32_t generation = 0;
  if (!texture) {
    glGenTextures(1, &texture);
    gGl.BindTexture(kFogUnit, false, texture);
    gGl.ActiveTexture(kFogUnit);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    generation = state.gas_generation - 1;
  } else {
    gGl.BindTexture(kFogUnit, false, texture);
  }
  if (generation == state.gas_generation) return;
  generation = state.gas_generation;
  uint8_t table[256 * 4];
  for (int i = 0; i < 256; ++i) {
    GasColor(table + 4 * i, state.gas_lut, i);
  }
  gGl.ActiveTexture(kFogUnit);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 256, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, table);
}

}  // namespace sm3dl::gpu
