// TEV fragment shader generation. Stage semantics follow 3dbrew's
// GPU/Internal Registers; Previous starts as zero, as in Citra/Azahar.

#include "game.h"
#include "gpu/tev_shader_gen.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <vector>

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

// Which channels of the two light colors the stages read.
LightUse UseOfLight(const FragmentKey& key) {
  LightUse use{false, false, false, false};
  const auto read = [&](uint32_t source, bool rgb) {
    if (source == kPrimaryFragment) (rgb ? use.primary : use.primary_alpha) = true;
    if (source == kSecondaryFragment) (rgb ? use.secondary : use.secondary_alpha) = true;
  };
  for (const auto& s : key.stage) {
    const uint32_t color = Bits(s[2], 0, 4), alpha = Bits(s[2], 16, 4);
    for (uint32_t n = 0; n < Arity(color); ++n) {
      read(Bits(s[0], 4 * n, 4), Bits(s[1], 4 * n, 4) >> 1 != 1);
    }
    for (uint32_t n = 0; color != 7 && n < Arity(alpha); ++n) {
      read(Bits(s[0], 16 + 4 * n, 4), Bits(s[1], 12 + 4 * n, 3) >> 1);
    }
  }
  return use;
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
    const LightUse use = UseOfLight(key);
    const LightPlan plan = PlanLight(key.lights, use);
    if (plan.bits) {
      if (ShadesNormalMap(key.lights, plan, use)) mask |= 1u << (kTexture0 + Bits(c, 22, 2));
      return mask;
    }
    if (Bits(c, 28, 2)) {
      mask |= 1u << (kTexture0 + Bits(c, 22, 2));
    }
    if (c & 1) {
      mask |= 1u << (kTexture0 + Bits(c, 24, 2));
    }
  }
  return mask;
}

// Rewrites the color half of a canonical stage whose constant is black. Lit
// materials switch off terms this way, often the only use of a lookup.
void DropBlack(uint32_t* s) {
  const uint32_t op = Bits(s[2], 0, 4);
  struct Operand {
    uint32_t source, modifier;
  } x[3];
  bool black[3];
  for (uint32_t n = 0; n < 3; ++n) {
    x[n] = {Bits(s[0], 4 * n, 4), Bits(s[1], 4 * n, 4)};
    black[n] = n < Arity(op) && x[n].source == kConstant && !x[n].modifier;
  }
  const auto become = [&](uint32_t to, Operand a, Operand b = {kPrevious, 0}) {
    s[0] = (s[0] & ~0xFFFu) | a.source | b.source << 4 | kPrevious << 8;
    s[1] = (s[1] & ~0xFFFu) | a.modifier | b.modifier << 4;
    s[2] = (s[2] & ~0xFu) | to;
  };
  if (op == 8 && (black[0] || black[1])) {  // a * b + c
    become(0, x[2]);
  } else if (op == 8 && black[2]) {
    become(1, x[0], x[1]);
  } else if (op == 9 && (black[0] || black[1])) {  // (a + b) * c
    become(1, x[black[0]], x[2]);
  } else if (op == 2 && (black[0] || black[1])) {  // a + b
    become(0, x[black[0]]);
  } else if (op == 5 && black[1]) {  // a - b
    become(0, x[0]);
  }
}

LightPlan PlanFor(const FragmentKey& key) {
  return key.lights.count ? PlanLight(key.lights, UseOfLight(key)) : LightPlan{};
}

// Builds a material's shaders. Every combiner value is a sum of texture
// products with coefficients that vary only per vertex:
//   color = k0 * tex0.rgb + k1 * tex1.rgb + k2
// The coefficients (constants, vertex color, lighting, fog) are computed in the
// vertex shader and interpolated, which leaves the pixels little more than
// their texture reads.
//
// A combiner clamps its result to one. That limit moves along with the sum as
// far as it can, also as a coefficient: min(x, c) * k + j = min(x * k + j,
// c * k + j). So a pixel often ends up with a single clamp.
//
// The rasterizer interpolates linearly, so a limit that is not linear in the
// vertex values is applied in the fragment shader. Alpha is held to that
// throughout: the game shapes the ragged edges of its grass by squaring and
// clamping a vertex alpha. Products of colors and light are made per vertex.
class Generator {
 public:
  // Later modes need fewer varyings: kExact clamps before a product instead of
  // carrying the limit, and with kPlain the vertex values are varyings of their
  // own and all arithmetic stays in the fragment shader.
  enum Mode { kCarry, kExact, kPlain };

  Generator(const FragmentKey& key, Mode mode)
      : key_(key), sources_(Sources(key)), use_(UseOfLight(key)),
        plan_(PlanFor(key)), carry_(mode == kCarry), plain_(mode == kPlain) {}

  // False if the varyings don't suffice.
  bool Run(string* fragment, VertexTail* tail) {
    *tail = {};
    if (key_.alpha_func == 0) {
      *fragment = "precision mediump float;\nvoid main() {\n  discard;\n}\n";
      return true;
    }
    tail->varyings = FragmentTexCoordMask(key_);
    Textures();
    if (key_.lights.count && !plan_.bits) {
      out_ += "  vec4 primary_fragment = vec4(0.0);\n"
              "  vec4 secondary_fragment = vec4(0.0);\n" + LightSource(key_.lights);
    }
    for (uint32_t i = 0; i < 6; ++i) Stage(i);
    AlphaTest();
    Fog();
    // The framebuffer clamps to one.
    if (previous_.rgb.over && !previous_.rgb.cap.Is("1.0")) Settle(&previous_.rgb);
    if (previous_.a.over && !previous_.a.cap.Is("1.0")) Settle(&previous_.a);
    const Text rgb = Write(previous_.rgb), a = Write(previous_.a);
    out_ += "  gl_FragColor = vec4(" + (rgb.vec ? rgb.s : "vec3(" + rgb.s + ")") + ", " +
            a.s + ");\n";
    const uint32_t general = key_.lights.count && !plan_.bits ? 2 : 0;
    if (slots_.size() + general + ((tail->varyings & 1) != 0) +
            ((tail->varyings & 6) != 0) > 8) {
      return false;
    }
    DropUnused();
    WriteVertex(tail);
    *fragment = Declarations(*tail) + "void main() {\n" + Constants() + out_ + "}\n";
    return true;
  }

  static bool PassThrough(const uint32_t* s) {
    // Replace(Previous) for both color and alpha, scale 1.
    return Bits(s[0], 0, 4) == kPrevious && Bits(s[0], 16, 4) == kPrevious &&
           Bits(s[1], 0, 4) == 0 && Bits(s[1], 12, 3) == 0 &&
           Bits(s[2], 0, 4) == 0 && Bits(s[2], 16, 4) == 0 &&
           Bits(s[3], 0, 2) == 0 && Bits(s[3], 16, 2) == 0;
  }

 private:
  // GLSL text and its type, vec3 or float.
  struct Text {
    string s;
    bool vec;
  };

  // A value the vertex shader knows. `flat` if it depends on uniforms alone.
  struct Rate {
    string s = "1.0";
    bool vec = false, flat = true;
    bool unit = false;  // known not to exceed one; see Unit

    bool Is(const char* text) const { return s == text; }
  };

  struct Term {
    Rate k;
    std::vector<string> factors;  // sorted; vec3 if they end in "v"
  };

  struct Sum {
    std::vector<Term> terms;
    bool over = false, under = false;  // may exceed `cap`, or be negative
    Rate cap;  // what the value still has to be clamped to

    bool PerVertex() const {
      return terms.empty() || (terms.size() == 1 && terms[0].factors.empty());
    }
    Rate Value() const { return terms.empty() ? Rate{"0.0"} : terms[0].k; }
  };

  struct Value {
    Sum rgb, a;
  };

  // ---- Per-vertex arithmetic: every result gets a name.

  struct Named {
    string expression;
    bool vec, flat;
  };

  Rate Name(const string& expression, bool vec, bool flat) {
    for (size_t i = 0; i < named_.size(); ++i) {
      if (named_[i].expression == expression) return {"k" + Num(i), vec, flat};
    }
    named_.push_back({expression, vec, flat});
    return {"k" + Num(named_.size() - 1), vec, flat};
  }

  static bool Literal(const Rate& r) { return r.s[0] == '-' || std::isdigit(r.s[0]); }

  // Whole and half numbers are all that turns up, and the SDK's printf has no
  // floating point.
  static Rate Literal(int halves) {
    const string s = Num(std::abs(halves) / 2) + (halves & 1 ? ".5" : ".0");
    return {(halves < 0 ? "-" : "") + s};
  }

  static int Halves(const Rate& r) {
    const char* s = r.s.c_str();
    const bool minus = *s == '-';
    const int n = 2 * std::atoi(s + minus) + (std::strstr(s, ".5") != nullptr);
    return minus ? -n : n;
  }

  static bool Unit(const Rate& r) { return r.unit || (Literal(r) && Halves(r) <= 2); }

  Rate Times(const Rate& a, const Rate& b) {
    const bool whole = Literal(a) && Literal(b) && !(Halves(a) & Halves(b) & 1);
    if (whole) return Literal(Halves(a) * Halves(b) / 2);
    if (a.Is("1.0") || b.Is("0.0")) return b;
    if (b.Is("1.0") || a.Is("0.0")) return a;
    Rate r = Name(a.s + " * " + b.s, a.vec || b.vec, a.flat && b.flat);
    r.unit = Unit(a) && Unit(b);
    return r;
  }

  Rate Plus(const Rate& a, const Rate& b) {
    if (a.Is("0.0")) return b;
    if (b.Is("0.0")) return a;
    if (Literal(a) && Literal(b)) return Literal(Halves(a) + Halves(b));
    return Name(a.s + " + " + b.s, a.vec || b.vec, a.flat && b.flat);
  }

  Rate Minus(const Rate& a) {
    if (Literal(a)) return Literal(-Halves(a));
    return Name("-" + a.s, a.vec, a.flat);
  }

  Rate Limit(const Rate& a) {  // min(a, 1)
    if (Unit(a)) return a;
    if (Literal(a)) return {};
    Rate r = Name("min(" + a.s + ", 1.0)", a.vec, a.flat);
    r.unit = true;
    return r;
  }

  // ---- Sums.

  static Sum Of(const Rate& r) {
    Sum s;
    if (!r.Is("0.0")) s.terms.push_back({r, {}});
    return s;
  }

  static Sum OfFactor(const string& name) {
    Sum s;
    s.terms.push_back({{}, {name}});
    return s;
  }

  // One channel of a color sum.
  static Sum Channel(Sum s, uint32_t c) {
    for (Term& t : s.terms) {
      if (t.k.vec) t.k = {t.k.s + "." + "rgb"[c], false, t.k.flat, t.k.unit};
      for (string& f : t.factors) {
        if (f.back() == 'v') f.back() = "rgb"[c];
      }
      std::sort(t.factors.begin(), t.factors.end());
    }
    if (s.cap.vec) s.cap = {s.cap.s + "." + "rgb"[c], false, s.cap.flat, s.cap.unit};
    return s;
  }

  static string FactorText(const string& f) {
    const string base = f.substr(0, f.size() - 1);  // "tex0." or "c3."
    if (f.back() == 'v') return base[0] == 'c' ? base.substr(0, base.size() - 1) : base + "rgb";
    return f.back() == 's' ? base.substr(0, base.size() - 1) : f;
  }

  // The name a per-vertex value has in the fragment shader.
  string Interpolate(const Rate& r) {
    if (r.s[0] == 'u' || Literal(r)) return Used(r);
    if (r.flat && (plain_ || slots_.size() >= 5)) return Used(r);
    for (size_t i = 0; i < slots_.size(); ++i) {
      for (size_t c = 0; c < slots_[i].parts.size(); ++c) {
        if (slots_[i].parts[c] == r.s) return SlotName(i, c);
      }
    }
    if (r.vec) {
      slots_.push_back({true, {r.s}});
      return SlotName(slots_.size() - 1, 0);
    }
    for (size_t i = 0; i < slots_.size(); ++i) {
      if (slots_[i].parts.size() < (slots_[i].vec ? 2 : 4)) {
        slots_[i].parts.push_back(r.s);
        return SlotName(i, slots_[i].parts.size() - 1);
      }
    }
    slots_.push_back({false, {r.s}});
    return SlotName(slots_.size() - 1, 0);
  }

  string Used(const Rate& r) {
    fragment_names_ += r.s + " ";
    return r.s;
  }

  string SlotName(size_t i, size_t c) const {
    return "m" + Num(i) + (slots_[i].vec ? (c ? ".a" : ".rgb") : string(".") + "rgba"[c]);
  }

  // The terms as GLSL, with common texture factors pulled out.
  Text Write(const std::vector<Term>& terms) {
    if (terms.empty()) return {"0.0", false};
    string common;
    size_t most = 1;
    for (const Term& t : terms) {
      for (const string& f : t.factors) {
        size_t n = 0;
        for (const Term& u : terms) {
          n += std::find(u.factors.begin(), u.factors.end(), f) != u.factors.end();
        }
        if (n > most) most = n, common = f;
      }
    }
    if (!common.empty()) {
      std::vector<Term> with, without;
      for (Term t : terms) {
        const auto at = std::find(t.factors.begin(), t.factors.end(), common);
        const bool has = at != t.factors.end();
        if (has) t.factors.erase(at);
        (has ? with : without).push_back(std::move(t));
      }
      const Text inner = Write(with);
      Text all{FactorText(common) + " * (" + inner.s + ")",
               inner.vec || common.back() == 'v'};
      if (!without.empty()) {
        const Text rest = Write(without);
        all = {all.s + " + " + rest.s, all.vec || rest.vec};
      }
      return all;
    }
    Text all{"", false};
    for (int constant = 0; constant < 2; ++constant) {
      for (const Term& t : terms) {
        if (t.factors.empty() != bool(constant)) continue;
        const bool minus = !t.factors.empty() && t.k.Is("-1.0");
        if (!all.s.empty()) all.s += minus ? " - " : " + ";
        else if (minus) all.s = "-";
        string product;
        for (const string& f : t.factors) {
          product += (product.empty() ? "" : " * ") + FactorText(f);
          all.vec |= f.back() == 'v';
        }
        if (product.empty() || (!t.k.Is("1.0") && !minus)) {
          product += (product.empty() ? "" : " * ") + Interpolate(t.k);
          all.vec |= t.k.vec;
        }
        all.s += product;
      }
    }
    return all;
  }

  Text Write(const Sum& s) { return Write(s.terms); }

  // Computes a sum in the fragment shader, clamped if it can need it.
  void Settle(Sum* s) {
    if (s->PerVertex() && !plain_) return;
    if (s->terms.size() == 1 && s->terms[0].k.Is("1.0") &&
        s->terms[0].factors.size() < 2 && !s->over && !s->under) {
      return;
    }
    Text t = Write(*s);
    string value = t.s;
    if (s->over) {
      if (s->cap.vec && !t.vec) t = {"vec3(" + t.s + ")", true};
      const string cap = Interpolate(s->cap);
      value = !s->under           ? "min(" + t.s + ", " + cap + ")"
              : s->cap.Is("1.0") ? "clamp(" + t.s + ", 0.0, 1.0)"
                                  : "min(max(" + t.s + ", 0.0), " + cap + ")";
    } else if (s->under) {
      value = "max(" + t.s + ", 0.0)";
    }
    const string id = Num(settled_);
    // A stage that reads its predecessor more than once settles it each time.
    const string same = string(t.vec ? "  vec3 c" : "  float f");
    for (size_t at = 0, next; at < out_.size(); at = next) {
      next = out_.find('\n', at) + 1;
      const size_t equals = out_.find(" = ", at);
      if (!out_.compare(at, same.size(), same) && equals < next &&
          !out_.compare(equals + 3, next - equals - 3, value + ";\n")) {
        const size_t number = at + same.size();
        *s = OfFactor(same.substr(same.size() - 1) + out_.substr(number, equals - number) +
                      (t.vec ? ".v" : ".s"));
        return;
      }
    }
    ++settled_;
    out_ += same + id + " = " + value + ";\n";
    *s = OfFactor(t.vec ? "c" + id + ".v" : "f" + id + ".s");
  }

  // Makes a per-vertex value one of the fragment shader's own.
  void Lift(Sum* s) {
    if (!s->PerVertex()) return Settle(s);
    const string id = Num(settled_++);
    const Text t = Write(*s);
    const string value = !s->over  ? t.s
                         : s->under ? "clamp(" + t.s + ", 0.0, 1.0)"
                                    : "min(" + t.s + ", 1.0)";
    out_ += string(t.vec ? "  vec3 c" : "  float f") + id + " = " + value + ";\n";
    *s = OfFactor(t.vec ? "c" + id + ".v" : "f" + id + ".s");
  }

  // Whether limiting to `r` and one would not be linear between vertices.
  static bool Bends(const Rate& r) { return !r.flat && !Unit(r); }

  void Exact(Sum* s) {
    if (s->over || s->under) Settle(s);
  }

  // a + b, neither with a clamp to come.
  Sum Add(const Sum& a, const Sum& b) {
    Sum s = a;
    for (const Term& t : b.terms) {
      const auto same = std::find_if(s.terms.begin(), s.terms.end(), [&](const Term& u) {
        return u.factors == t.factors;
      });
      if (same == s.terms.end()) {
        s.terms.push_back(t);
      } else {
        same->k = Plus(same->k, t.k);
      }
    }
    return s;
  }

  // The same where the caller clamps the result to one.
  Sum AddUnder1(Sum a, Sum b) {
    const auto open = [&](Sum* x, const Sum& y) {
      if (x->under) Settle(x);
      if (!x->over || x->cap.Is("1.0")) {  // y >= 0 can't undo that clamp
        x->over = false;
        x->cap = {};
      } else if (!carry_ || !y.PerVertex() || y.over || !x->cap.flat || !y.Value().flat) {
        Settle(x);
      }
    };
    open(&a, b);
    open(&b, a);
    if (b.over) std::swap(a, b);
    Sum s = Add(a, b);
    if (a.over) {
      s.cap = Limit(Plus(a.cap, b.Value()));
    } else {
      s.over = true;
    }
    return s;
  }

  Sum Scale(Sum s, const Rate& k) {
    if (s.over || s.under) {
      if (!k.Is("1.0") && (!carry_ || !(k.flat || s.cap.flat))) Settle(&s);
    }
    if (alpha_ && !k.flat &&
        std::any_of(s.terms.begin(), s.terms.end(), [](const Term& t) { return !t.k.flat; })) {
      Lift(&s);
    }
    std::vector<Term> kept;
    for (Term& t : s.terms) {
      t.k = Times(t.k, k);
      if (!t.k.Is("0.0")) kept.push_back(std::move(t));
    }
    s.terms = std::move(kept);
    if (s.over) s.cap = Times(s.cap, k);
    return s;
  }

  Sum Multiply(Sum a, Sum b) {
    if (b.PerVertex()) return Scale(std::move(a), b.Value());
    if (a.PerVertex()) return Scale(std::move(b), a.Value());
    Exact(&a);
    Exact(&b);
    if (a.terms.size() * b.terms.size() > 4) {
      Settle(a.terms.size() < b.terms.size() ? &b : &a);
    }
    Sum s;
    for (const Term& t : a.terms) {
      for (const Term& u : b.terms) {
        Term product{Times(t.k, u.k), t.factors};
        product.factors.insert(product.factors.end(), u.factors.begin(), u.factors.end());
        std::sort(product.factors.begin(), product.factors.end());
        if (product.k.Is("0.0")) continue;
        Sum one;
        one.terms.push_back(std::move(product));
        s = Add(s, one);
      }
    }
    return s;
  }

  // 1 - s
  Sum Complement(Sum s) {
    Exact(&s);
    if (s.PerVertex()) {
      const Rate v = s.Value();
      if (Literal(v)) return Of(Literal(2 - Halves(v)));
      Rate rest = Name("1.0 - " + v.s, v.vec, v.flat);
      rest.unit = true;
      return Of(rest);
    }
    for (Term& t : s.terms) t.k = Minus(t.k);
    return Add(Of({}), s);
  }

  // Applies the stage's scale and clamps to one what may be larger.
  Sum Finish(Sum s, uint32_t scale, bool under = false) {
    if (scale > 1) s = Scale(std::move(s), {Num(scale) + ".0"});
    s.under |= under;
    if (s.PerVertex() && !plain_) {
      Rate v = s.Value();
      if (alpha_ && !v.flat && (s.under || !Unit(v))) {
        s.over = true;
        Lift(&s);
        return s;
      }
      if (s.under && !v.Is("0.0")) {
        v = Name("clamp(" + v.s + ", 0.0, 1.0)", v.vec, v.flat);
        v.unit = true;
      }
      return Of(Limit(v));
    }
    if (s.over && Bends(s.cap)) {
      Settle(&s);
      s.over = true;
      s.cap = {};
    } else if (s.over) {
      s.cap = Limit(s.cap);
    } else {
      s.over = !Bounded(s);
    }
    size_t longest = 0;
    for (const Term& t : s.terms) longest = std::max(longest, t.factors.size());
    if (plain_ || s.terms.size() > 4 || longest > 3) Settle(&s);
    return s;
  }

  static bool Bounded(const Sum& s) { return s.terms.size() == 1 && Unit(s.terms[0].k); }

  Sum Combine(uint32_t op, Sum* x, uint32_t scale) {
    switch (op) {
      case 0:
        return Finish(x[0], scale);
      case 1:
        // One factor carries the scale, not every term of the product.
        for (uint32_t n = 0; n < 2 && scale > 1; ++n) {
          if (!x[n].PerVertex()) continue;
          x[n] = Scale(x[n], {Num(scale) + ".0"});
          scale = 1;
        }
        return Finish(Multiply(x[0], x[1]), scale);
      case 2:
        return Finish(AddUnder1(x[0], x[1]), scale);
      case 3: {
        Exact(&x[0]);
        Exact(&x[1]);
        Sum s = Add(Add(x[0], x[1]), Of(Literal(-1)));
        s.over = true;
        return FinishSigned(s, scale);
      }
      case 4: {
        Exact(&x[0]);
        Exact(&x[1]);
        const Sum rest = Complement(x[2]);
        Exact(&x[2]);
        return FinishMix(Add(Multiply(x[0], x[2]), Multiply(x[1], rest)), scale);
      }
      case 5:
        Exact(&x[0]);
        Exact(&x[1]);
        for (Term& t : x[1].terms) t.k = Minus(t.k);
        return FinishSigned(Add(x[0], x[1]), scale);
      case 8: {
        const Sum product = Multiply(x[0], x[1]);
        return Finish(AddUnder1(product, x[2]), scale);
      }
      case 9: {
        const Sum sum = Finish(AddUnder1(x[0], x[1]), 1);
        return Finish(Multiply(sum, x[2]), scale);
      }
      default:
        Fatal("unknown TEV operation", op);
    }
  }

  // Clamps a * n to [0, 1].
  Sum FinishSigned(Sum s, uint32_t scale) {
    for (Term& t : s.terms) t.k = Times(t.k, {Num(scale) + ".0"});
    s.over = s.over || scale > 1;
    s.cap = {};
    return Finish(std::move(s), 1, true);
  }

  // A mix of values in [0, 1] stays there.
  Sum FinishMix(Sum s, uint32_t scale) {
    if (scale > 1 || s.PerVertex()) return Finish(std::move(s), scale);
    s = Finish(std::move(s), 1);
    s.over = false;
    return s;
  }

  // ---- The combiner.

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

  Value Get(uint32_t source, uint32_t stage) {
    const auto texel = [](const string& name) {
      return Value{OfFactor(name + ".v"), OfFactor(name + ".a")};
    };
    const auto vertex = [](const string& rgb, const string& a) {
      return Value{Of({rgb, true, false, true}),
                   Of(a == "1.0" ? Rate{} : Rate{a, false, false, true})};
    };
    const auto constant = [](const string& name) {
      return Value{Of({name + ".rgb", true, true, true}),
                   Of({name + ".a", false, true, true})};
    };
    switch (source) {
      case kPrimaryColor:
        return vertex("cl.rgb", "cl.a");
      case kPrimaryFragment:
      case kSecondaryFragment: {
        const bool first = source == kPrimaryFragment;
        if (!key_.lights.count) return {};
        if (!plan_.bits) return texel(first ? "primary_fragment" : "secondary_fragment");
        if (first && ShadesNormalMap(key_.lights, plan_, use_)) {
          if (!bump_) {
            bump_ = true;
            out_ += "  float fb = max(dot(vec3(tex" + Num(Bits(key_.lights.config, 22, 2)) +
                    ".rg, 1.0), " + Interpolate({"lb", true, false}) + "), 0.0);\n";
          }
          Value v = vertex("lp", key_.lights.config & 4 ? "la" : "1.0");
          v.rgb = Add(Of({"u_lamb", true, true}),
                      Multiply(Of({"u_ldif", true, true}), OfFactor("fb.s")));
          v.rgb.over = true;
          return v;
        }
        return vertex(first ? "lp" : "ls",
                      key_.lights.config & (first ? 4 : 8) ? "la" : "1.0");
      }
      case kTexture0:
        return texel("tex0");
      case kTexture1:
        return texel("tex1");
      case kTexture2:
        return texel("tex2");
      case kPreviousBuffer:
        return buffer_;
      case kConstant:
        return constant("u_const[" + Num(stage) + "]");
      case kPrevious:
        return previous_;
      default:
        RDebug::Printf(GAME_TAG " gpu TEV source %u in stage %u", source, stage);
        Fatal("unsupported TEV source", source);
    }
  }

  Sum Color(uint32_t modifier, uint32_t source, uint32_t stage) {
    Value v = Get(source, stage);
    // 0/1 color, 2/3 alpha, 4/5 red, 8/9 green, 12/13 blue; odd = 1 - x.
    Sum s;
    switch (modifier >> 1) {
      case 0:
        s = std::move(v.rgb);
        break;
      case 1:
        s = std::move(v.a);
        break;
      case 2:
      case 4:
      case 6:
        s = Channel(std::move(v.rgb), (modifier >> 1) / 2 - 1);
        break;
      default:
        Fatal("unknown TEV color modifier", modifier);
    }
    return modifier & 1 ? Complement(std::move(s)) : s;
  }

  Sum Alpha(uint32_t modifier, uint32_t source, uint32_t stage) {
    Value v = Get(source, stage);
    const uint32_t channel = modifier >> 1;
    Sum s = channel ? Channel(std::move(v.rgb), channel - 1) : std::move(v.a);
    return modifier & 1 ? Complement(std::move(s)) : s;
  }

  void Stage(uint32_t i) {
    const uint32_t* s = key_.stage[i];
    if (!PassThrough(s)) {
      const uint32_t color_op = Bits(s[2], 0, 4);
      const uint32_t alpha_op = Bits(s[2], 16, 4);
      const uint32_t color_scale = 1u << Bits(s[3], 0, 2);
      const uint32_t alpha_scale = 1u << Bits(s[3], 16, 2);
      Sum x[3], y[3];
      for (uint32_t n = 0; n < Arity(color_op); ++n) {
        x[n] = Color(Bits(s[1], 4 * n, 4), Bits(s[0], 4 * n, 4), i);
      }
      if (color_op != 7) {
        for (uint32_t n = 0; n < Arity(alpha_op); ++n) {
          y[n] = Alpha(Bits(s[1], 12 + 4 * n, 3), Bits(s[0], 16 + 4 * n, 4), i);
        }
      }
      Value next;
      Sum dot;
      if (color_op == 6 || color_op == 7) {  // Dot3_RGB(A)
        dot = Dot(x);
        next.rgb = Finish(dot, color_scale);
      } else {
        next.rgb = Combine(color_op, x, color_scale);
      }
      if (color_op == 7) {
        // The unscaled dot product, see MakeFragmentKey.
        next.a = Finish(dot, alpha_scale);
      } else {
        if (alpha_op == 6 || alpha_op == 7) {
          Fatal("TEV alpha dot product", alpha_op);
        }
        alpha_ = true;
        next.a = Combine(alpha_op, y, alpha_scale);
        alpha_ = false;
      }
      previous_ = std::move(next);
    }
    if (!Uses(kPreviousBuffer) || i == 5) {
      return;
    }
    buffer_ = next_buffer_;
    if (i < 4) {
      if (key_.buffer_update & (1u << (8 + i))) {
        next_buffer_.rgb = previous_.rgb;
      }
      if (key_.buffer_update & (1u << (12 + i))) {
        next_buffer_.a = previous_.a;
      }
    }
  }

  // clamp(4 * dot(a - 0.5, b - 0.5), 0, 1)
  Sum Dot(Sum* x) {
    Exact(&x[0]);
    Exact(&x[1]);
    const auto text = [](const Text& t) {
      return "dot(vec3(" + t.s + " - 0.5)";
    };
    const auto whole = [&](const string& a, const string& b) {
      return "clamp(" + text({a, true}) + ", vec3(" + b + " - 0.5)) * 4.0, 0.0, 1.0)";
    };
    if (x[0].PerVertex() && x[1].PerVertex() && !plain_) {
      const Rate a = x[0].Value(), b = x[1].Value();
      Rate all = Name(whole(a.s, b.s), false, a.flat && b.flat);
      all.unit = true;
      return Of(all);
    }
    const string a = Write(x[0]).s, b = Write(x[1]).s, id = Num(settled_++);
    out_ += "  float f" + id + " = " + whole(a, b) + ";\n";
    return OfFactor("f" + id + ".s");
  }

  // u_fog* holds the fog factor over depth (see SetFog).
  void Fog() {
    if (!key_.fog) {
      return;
    }
    if ((key_.fog & 7) == 7) {
      Exact(&previous_.a);
      const string depth =
          key_.fog & 0x10000 ? "1.0 - gl_FragCoord.z" : "gl_FragCoord.z";
      const string input = (key_.fog & 8) ? depth : Write(previous_.a).s;
      Exact(&previous_.rgb);
      out_ += "  float density = clamp((" + input +
              ") * u_gas.x,0.,1.);\n"
              "  density *= exp2(-u_gas.y*density);\n"
              "  vec3 gas = texture2D(u_fog,vec2(density,0.5)).rgb;\n"
              "  vec3 c99 = mix(vec3(" + Write(previous_.rgb).s + "),gas,density);\n";
      previous_.rgb = OfFactor("c99.v");
      return;
    }
    const Rate fog{"fg", false, false, true};
    const Rate color{"u_fog_color", true, true, true};
    const Rate rest = Name("1.0 - fg", false, false);
    Sum& rgb = previous_.rgb;
    if (rgb.under || !carry_) Exact(&rgb);
    if (plain_) Settle(&rgb);
    const Rate added = Times(color, rest);
    rgb = Scale(rgb, fog);
    if (rgb.over) rgb.cap = Plus(rgb.cap, added);
    rgb = Add(rgb, Of(added));
  }

  // Discards when round(alpha * 255) fails the comparison. The reference
  // uniform is the alpha between passing and failing (see AlphaReference).
  void AlphaTest() {
    if (key_.alpha_func == 1) {
      return;
    }
    if (key_.alpha_func > 7) {
      Fatal("unknown alpha test function", key_.alpha_func);
    }
    if (key_.alpha_func < 4) {
      Exact(&previous_.a);
      out_ += "  if (floor(" + Write(previous_.a).s + " * 255.0 + 0.5) " +
              (key_.alpha_func == 2 ? "!=" : "==") + " u_alpha_ref) discard;\n";
      return;
    }
    if (!previous_.a.PerVertex()) Settle(&previous_.a);
    out_ += "  if (" + Write(previous_.a).s + (key_.alpha_func < 6 ? " >= " : " < ") +
            "u_alpha_ref) discard;\n";
  }

  // ---- Output.

  static bool Mentions(const string& text, const string& name) {
    const auto word = [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; };
    for (size_t at = 0; (at = text.find(name, at)) != string::npos; at += name.size()) {
      const size_t end = at + name.size();
      if ((!at || !word(text[at - 1])) && (end == text.size() || !word(text[end]))) return true;
    }
    return false;
  }

  // Definitions of the named values that `uses` needs, in order.
  string Definitions(string uses) const {
    string body;
    for (size_t i = named_.size(); i-- > 0;) {
      const string name = "k" + Num(i);
      if (!Mentions(uses, name)) continue;
      const Named& n = named_[i];
      body = (n.vec ? "  vec3 " : "  float ") + name + " = " + n.expression + ";\n" + body;
      uses += " " + n.expression;
    }
    return body;
  }

  // Removes definitions nothing after them reads.
  void DropUnused() {
    std::vector<string> lines;
    for (size_t at = 0; at < out_.size();) {
      const size_t end = out_.find('\n', at) + 1;
      lines.push_back(out_.substr(at, end - at));
      at = end;
    }
    string after;
    for (auto it = lines.rbegin(); it != lines.rend(); ++it) {
      const size_t type = it->find_first_not_of(' ');
      const size_t name = it->find(' ', type) + 1, end = it->find(' ', name);
      if ((!it->compare(type, 6, "float ") || !it->compare(type, 3, "vec")) &&
          end != string::npos && !it->compare(end, 3, " = ") &&
          !Mentions(after, it->substr(name, end - name))) {
        continue;
      }
      after = *it + after;
    }
    out_ = after;
  }

  string Constants() const { return Definitions(fragment_names_); }

  void WriteVertex(VertexTail* tail) {
    string writes;
    for (size_t i = 0; i < slots_.size(); ++i) {
      auto& parts = slots_[i].parts;
      if (!slots_[i].vec && parts.size() == 1) parts.push_back("0.0");  // .r needs a vector
      const string name = "m" + Num(i);
      const size_t size = (slots_[i].vec ? 2 : 0) + parts.size();
      const string type = "vec" + Num(size);
      varyings_ += "varying " + type + " " + name + ";\n";
      writes += "  " + name + " = " + (parts.size() > 1 ? type + "(" : "");
      for (size_t c = 0; c < parts.size(); ++c) writes += (c ? ", " : "") + parts[c];
      writes += parts.size() > 1 ? ");\n" : ";\n";
    }
    string body = Definitions(writes) + writes;
    if (Mentions(body, "fg")) {
      // Behind the camera counts as nearest, not as past the far end.
      body = string("  float fz = clamp((u_depth.x * p.z + u_depth.y * p.w) / "
                    "max(p.w, 0.0001), 0.0, 1.0);\n") +
             (key_.fog & 0x10000 ? "  fz = 1.0 - fz;\n" : "") +
             "  float fg = u_fogb + dot(u_fogt[2], clamp(fz * u_fogt[0] + "
             "u_fogt[1], 0.0, 1.0));\n" + body;
    }
    if (Mentions(body, "cl")) tail->varyings |= kVaryColor;
    if (plan_.bits) {
      const LightUse use{Mentions(body, "lp"), Mentions(body, "la"), Mentions(body, "ls"),
                         Mentions(body, "la")};
      const LightPlan plan = PlanLight(key_.lights, use);
      body = VertexLight(key_.lights, plan, use, bump_, &tail->varyings) + body;
      tail->light = plan;
    } else if (key_.lights.count) {
      tail->varyings |= kVaryTangent | kVaryView;
      varyings_ += "varying vec4 v_quat;\nvarying vec3 v_view;\n";
      body += "  v_quat = lq;\n  v_view = lW;\n";
    }
    tail->body = body;
    tail->declarations = varyings_ + Uniforms(body);
  }

  // Shared by both stages, so the vertex shader spells out the precision.
  static string Uniforms(const string& body) {
    static const char* const kUniforms[][2] = {
        {"u_const", "vec4 u_const[6]"},   {"u_buffer_color", "vec4 u_buffer_color"},
        {"u_fog_color", "vec3 u_fog_color"}, {"u_alpha_ref", "float u_alpha_ref"},
        {"u_border", "vec4 u_border[3]"}, {"u_gas", "vec2 u_gas"},
        {"u_fogb", "float u_fogb"},       {"u_fogt", "highp vec4 u_fogt[3]"},
        {"u_lpos", "highp vec3 u_lpos"},  {"u_lamb", "vec3 u_lamb"},
        {"u_ldif", "vec3 u_ldif"},        {"u_spec0", "vec3 u_spec0"},
        {"u_spec1", "vec3 u_spec1"},      {"u_lutb", "vec3 u_lutb"},
        {"u_lut0", "highp vec4 u_lut0[3]"}, {"u_lut1", "highp vec4 u_lut1[3]"},
        {"u_lut2", "highp vec4 u_lut2[3]"},
    };
    string s;
    for (const auto& [name, declaration] : kUniforms) {
      if (!Mentions(body, name)) continue;
      const string d = declaration;
      s += (d.starts_with("highp") ? "uniform " : "uniform mediump ") + d + ";\n";
    }
    return s;
  }

  string Declarations(const VertexTail& tail) {
    string s = "precision mediump float;\n";
    if (key_.texture_config & 1) {
      s += key_.tex0_type == 1 ? "uniform samplerCube u_tex0;\n"
                               : "uniform sampler2D u_tex0;\n";
    }
    if (key_.texture_config & 2) s += "uniform sampler2D u_tex1;\n";
    if (key_.texture_config & 4) s += "uniform sampler2D u_tex2;\n";
    if (tail.varyings & 1) s += "varying vec4 v_tc0;\n";
    if (tail.varyings & 6) s += "varying vec4 v_tc12;\n";
    if ((key_.fog & 7) == 7) s += "uniform sampler2D u_fog;\n";
    s += varyings_ + Uniforms(Constants() + out_);
    if (key_.lights.count && !plan_.bits) {
      s += R"(uniform sampler2D u_lights;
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
    return s;
  }

  struct Slot {
    bool vec;  // a vec3 and maybe a float, or up to four floats
    std::vector<string> parts;
  };

  const FragmentKey& key_;
  const uint32_t sources_;
  const LightUse use_;
  const LightPlan plan_;
  const bool carry_, plain_;
  bool alpha_ = false;  // combining alpha
  bool bump_ = false;
  Value previous_, buffer_,
      next_buffer_{Of({"u_buffer_color.rgb", true, true, true}),
                   Of({"u_buffer_color.a", false, true, true})};
  std::vector<Named> named_;
  std::vector<Slot> slots_;
  unsigned settled_ = 0;
  string fragment_names_, varyings_;
  string out_;
};

}  // namespace

bool FragmentKey::operator==(const FragmentKey& other) const {
  // Compared once or more per draw, and the SDK's memcmp goes byte by byte.
  static_assert(sizeof(*this) % 4 == 0 && alignof(FragmentKey) == 4);
  const auto* a = reinterpret_cast<const uint32_t*>(this);
  const auto* b = reinterpret_cast<const uint32_t*>(&other);
  for (size_t i = 0; i < sizeof(*this) / 4; ++i) {
    if (a[i] != b[i]) return false;
  }
  return true;
}

namespace {

// Drops what a lit material switches off and returns the sources left. Most of
// a frame's draws repeat a few materials, so the answers are kept.
uint32_t ReduceLit(const uint32_t* regs, FragmentKey* key) {
  struct Entry {
    FragmentKey from, to;
    uint32_t sources;
  };
  static_assert(sizeof(FragmentKey) % 4 == 0);
  static Entry entries[64];
  uint32_t black = 0;
  for (uint32_t i = 0; i < 6; ++i) {
    if (!(regs[kStageBase[i] + 3] & 0xFFFFFF)) black |= 1u << i;
  }
  key->border = black;  // not filled in yet
  uint32_t hash = black + key->texture_config + key->lights.config;
  for (const auto& s : key->stage) hash = (hash ^ s[0] ^ s[1] ^ s[2] ^ s[3]) * 0x9E3779B1u;
  Entry& entry = entries[hash >> 26];
  if (!entry.from.lights.count || !(entry.from == *key)) {
    entry.from = *key;
    key->border = 0;
    for (uint32_t i = 0; i < 6; ++i) {
      if (black >> i & 1) DropBlack(key->stage[i]);
    }
    const LightUse use = UseOfLight(*key);
    if (!use.primary && !use.primary_alpha && !use.secondary && !use.secondary_alpha) {
      key->lights = {};
    }
    entry.sources = Sources(*key);
    entry.to = *key;
  }
  *key = entry.to;
  return entry.sources;
}

}  // namespace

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
  const uint32_t sources = key.lights.count ? ReduceLit(regs, &key) : Sources(key);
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

uint32_t HashFragmentKey(const FragmentKey& key) {
  const auto* p = reinterpret_cast<const uint8_t*>(&key);
  uint32_t h = 2166136261u;
  for (size_t i = 0; i < sizeof(key); ++i) {
    h = (h ^ p[i]) * 16777619u;
  }
  return h;
}

std::string GenerateFragmentShader(const FragmentKey& key, VertexTail* tail) {
  std::string fragment;
  if (!Generator(key, Generator::kCarry).Run(&fragment, tail) &&
      !Generator(key, Generator::kExact).Run(&fragment, tail) &&
      !Generator(key, Generator::kPlain).Run(&fragment, tail)) {
    Fatal("material needs too many varyings", HashFragmentKey(key));
  }
  return fragment;
}

float AlphaReference(uint32_t func, uint32_t reference) {
  // Greater and less-or-equal separate at the upper edge of the reference.
  if (func < 4) return reference;
  return (reference + (func == 5 || func == 6 ? 0.5f : -0.5f)) / 255;
}

}  // namespace ctr::gpu
