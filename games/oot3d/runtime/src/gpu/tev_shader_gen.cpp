// TEV fragment shader generation. Stage semantics follow 3dbrew's
// GPU/Internal Registers; Previous starts as zero, as in Citra/Azahar.

#include "game.h"
#include "gpu/tev_shader_gen.h"

#include <cstring>

#include <e32debug.h>

#include "gpu/pica_regs.h"
#include "gpu/vshader_trans.h"
#include "runtime.h"

namespace ctr::gpu {

namespace {

using std::string;
using std::uint32_t;

constexpr uint32_t kStageBase[6] = {0xC0, 0xC8, 0xD0, 0xD8, 0xF0, 0xF8};

enum Source : uint32_t {
  kPrimaryColor = 0,
  kPrimaryFragment = 1,
  kSecondaryFragment = 2,
  kTexture0 = 3,
  kTexture1 = 4,
  kTexture2 = 5,
  kTexture3 = 6,
  kPreviousBuffer = 0xD,
  kConstant = 0xE,
  kPrevious = 0xF,
};

uint32_t Bits(uint32_t v, uint32_t pos, uint32_t len) {
  return (v >> pos) & ((1u << len) - 1);
}

string Num(uint32_t v) { return std::to_string(v); }

uint32_t Arity(uint32_t op) {
  static constexpr uint8_t kInputs[] = {1, 2, 2, 2, 3, 2, 2, 2, 3, 3};
  if (op >= sizeof(kInputs)) {
    Fatal("unknown TEV operation", op);
  }
  return kInputs[op];
}

// Unused operand slots in a canonical key contain Previous.
uint32_t Sources(const FragmentKey& key) {
  uint32_t mask = 0;
  for (const auto& stage : key.stage) {
    const uint32_t s = stage[0];
    if (s == 0x0FFF0FFF) {
      continue;
    }
    for (unsigned n = 0; n < 3; ++n) {
      mask |= (1u << Bits(s, 4 * n, 4)) | (1u << Bits(s, 16 + 4 * n, 4));
    }
  }
  if (key.lights.count) {
    const uint32_t c = key.lights.config;
    if (Bits(c, 28, 2)) {
      mask |= 1u << (kTexture0 + Bits(c, 22, 2));
    }
    if (c & 1) {
      mask |= 1u << (kTexture0 + Bits(c, 24, 2));
    }
  }
  return mask;
}

class Generator {
 public:
  explicit Generator(const FragmentKey& key)
      : key_(key), sources_(Sources(key)) {}

  string Run() {
    out_.reserve(2048);
    out_ = "precision mediump float;\n";
    if (key_.alpha_func == 0) {
      return out_ + "void main() {\n  discard;\n}\n";
    }
    if (Uses(kConstant)) {
      out_ += "uniform vec4 u_const[6];\n";
    }
    if (Uses(kPreviousBuffer)) {
      out_ += "uniform vec4 u_buffer_color;\n";
    }
    if (key_.alpha_func != 1) {
      out_ += "uniform float u_alpha_ref;\n";
    }
    if (key_.border) {
      out_ += "uniform vec4 u_border[3];\n";
    }
    if (key_.texture_config & 1) {
      out_ += key_.tex0_type == 1 ? "uniform samplerCube u_tex0;\n"
                                  : "uniform sampler2D u_tex0;\n";
      out_ += "varying vec4 v_tc0;\n";
    }
    if (key_.texture_config & 2) {
      out_ += "uniform sampler2D u_tex1;\n";
    }
    if (key_.texture_config & 4) {
      out_ += "uniform sampler2D u_tex2;\n";
    }
    if (key_.texture_config & 6) {
      out_ += "varying vec4 v_tc12;\n";
    }
    if (key_.fog) {
      out_ += "uniform sampler2D u_fog;\nuniform vec3 u_fog_color;\n";
    }
    if (Uses(kPrimaryColor)) {
      out_ += "varying vec4 v_color;\n";
    }
    if (key_.lights.count) {
      out_ += "varying vec4 v_quat;\nvarying vec3 v_view;\n";
      out_ += R"(uniform sampler2D u_lights;
vec4 lightData(float x) {
  return texture2D(u_lights,vec2((x+0.5)/256.,24.5/32.));
}
vec3 lightVector(vec4 hi,vec4 lo) {
  return (hi.rgb*255.-128.+lo.rgb*(255./256.))*exp2(hi.a*255.-135.);
}
float lightLut(float table,float arg) {
  float x = clamp(arg*256.,0.,256.);
  vec4 v=texture2D(u_lights,vec2((min(floor(x),255.)+0.5)/256.,(table+0.5)/32.))*255.;
  float slope = v.b + (mod(v.a,8.)*256.);
  if (v.a>=8.) slope=-slope;
  return (v.r+v.g*256.+2.*slope*(x-min(floor(x),255.)))/4096.;
}
)";
    }
    if ((key_.fog & 7) == 7) {
      out_ += "uniform vec2 u_gas;\n";
    }
    out_ += "void main() {\n";
    Textures();
    if (key_.lights.count || Uses(kPrimaryFragment)) {
      out_ += "  vec4 primary_fragment = vec4(0.0);\n";
    }
    if (key_.lights.count || Uses(kSecondaryFragment)) {
      out_ += "  vec4 secondary_fragment = vec4(0.0);\n";
    }
    if (Uses(kPreviousBuffer)) {
      out_ +=
          "  vec4 buffer = vec4(0.0);\n  vec4 next_buffer = u_buffer_color;\n";
    }
    out_ +=
        "  vec4 previous = vec4(0.0);\n"
        "  vec3 c1, c2, c3;\n"
        "  float a1, a2, a3;\n";
    out_ += LightSource(key_.lights);
    for (uint32_t i = 0; i < 6; ++i) {
      Stage(i);
    }
    AlphaTest();
    Fog();
    out_ += "  gl_FragColor = previous;\n}\n";
    return out_;
  }

  static bool PassThrough(const uint32_t* s) {
    // Replace(Previous) for both color and alpha, scale 1.
    return Bits(s[0], 0, 4) == kPrevious && Bits(s[0], 16, 4) == kPrevious &&
           Bits(s[1], 0, 4) == 0 && Bits(s[1], 12, 3) == 0 &&
           Bits(s[2], 0, 4) == 0 && Bits(s[2], 16, 4) == 0 &&
           Bits(s[3], 0, 2) == 0 && Bits(s[3], 16, 2) == 0;
  }

 private:
  bool Uses(uint32_t source) const { return sources_ & (1u << source); }

  void Textures() {
    const uint32_t enabled = key_.texture_config & 7;
    if (Uses(kTexture0)) {
      if (!(enabled & 1)) {
        out_ += "  vec4 tex0 = vec4(0.0);\n";
      } else if (key_.tex0_type == 1) {
        out_ += "  vec4 tex0 = textureCube(u_tex0, v_tc0.xyz);\n";
      } else if (key_.tex0_type == 3) {  // projection
        out_ += "  vec4 tex0 = texture2DProj(u_tex0, v_tc0.xyz);\n";
        Border(0, "(v_tc0.xy / v_tc0.z)");
      } else {
        if (key_.tex0_type != 0) {
          Fatal("unsupported texture 0 sampler type", key_.tex0_type);
        }
        out_ += "  vec4 tex0 = texture2D(u_tex0, v_tc0.xy);\n";
        Border(0, "v_tc0.xy");
      }
    }
    if (Uses(kTexture1)) {
      out_ += enabled & 2 ? "  vec4 tex1 = texture2D(u_tex1, v_tc12.xy);\n"
                          : "  vec4 tex1 = vec4(0.0);\n";
      if (enabled & 2) {
        Border(1, "v_tc12.xy");
      }
    }
    if (Uses(kTexture2)) {
      const char* coords = key_.texture_config & (1u << 13) ? "xy" : "zw";
      out_ += enabled & 4 ? string("  vec4 tex2 = texture2D(u_tex2, v_tc12.") + coords + ");\n"
                          : "  vec4 tex2 = vec4(0.0);\n";
      if (enabled & 4) {
        Border(2, string("v_tc12.") + coords);
      }
    }
  }

  // GLES2 has no border clamp: coordinates outside [0, 1] on a border axis
  // read the border color instead.
  void Border(uint32_t unit, const string& uv) {
    const uint32_t axes = Bits(key_.border, 2 * unit, 2);
    if (!axes) {
      return;
    }
    string test;
    if (axes & 1) {
      test = "c.x < 0.0 || c.x > 1.0";
    }
    if (axes & 2) {
      test += string(test.empty() ? "" : " || ") + "c.y < 0.0 || c.y > 1.0";
    }
    const string n = Num(unit);
    out_ += "  {\n    vec2 c = " + uv + ";\n    if (" + test + ") tex" + n + " = u_border[" + n +
            "];\n  }\n";
  }

  string Get(uint32_t source, uint32_t stage) {
    switch (source) {
      case kPrimaryColor:
        return "v_color";
      case kPrimaryFragment:
        return "primary_fragment";
      case kSecondaryFragment:
        return "secondary_fragment";
      case kTexture0:
        return "tex0";
      case kTexture1:
        return "tex1";
      case kTexture2:
        return "tex2";
      case kPreviousBuffer:
        return "buffer";
      case kConstant:
        return "u_const[" + Num(stage) + "]";
      case kPrevious:
        return "previous";
      default:
        RDebug::Printf(GAME_TAG " gpu TEV source %u in stage %u", source, stage);
        Fatal("unsupported TEV source", source);
    }
  }

  string Color(uint32_t modifier, uint32_t source, uint32_t stage) {
    const string s = Get(source, stage);
    static const char* const kChannel[] = {".rgb", ".aaa", ".rrr", nullptr, ".ggg",
                                           nullptr, ".bbb"};
    // 0/1 color, 2/3 alpha, 4/5 red, 8/9 green, 12/13 blue; odd = 1 - x.
    const uint32_t channel = modifier >> 1;
    const char* swz = nullptr;
    switch (channel) {
      case 0:
        swz = kChannel[0];
        break;
      case 1:
        swz = kChannel[1];
        break;
      case 2:
        swz = kChannel[2];
        break;
      case 4:
        swz = kChannel[4];
        break;
      case 6:
        swz = kChannel[6];
        break;
      default:
        Fatal("unknown TEV color modifier", modifier);
    }
    return modifier & 1 ? "vec3(1.0) - " + s + swz : s + swz;
  }

  string Alpha(uint32_t modifier, uint32_t source, uint32_t stage) {
    static const char* const kChannel[] = {".a", ".r", ".g", ".b"};
    const string s = Get(source, stage) + kChannel[modifier >> 1];
    return modifier & 1 ? "1.0 - " + s : s;
  }

  static string Combine(uint32_t op, const char* x1, const char* x2, const char* x3,
                        const char* half, const char* one) {
    const string a = x1, b = x2, c = x3;
    switch (op) {
      case 0:
        return a;
      case 1:
        return a + " * " + b;
      case 2:
        return a + " + " + b;
      case 3:
        return a + " + " + b + " - " + half;
      case 4:
        return "mix(" + b + ", " + a + ", " + c + ")";
      case 5:
        return a + " - " + b;
      case 8:
        return a + " * " + b + " + " + c;
      case 9:
        return "min(" + a + " + " + b + ", " + one + ") * " + c;
      default:
        Fatal("unknown TEV operation", op);
    }
  }

  void Stage(uint32_t i) {
    const uint32_t* s = key_.stage[i];
    if (!PassThrough(s)) {
      const uint32_t color_op = Bits(s[2], 0, 4);
      const uint32_t alpha_op = Bits(s[2], 16, 4);
      for (uint32_t n = 0; n < Arity(color_op); ++n) {
        out_ += "  c" + Num(n + 1) + " = " +
                Color(Bits(s[1], 4 * n, 4), Bits(s[0], 4 * n, 4), i) + ";\n";
      }
      string color;
      if (color_op == 6 || color_op == 7) {  // Dot3_RGB(A)
        color = "vec3(dot(c1 - vec3(0.5), c2 - vec3(0.5)) * 4.0)";
      } else {
        color = Combine(color_op, "c1", "c2", "c3", "vec3(0.5)", "vec3(1.0)");
      }
      out_ += "  vec3 color" + Num(i) + " = clamp(" + color + ", 0.0, 1.0);\n";
      if (color_op == 7) {
        out_ += "  float alpha" + Num(i) + " = color" + Num(i) + ".r;\n";
      } else {
        for (uint32_t n = 0; n < Arity(alpha_op); ++n) {
          out_ +=
              "  a" + Num(n + 1) + " = " +
              Alpha(Bits(s[1], 12 + 4 * n, 3), Bits(s[0], 16 + 4 * n, 4), i) +
              ";\n";
        }
        if (alpha_op == 6 || alpha_op == 7) {
          Fatal("TEV alpha dot product", alpha_op);
        }
        out_ += "  float alpha" + Num(i) + " = clamp(" +
                Combine(alpha_op, "a1", "a2", "a3", "0.5", "1.0") + ", 0.0, 1.0);\n";
      }
      const uint32_t color_scale = 1u << Bits(s[3], 0, 2);
      const uint32_t alpha_scale = 1u << Bits(s[3], 16, 2);
      out_ += "  previous = vec4(";
      out_ += color_scale == 1 ? "color" + Num(i)
                               : "min(color" + Num(i) + " * " + Num(color_scale) + ".0, 1.0)";
      out_ += ", ";
      out_ += alpha_scale == 1 ? "alpha" + Num(i)
                               : "min(alpha" + Num(i) + " * " + Num(alpha_scale) + ".0, 1.0)";
      out_ += ");\n";
    }
    if (!Uses(kPreviousBuffer) || i == 5) {
      return;
    }
    out_ += "  buffer = next_buffer;\n";
    if (i < 4) {
      if (key_.buffer_update & (1u << (8 + i))) {
        out_ += "  next_buffer.rgb = previous.rgb;\n";
      }
      if (key_.buffer_update & (1u << (12 + i))) {
        out_ += "  next_buffer.a = previous.a;\n";
      }
    }
  }

  // gl_FragCoord.z is the PICA depth (see TranslateVertexShader). u_fog holds
  // the fog factor over depth, evaluated from the LUT.
  void Fog() {
    if (!key_.fog) {
      return;
    }
    const string depth =
        key_.fog & 0x10000 ? "1.0 - gl_FragCoord.z" : "gl_FragCoord.z";
    if ((key_.fog & 7) == 7) {
      const string input = (key_.fog & 8) ? depth : "previous.a";
      out_ += "  float density = clamp((" + input +
              ") * u_gas.x,0.,1.);\n"
              "  density *= exp2(-u_gas.y*density);\n"
              "  vec3 gas = texture2D(u_fog,vec2(density,0.5)).rgb;\n"
              "  previous.rgb = mix(previous.rgb,gas,density);\n";
      return;
    }
    out_ += "  float fog = texture2D(u_fog, vec2(" + depth + ", 0.5)).r;\n"
            "  previous.rgb = mix(u_fog_color, previous.rgb, fog);\n";
  }

  void AlphaTest() {
    // Discard when the comparison fails.
    static const char* const kFail[] = {nullptr, nullptr, "!=", "==", ">=", ">", "<=", "<"};
    if (key_.alpha_func == 1) {
      return;
    }
    if (key_.alpha_func > 7) {
      Fatal("unknown alpha test function", key_.alpha_func);
    }
    out_ += string("  if (floor(previous.a * 255.0 + 0.5) ") + kFail[key_.alpha_func] +
            " u_alpha_ref) discard;\n";
  }

  const FragmentKey& key_;
  const uint32_t sources_;
  string out_;
};

}  // namespace

bool FragmentKey::operator==(const FragmentKey& other) const {
  return std::memcmp(this, &other, sizeof(*this)) == 0;
}

FragmentKey MakeFragmentKey(const uint32_t* regs) {
  FragmentKey key;
  std::memset(&key, 0, sizeof(key));
  for (uint32_t i = 0; i < 6; ++i) {
    const auto* stage = regs + kStageBase[i];
    const uint32_t color = Bits(stage[2], 0, 4);
    // Dot3_RGBA supplies alpha directly from the unscaled color result.
    const uint32_t alpha = color == 7 ? 0 : Bits(stage[2], 16, 4);
    const uint32_t rgb_mask = (1u << (4 * Arity(color))) - 1;
    const uint32_t a_mask = color == 7 ? 0 : (1u << (4 * Arity(alpha))) - 1;
    const uint32_t used = rgb_mask | (a_mask << 16);
    key.stage[i][0] = (stage[0] & used) | (0x0FFF0FFF & ~used);
    key.stage[i][1] = stage[1] & (rgb_mask | ((a_mask & 0x777) << 12));
    key.stage[i][2] = color | (alpha << 16);
    key.stage[i][3] = stage[4] & 0x30003;
    // PassThrough still advances the delayed buffer and writes its channels.
    auto& s = key.stage[i];
    if (!s[3] && ((s[2] == 0x10000 && s[0] == 0x0FEF0FFF && !s[1] &&
                   (stage[3] >> 24) == 255) ||
                  (s[2] == 8 && s[0] == 0x0FFF0EEF && s[1] == 0x20 &&
                   stage[3] == 0xFF000000))) {
      s[0] = 0x0FFF0FFF;
      s[1] = s[2] = 0;
    }
  }
  key.buffer_update = regs[kRegTexEnvUpdateBuffer] & 0xFF00;
  const uint32_t alpha = regs[kRegAlphaTest];
  key.alpha_func = alpha & 1 ? Bits(alpha, 4, 3) : 1;
  key.texture_config = regs[kRegTexUnitConfig] & 0x2007;
  key.tex0_type = Bits(regs[kRegTexUnit0Param], 28, 3);
  key.lights = ReadLights(regs);
  const uint32_t sources = Sources(key);
  if (!(sources & (1u << kPreviousBuffer))) {
    key.buffer_update = 0;
  }
  key.texture_config &= ((sources >> kTexture0) & 7) | (1u << 13);
  if (!(key.texture_config & 1)) {
    key.tex0_type = 0;
  }
  if (!(key.texture_config & 4)) {
    key.texture_config &= ~(1u << 13);
  }
  for (uint32_t unit = 0; unit < 3; ++unit) {
    if (key.texture_config & (1u << unit)) {
      const uint32_t param = regs[kTexUnitBase[unit] + 2];
      key.border |= (Bits(param, 12, 3) == 1 ? 1u : 0u) << (2 * unit);
      key.border |= (Bits(param, 8, 3) == 1 ? 2u : 0u) << (2 * unit);
    }
  }
  const uint32_t fog_mode = regs[kRegTexEnvUpdateBuffer] & 7;
  if (fog_mode) {
    if (fog_mode != 5 && fog_mode != 7 && fog_mode != 1) {
      Fatal("unknown fog mode", fog_mode);
    }
    key.fog = regs[kRegTexEnvUpdateBuffer] & 0x1000f;
  }
  return key;
}

uint32_t FragmentTexCoordMask(const FragmentKey& key) {
  if (key.alpha_func == 0) {
    return 0;
  }
  const uint32_t config = key.texture_config;
  return (config & 3) | ((config & 4) ? ((config & (1u << 13)) ? 2u : 4u) : 0u);
}

uint32_t FragmentVaryings(const FragmentKey& key) {
  if (!key.alpha_func) {
    return 0;
  }
  return FragmentTexCoordMask(key) |
         ((Sources(key) & (1u << kPrimaryColor)) ? kVaryColor : 0) |
         (key.lights.count ? kVaryLighting : 0);
}

uint32_t HashFragmentKey(const FragmentKey& key) {
  const auto* p = reinterpret_cast<const uint8_t*>(&key);
  uint32_t h = 2166136261u;
  for (size_t i = 0; i < sizeof(key); ++i) {
    h = (h ^ p[i]) * 16777619u;
  }
  return h;
}

std::string GenerateFragmentShader(const FragmentKey& key) {
  return Generator(key).Run();
}

}  // namespace ctr::gpu
