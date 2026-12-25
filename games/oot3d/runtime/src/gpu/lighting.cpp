#include "gpu/lighting.h"

#include "gpu/pica_regs.h"
#include "runtime.h"

namespace oot3d::gpu {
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
}  // namespace oot3d::gpu
