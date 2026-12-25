#include "gpu/lighting.h"

#include <algorithm>
#include <cmath>

#include "gpu/pica_regs.h"
#include "gpu/vshader_trans.h"
#include "runtime.h"

namespace sm3dl::gpu {
using std::string;
using std::uint32_t;

namespace {
string Num(uint32_t n) {
  return std::to_string(n);
}

bool Available(uint32_t mode, uint32_t slot) {
  constexpr uint32_t mask[] = {0x45, 0x4c, 0x43, 0x0b, 0x77,
                               0x7d, 0x4f, 0,    0x7f};
  return mode <= 8 && (mask[mode] & (1u << slot));
}
}  // namespace

LightingKey ReadLights(const uint32_t* r) {
  LightingKey key{};
  if (!(r[kRegLightingEnable0] & 1) || (r[kRegLightingEnable1] & 1)) {
    return key;
  }
  key.count = (r[kRegLightCount] & 7) + 1;
  key.order = r[kRegLightOrder];
  key.config = r[kRegLightConfig];
  key.disable = r[kRegLightDisable];
  key.absolute = r[kRegLightAbs];
  key.selector = r[kRegLightInput];
  key.scale = r[kRegLightScale];
  for (uint32_t i = 0; i < key.count; ++i) {
    key.flags[i] = r[kRegLight0 + 16 * ((key.order >> (4 * i)) & 7) + 9] & 15;
  }
  if (key.count == 1) {
    constexpr uint32_t kColor = 0x0FF3FCFF;
    const uint32_t* light = r + kRegLight0 + 16 * (key.order & 7);
    if (!(light[0] & kColor)) key.flags[0] |= LightingKey::kBlackSpecular0;
    if (!(light[1] & kColor)) key.flags[0] |= LightingKey::kBlackSpecular1;
    if (!(light[2] & kColor)) key.flags[0] |= LightingKey::kBlackDiffuse;
  }
  return key;
}

string LightSource(const LightingKey& k) {
  if (!k.count) {
    return {};
  }
  const auto mode = (k.config >> 4) & 15;
  const auto bump = (k.config >> 28) & 3;
  if (mode > 8 || mode == 7 || bump == 3 || k.count > 8) {
    Fatal("invalid fragment lighting", k.config);
  }
  if ((bump && ((k.config >> 22) & 3) == 3) ||
      ((k.config & 1) && ((k.config >> 24) & 3) == 3)) {
    Fatal("procedural lighting texture", k.config);
  }
  string s = R"(  vec4 q = v_quat * inversesqrt(max(dot(v_quat,v_quat),0.0001));
  vec3 V = v_view * inversesqrt(max(dot(v_view,v_view),0.0001));
  vec3 n = vec3(0.,0.,1.);
  vec3 t = vec3(1.,0.,0.);
)";
  if (bump) {
    s += string("  ") + (bump == 1 ? "n" : "t") + " = tex" +
         Num((k.config >> 22) & 3) + ".rgb*2.-1.;\n";
    if (bump == 1 && !(k.config & (1u << 30))) {
      s += "  n.z = sqrt(max(0.,1.-dot(n.xy,n.xy)));\n";
    }
  }
  s += R"(  vec3 N = n + 2.*cross(q.xyz,cross(q.xyz,n)+q.w*n);
  vec3 T = t + 2.*cross(q.xyz,cross(q.xyz,t)+q.w*t);
  primary_fragment = vec4(lightData(0.).rgb,1.);
  secondary_fragment.a = 1.;
)";
  for (uint32_t i = 0; i < k.count; ++i) {
    const uint32_t id = (k.order >> (4 * i)) & 7, f = k.flags[i];
    const auto data = [&](uint32_t slot) {
      return "lightData(" + Num(1 + id * 9 + slot) + ".)";
    };
    const auto enabled = [&](uint32_t slot) {
      return Available(mode, slot) &&
             !(k.disable & (1u << (slot == 2 ? 8 + id : 16 + slot)));
    };
    const auto lut = [&](uint32_t slot) -> string {
      if (!enabled(slot)) {
        return "1.";
      }
      const char* args[] = {"dot(N,H)", "dot(V,H)",    "dot(N,V)",
                            "dot(L,N)", "dot(L,spot)", "dot(T,H-N*dot(N,H))"};
      const char* factors[] = {"1.",    "2.",    "4.",   "8.",
                               nullptr, nullptr, "0.25", "0.5"};
      const auto arg = (k.selector >> (4 * slot)) & 7;
      const auto scale = (k.scale >> (4 * slot)) & 7;
      if (arg >= 6 || !factors[scale]) {
        Fatal("invalid light LUT selector or scale", slot);
      }
      string x = args[arg];
      if (k.absolute & (2u << (4 * slot))) {
        x = "fract(clamp(" + x + ",-1.,0.9921875)*0.5)";
      } else {
        x = (f & 2 ? "abs(" + x + ")" : "max(0.," + x + ")");
      }
      return "(" + string(factors[scale]) + "*lightLut(" +
             Num(slot == 2 ? 8 + id : slot) + ".," + x + "))";
    };
    s += "  {\n    vec3 p = lightVector(" + data(4) + "," + data(5) + ");\n";
    if (!(f & 1)) {
      s += "    p += v_view;\n";
    }
    s += "    vec3 spot = " + data(6) + ".rgb * 2.-1.;\n";
    s += R"(    vec3 L = p * inversesqrt(max(dot(p,p),0.0001));
    vec3 h = L + V;
    float h2 = max(dot(h,h),0.0001);
    vec3 H = h * inversesqrt(h2);
)";
    s += string("    float diffuse = ") +
         (f & 2 ? "abs(dot(L,N))" : "max(0.,dot(L,N))") + ";\n";
    s += "    float att = " + lut(2) + ";\n";
    if (!(k.disable & (1u << (24 + id)))) {
      s += "    vec2 ab = lightVector(" + data(7) + "," + data(8) + ").xy;\n";
      s += "    att *= lightLut(" + Num(16 + id) +
           ".,clamp(ab.x+ab.y*length(p),0.,1.));\n";
    }
    string rr = lut(6);
    s += "    vec3 refColor = vec3(" + rr + "," + (enabled(5) ? lut(5) : rr) +
         "," + (enabled(4) ? lut(4) : rr) + ");\n";
    s += "    vec3 d = " + data(3) + ".rgb + diffuse*" + data(2) + ".rgb;\n";
    s += "    vec3 spec = " + data(0) + ".rgb * " + lut(0) +
         (f & 4 ? "*min(1.,diffuse/h2)" : "") + " + refColor * " + data(1) +
         ".rgb * " + lut(1) + (f & 8 ? "*min(1.,diffuse/h2)" : "") + ";\n";
    if (k.config & (1u << 27)) {
      s += "    if(diffuse<=0.) spec=vec3(0.);\n";
    }
    const bool shadowed = (k.config & 1) && !(k.disable & (1u << id));
    if (shadowed) {
      s += "    vec4 shadow = " + string(k.config & (1u << 18) ? "1.-" : "") +
           "tex" + Num((k.config >> 24) & 3) + ";\n";
      if (k.config & (1u << 16)) {
        s += "    d *= shadow.rgb;\n";
      }
      if (k.config & (1u << 17)) {
        s += "    spec *= shadow.rgb;\n";
      }
    }
    if (i + 1 == k.count) {
      const string alpha =
          shadowed && (k.config & (1u << 19)) ? "*shadow.a" : "";
      if (k.config & 4) {
        s += "    primary_fragment.a = " + lut(3) + alpha + ";\n";
      }
      if (k.config & 8) {
        s += "    secondary_fragment.a = " + lut(3) + alpha + ";\n";
      }
    }
    s += "    primary_fragment.rgb += d*att;\n    secondary_fragment.rgb += "
         "spec*att;\n  }\n";
  }
  return s +
         "  primary_fragment=clamp(primary_fragment,0.,1.);\n  "
         "secondary_fragment=clamp(secondary_fragment,0.,1.);\n";
}

LightPlan PlanLight(const LightingKey& k, const LightUse& use) {
  const uint32_t mode = (k.config >> 4) & 15;
  if (k.count != 1 || mode > 8 || mode == 7) return {};
  const uint32_t id = k.order & 7, flags = k.flags[0];
  const auto enabled = [&](uint32_t slot) {
    return Available(mode, slot) &&
           !(k.disable & (1u << (slot == 2 ? 8 + id : 16 + slot)));
  };
  const bool shadowed = (k.config & 1) && !(k.disable & (1u << id));
  const bool attenuated = !(k.disable & (1u << (24 + id)));
  if (shadowed || attenuated || enabled(2) || (k.config & (1u << 27))) {
    return {};
  }
  LightPlan plan{LightPlan::kFast};
  if (flags & 1) plan.bits |= LightPlan::kDirectional;
  if (flags & 2) plan.bits |= LightPlan::kTwoSided;
  const bool specular[] = {use.secondary && !(flags & LightingKey::kBlackSpecular0),
                           use.secondary && !(flags & LightingKey::kBlackSpecular1)};
  if (specular[1] && (enabled(4) || enabled(5) || enabled(6))) return {};
  if (specular[0] && (flags & 4)) plan.bits |= LightPlan::kFactor0;
  if (specular[1] && (flags & 8)) plan.bits |= LightPlan::kFactor1;
  const bool alpha = ((k.config & 4) && use.primary_alpha) ||
                     ((k.config & 8) && use.secondary_alpha);
  constexpr uint32_t kTables[] = {0, 1, 3};
  for (uint32_t i = 0; i < 3; ++i) {
    const uint32_t slot = kTables[i];
    if (!(i < 2 ? specular[i] : alpha) || !enabled(slot)) continue;
    const uint32_t arg = (k.selector >> (4 * slot)) & 7;
    if (arg == 4 || arg > 5) return {};  // the spot direction
    plan.bits |= (arg == 5 ? uint32_t{LightPlan::kTH} : arg + 1)
                 << (LightPlan::kArguments + 3 * i);
    if (k.absolute & (2u << (4 * slot))) plan.bits |= LightPlan::kSigned << i;
  }
  return plan;
}

bool ShadesNormalMap(const LightingKey& k, LightPlan plan, const LightUse& use) {
  return plan.bits && use.primary && ((k.config >> 28) & 3) == 1 &&
         ((k.config >> 22) & 3) != 3 && !(k.flags[0] & LightingKey::kBlackDiffuse);
}

string VertexLight(const LightingKey& k, LightPlan plan, const LightUse& use,
                   bool bump, uint32_t* varyings) {
  const uint32_t flags = k.flags[0];
  const bool lit = use.primary && !(flags & LightingKey::kBlackDiffuse);
  const bool factors = plan.Has(LightPlan::kFactor0 | LightPlan::kFactor1);
  const bool half = plan.NeedsHalf();
  const bool light = lit || bump || half || plan.Uses(LightPlan::kLN);
  const bool view = half || plan.Uses(LightPlan::kNV);
  const bool diffuse = lit || factors;
  string s;
  if (diffuse || plan.Uses(LightPlan::kNH) || plan.Uses(LightPlan::kNV) ||
      plan.Uses(LightPlan::kLN)) {
    *varyings |= kVaryNormal;
  }
  if (bump) *varyings |= kVaryNormal | kVaryTangent;
  if (plan.Uses(LightPlan::kTH)) *varyings |= kVaryTangent;
  if (view || (light && !plan.Has(LightPlan::kDirectional))) *varyings |= kVaryView;
  if (light) {
    s += plan.Has(LightPlan::kDirectional) ? "  vec3 lL = u_lpos;\n"
                                           : "  vec3 lL = normalize(u_lpos + lW);\n";
  }
  if (view) {
    s += "  vec3 lV = lW * inversesqrt(max(dot(lW, lW), 0.0001));\n";
  }
  if (half) {
    s += "  vec3 lH = lL + lV;\n"
         "  float lh = inversesqrt(max(dot(lH, lH), 0.0001));\n"
         "  lH *= lh;\n";
  }
  if (diffuse) {
    s += string("  float ld = ") +
         (plan.Has(LightPlan::kTwoSided) ? "abs(dot(lL, lN))" : "max(dot(lL, lN), 0.0)") +
         ";\n";
  }
  if (bump) {
    // The map's z is close to one, and its x and y are stored as (x + 1) / 2.
    s += string(kLightInFrame) +
         "  vec3 lb = vec3(lj, dot(lN, lL) - 0.5 * (lj.x + lj.y));\n";
  }
  if (use.primary) {
    s += lit ? "  vec3 lp = min(u_lamb + ld * u_ldif, 1.0);\n"
             : "  vec3 lp = min(u_lamb, 1.0);\n";
  }
  const auto table = [&](unsigned i) -> string {
    static const char* const kDot[] = {"",           "dot(lN, lH)", "dot(lV, lH)",
                                       "dot(lN, lV)", "dot(lL, lN)", "dot(lT, lH)"};
    string x = kDot[plan.Arg(i)];
    if (!plan.Signed(i) && plan.Has(LightPlan::kTwoSided)) x = "abs(" + x + ")";
    const string name = "u_lut" + Num(i);
    return "(u_lutb." + string(1, "xyz"[i]) + " + dot(" + name + "[2], clamp(" + x +
           " * " + name + "[0] + " + name + "[1], 0.0, 1.0)))";
  };
  if (use.secondary) {
    string sum;
    for (unsigned i = 0; i < 2; ++i) {
      if (flags & (i ? LightingKey::kBlackSpecular1 : LightingKey::kBlackSpecular0)) {
        continue;
      }
      if (!sum.empty()) sum += " + ";
      sum += "u_spec" + Num(i);
      if (plan.Arg(i)) sum += " * " + table(i);
      if (plan.Has(i ? LightPlan::kFactor1 : LightPlan::kFactor0)) {
        sum += " * min(ld * lh * lh, 1.0)";
      }
    }
    s += "  vec3 ls = " + (sum.empty() ? "vec3(0.0)" : "min(" + sum + ", 1.0)") + ";\n";
  }
  if (use.primary_alpha || use.secondary_alpha) {
    s += "  float la = " + (plan.Arg(2) ? table(2) : "1.0") + ";\n";
  }
  return s;
}

float Spline::At(float x) const {
  float y = base;
  for (int i = 0; i < 4; ++i) {
    y += delta[i] * std::clamp(x * scale[i] + offset[i], 0.f, 1.f);
  }
  return y;
}

Spline FitSpline(const float* y, int count, float x0, float dx) {
  const auto error = [&](int a, int b) {
    float sum = 0;
    const float slope = b > a ? (y[b] - y[a]) / (b - a) : 0;
    for (int i = a + 1; i < b; ++i) {
      const float d = y[i] - y[a] - slope * (i - a);
      sum += d * d;
    }
    return sum;
  };
  // Split at the point farthest from the line, then nudge the knots.
  int knots[5] = {0, count - 1};
  for (int used = 2; used < 5; ++used) {
    int at = -1, where = 0;
    float worst = 0;
    for (int s = 0; s + 1 < used; ++s) {
      const int a = knots[s], b = knots[s + 1];
      for (int i = a + 1; i < b; ++i) {
        const float d = std::abs(y[i] - y[a] - (y[b] - y[a]) * (i - a) / (b - a));
        if (d > worst) worst = d, at = i, where = s + 1;
      }
    }
    if (at < 0) at = knots[used - 1], where = used;  // exact already
    for (int i = used; i > where; --i) knots[i] = knots[i - 1];
    knots[where] = at;
  }
  for (int step : {16, 8, 4, 2, 1, 1}) {
    for (int k = 1; k < 4; ++k) {
      int best = knots[k];
      float least = error(knots[k - 1], best) + error(best, knots[k + 1]);
      for (int to : {knots[k] - step, knots[k] + step}) {
        if (to <= knots[k - 1] || to >= knots[k + 1]) continue;
        const float e = error(knots[k - 1], to) + error(to, knots[k + 1]);
        if (e < least) least = e, best = to;
      }
      knots[k] = best;
    }
  }
  Spline out{};
  out.base = y[0];
  for (int s = 0; s < 4; ++s) {
    const int a = knots[s], b = knots[s + 1];
    if (a == b) continue;
    out.scale[s] = 1 / ((b - a) * dx);
    out.offset[s] = -(x0 + a * dx) * out.scale[s];
    out.delta[s] = y[b] - y[a];
  }
  return out;
}

float LightLut(const uint32_t* table, float arg, bool is_signed) {
  float x;
  if (is_signed) {
    x = std::clamp(arg, -1.f, 127 / 128.f) * 128;
    if (x < 0) x += 256;
  } else {
    x = std::clamp(arg, 0.f, 1.f) * 256;
  }
  const auto i = static_cast<uint32_t>(std::min(std::floor(x), 255.f));
  const uint32_t entry = table[i];
  const float value = entry & 0xFFF;
  float slope = (entry >> 12) & 0x7FF;
  if (entry & 0x800000) slope = -slope;
  return (value + 2 * slope * (x - i)) / 4096;
}

float LightScale(uint32_t scale_register, unsigned slot) {
  constexpr float kFactors[] = {1, 2, 4, 8, 0, 0, 0.25f, 0.5f};
  const uint32_t scale = (scale_register >> (4 * slot)) & 7;
  if (scale == 4 || scale == 5) Fatal("invalid light LUT scale", slot);
  return kFactors[scale];
}
}  // namespace sm3dl::gpu
