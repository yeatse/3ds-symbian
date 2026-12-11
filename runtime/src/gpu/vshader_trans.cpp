// PICA200 vertex shader translation. Control flow is rebuilt from the
// structured scopes the ISA encodes: IF/CALL/LOOP carry their ranges, CALLs
// are inlined, uniform branches are resolved from the key, conditional
// forward jumps become if blocks.

#include "gpu/vshader_trans.h"

#include <e32debug.h>

#include <cstdarg>
#include <cstdio>

#include "runtime.h"

namespace oot3d::gpu {

namespace {

using std::string;
using std::uint32_t;

enum Op : uint32_t {
  kAdd = 0x00,
  kDp3 = 0x01,
  kDp4 = 0x02,
  kDph = 0x03,
  kDst = 0x04,
  kEx2 = 0x05,
  kLg2 = 0x06,
  kMul = 0x08,
  kSge = 0x09,
  kSlt = 0x0A,
  kFlr = 0x0B,
  kMax = 0x0C,
  kMin = 0x0D,
  kRcp = 0x0E,
  kRsq = 0x0F,
  kMova = 0x12,
  kMov = 0x13,
  kDphi = 0x18,
  kDsti = 0x19,
  kSgei = 0x1A,
  kSlti = 0x1B,
  kBreak = 0x20,
  kNop = 0x21,
  kEnd = 0x22,
  kBreakc = 0x23,
  kCall = 0x24,
  kCallc = 0x25,
  kCallu = 0x26,
  kIfu = 0x27,
  kIfc = 0x28,
  kLoop = 0x29,
  kJmpc = 0x2C,
  kJmpu = 0x2D,
  kCmp = 0x2E,  // and 0x2F
  kMadi = 0x30,  // 0x30-0x37
  kMad = 0x38,   // 0x38-0x3F
};

// Rasterizer semantics of SH_OUTMAP bytes.
enum Semantic : uint32_t {
  kPosX = 0,
  kQuatX = 4,
  kColorR = 8,
  kTc0U = 12,
  kTc0V = 13,
  kTc1U = 14,
  kTc1V = 15,
  kTc0W = 16,
  kViewX = 18,
  kTc2U = 22,
  kTc2V = 23,
  kSemanticCount = 24,
};

uint32_t Bits(uint32_t v, uint32_t pos, uint32_t len) {
  return (v >> pos) & ((1u << len) - 1);
}

string Format(const char* fmt, ...) __attribute__((format(printf, 1, 2)));

string Format(const char* fmt, ...) {
  char buf[256];
  va_list args;
  va_start(args, fmt);
  vsnprintf(buf, sizeof(buf), fmt, args);
  va_end(args);
  return buf;
}

class Translator {
 public:
  explicit Translator(const VertexShaderKey& key) : key_(key) {}

  string Run() {
    body_.reserve(8192);
    Emit(key_.entry, kShaderCodeWords, 1);
    string out;
    out.reserve(body_.size() + 2048);
    out += "uniform vec4 c[96];\nuniform vec2 u_depth;\n";
    for (uint32_t i = 0; i < 16; ++i) {
      if (key_.input_mask & (1u << i)) {
        out += Format("attribute vec4 v%u;\n", i);
      }
    }
    out +=
        "varying vec4 v_color;\nvarying vec4 v_tc0;\nvarying vec4 v_tc12;\n"
        "varying vec4 v_quat;\nvarying vec3 v_view;\n";
    for (uint32_t i = 0; i < 16; ++i) {
      out += Format("vec4 r%u = vec4(0.0);\nvec4 o%u = vec4(0.0);\n", i, i);
    }
    out += "ivec2 a0 = ivec2(0);\nint aL = 0;\nbvec2 cc = bvec2(false);\n";
    out += "void run() {\n";
    out += body_;
    out += "}\n";
    out += "void main() {\n  run();\n";
    Outputs(&out);
    out += "}\n";
    return out;
  }

 private:
  void Line(int depth, const string& text) {
    body_.append(static_cast<size_t>(depth) * 2, ' ');
    body_ += text;
    body_ += '\n';
  }

  // A 5- or 7-bit source register with an optional address register.
  string Register(uint32_t reg, uint32_t address) {
    if (reg < 0x10) {
      if (key_.input_mask & (1u << reg)) {
        return Format("v%u", reg);
      }
      return "vec4(0.0)";
    }
    if (reg < 0x20) {
      return Format("r%u", reg - 0x10);
    }
    const uint32_t index = reg - 0x20;
    if (index >= kFloatUniforms) {
      Fatal("vertex shader reads a float uniform past c95", reg);
    }
    switch (address) {
      case 0:
        return Format("c[%u]", index);
      case 1:
        return Format("c[%u + a0.x]", index);
      case 2:
        return Format("c[%u + a0.y]", index);
      default:
        return Format("c[%u + aL]", index);
    }
  }

  // Source n (1-3) of a swizzle pattern.
  string Source(uint32_t reg, uint32_t address, uint32_t pattern, int n) {
    static const uint32_t kNegate[] = {4, 13, 22};
    static const uint32_t kSelector[] = {5, 14, 23};
    const uint32_t selector = Bits(pattern, kSelector[n - 1], 8);
    string s = "(";
    if (pattern & (1u << kNegate[n - 1])) {
      s += '-';
    }
    s += Register(reg, address);
    s += '.';
    for (int i = 0; i < 4; ++i) {
      s += "xyzw"[(selector >> (6 - 2 * i)) & 3];
    }
    s += ')';
    return s;
  }

  void Store(int depth, uint32_t dest, uint32_t pattern, const string& value) {
    string mask;
    for (int i = 0; i < 4; ++i) {
      if (pattern & (8u >> i)) {
        mask += "xyzw"[i];
      }
    }
    if (mask.empty()) {
      return;
    }
    string target;
    if (dest < 0x10) {
      target = Format("o%u", dest);
    } else if (dest < 0x20) {
      target = Format("r%u", dest - 0x10);
    } else {
      Fatal("vertex shader writes past the temporaries", dest);
    }
    Line(depth, target + "." + mask + " = (" + value + ")." + mask + ";");
  }

  string Condition(uint32_t word) {
    const string x = word & (1u << 25) ? "cc.x" : "!cc.x";
    const string y = word & (1u << 24) ? "cc.y" : "!cc.y";
    switch (Bits(word, 22, 2)) {
      case 0:
        return "(" + x + " || " + y + ")";
      case 1:
        return "(" + x + " && " + y + ")";
      case 2:
        return "(" + x + ")";
      default:
        return "(" + y + ")";
    }
  }

  bool BoolUniform(uint32_t word) {
    return key_.bools & (1u << Bits(word, 22, 4));
  }

  void Arithmetic(int depth, uint32_t word, uint32_t op) {
    const uint32_t pattern = key_.swizzle[Bits(word, 0, 7)];
    const bool inverted = op >= kDphi && op <= kSlti;
    const uint32_t address = Bits(word, 19, 2);
    string a, b;
    if (inverted) {
      a = Source(Bits(word, 14, 5), 0, pattern, 1);
      b = Source(Bits(word, 7, 7), address, pattern, 2);
    } else {
      a = Source(Bits(word, 12, 7), address, pattern, 1);
      b = Source(Bits(word, 7, 5), 0, pattern, 2);
    }
    const uint32_t dest = Bits(word, 21, 5);
    switch (op) {
      case kAdd:
        return Store(depth, dest, pattern, a + " + " + b);
      case kMul:
        return Store(depth, dest, pattern, a + " * " + b);
      case kDp3:
        return Store(depth, dest, pattern, "vec4(dot(" + a + ".xyz, " + b + ".xyz))");
      case kDp4:
        return Store(depth, dest, pattern, "vec4(dot(" + a + ", " + b + "))");
      case kDph:
      case kDphi:
        return Store(depth, dest, pattern,
                     "vec4(dot(vec4(" + a + ".xyz, 1.0), " + b + "))");
      case kDst:
      case kDsti:
        return Store(depth, dest, pattern,
                     "vec4(1.0, " + a + ".y * " + b + ".y, " + a + ".z, " + b + ".w)");
      case kEx2:
        return Store(depth, dest, pattern, "vec4(exp2(" + a + ".x))");
      case kLg2:
        return Store(depth, dest, pattern, "vec4(log2(" + a + ".x))");
      case kSge:
      case kSgei:
        return Store(depth, dest, pattern, "vec4(greaterThanEqual(" + a + ", " + b + "))");
      case kSlt:
      case kSlti:
        return Store(depth, dest, pattern, "vec4(lessThan(" + a + ", " + b + "))");
      case kFlr:
        return Store(depth, dest, pattern, "floor(" + a + ")");
      case kMax:
        return Store(depth, dest, pattern, "max(" + a + ", " + b + ")");
      case kMin:
        return Store(depth, dest, pattern, "min(" + a + ", " + b + ")");
      case kRcp:
        return Store(depth, dest, pattern, "vec4(1.0 / " + a + ".x)");
      case kRsq:
        return Store(depth, dest, pattern, "vec4(inversesqrt(" + a + ".x))");
      case kMov:
        return Store(depth, dest, pattern, a);
      case kMova:
        if (pattern & 8) {
          Line(depth, "a0.x = int(" + a + ".x);");
        }
        if (pattern & 4) {
          Line(depth, "a0.y = int(" + a + ".y);");
        }
        return;
      default:
        RDebug::Printf("OOT3D vs unsupported opcode 0x%02x word 0x%08x", op, word);
        Fatal("unsupported vertex shader instruction", word);
    }
  }

  void Compare(int depth, uint32_t word) {
    static const char* const kOps[] = {"==", "!=", "<", "<=", ">", ">="};
    const uint32_t pattern = key_.swizzle[Bits(word, 0, 7)];
    const string a = Source(Bits(word, 12, 7), Bits(word, 19, 2), pattern, 1);
    const string b = Source(Bits(word, 7, 5), 0, pattern, 2);
    const uint32_t ops[2] = {Bits(word, 24, 3), Bits(word, 21, 3)};
    for (int i = 0; i < 2; ++i) {
      if (ops[i] > 5) {
        Fatal("unknown vertex shader compare", word);
      }
      const char c = "xy"[i];
      Line(depth, Format("cc.%c = %s.%c %s %s.%c;", c, a.c_str(), c, kOps[ops[i]],
                         b.c_str(), c));
    }
  }

  void MultiplyAdd(int depth, uint32_t word, bool inverted) {
    const uint32_t pattern = key_.swizzle[Bits(word, 0, 5)];
    const uint32_t address = Bits(word, 22, 2);
    const string a = Source(Bits(word, 17, 5), 0, pattern, 1);
    string b, c;
    if (inverted) {
      b = Source(Bits(word, 12, 5), 0, pattern, 2);
      c = Source(Bits(word, 5, 7), address, pattern, 3);
    } else {
      b = Source(Bits(word, 10, 7), address, pattern, 2);
      c = Source(Bits(word, 5, 5), 0, pattern, 3);
    }
    Store(depth, Bits(word, 24, 5), pattern, a + " * " + b + " + " + c);
  }

  // Emits [pc, end). Stops early at END, which returns from run().
  void Emit(uint32_t pc, uint32_t end, int depth) {
    if (depth > 24) {
      Fatal("vertex shader nesting too deep", pc);
    }
    while (pc < end) {
      const uint32_t word = key_.code[pc];
      const uint32_t op = word >> 26;
      const uint32_t dest = Bits(word, 10, 12);
      const uint32_t num = Bits(word, 0, 8);
      if (op >= kMad) {
        MultiplyAdd(depth, word, false);
      } else if (op >= kMadi) {
        MultiplyAdd(depth, word, true);
      } else if (op < kBreak) {
        Arithmetic(depth, word, op);
      } else {
        switch (op) {
          case kNop:
            break;
          case kEnd:
            Line(depth, "return;");
            if (depth == 1) {
              return;
            }
            break;
          case kBreak:
            Line(depth, "break;");
            break;
          case kBreakc:
            Line(depth, "if " + Condition(word) + " break;");
            break;
          case kCall:
            Emit(dest, dest + num, depth);
            break;
          case kCallu:
            if (BoolUniform(word)) {
              Emit(dest, dest + num, depth);
            }
            break;
          case kCallc:
            Line(depth, "if " + Condition(word) + " {");
            Emit(dest, dest + num, depth + 1);
            Line(depth, "}");
            break;
          case kIfu:
            if (BoolUniform(word)) {
              Emit(pc + 1, dest, depth);
            } else {
              Emit(dest, dest + num, depth);
            }
            pc = dest + num;
            continue;
          case kIfc:
            Line(depth, "if " + Condition(word) + " {");
            Emit(pc + 1, dest, depth + 1);
            if (num) {
              Line(depth, "} else {");
              Emit(dest, dest + num, depth + 1);
            }
            Line(depth, "}");
            pc = dest + num;
            continue;
          case kLoop: {
            const uint32_t loop = key_.ints[Bits(word, 22, 2)];
            const int counter = depth;
            Line(depth, Format("aL = %u;", Bits(loop, 8, 8)));
            Line(depth, Format("for (int i%d = 0; i%d <= %u; ++i%d) {", counter, counter,
                               Bits(loop, 0, 8), counter));
            Emit(pc + 1, dest + 1, depth + 1);
            Line(depth + 1, Format("aL += %d;", static_cast<int8_t>(Bits(loop, 16, 8))));
            Line(depth, "}");
            pc = dest + 1;
            continue;
          }
          case kJmpu:
          case kJmpc:
            if (dest <= pc || dest > end) {
              RDebug::Printf("OOT3D vs jump at %u to %u, scope end %u", pc, dest, end);
              Fatal("vertex shader jump leaves its scope", word);
            }
            if (op == kJmpu) {
              if (BoolUniform(word) == !(num & 1)) {
                pc = dest;
                continue;
              }
              break;
            }
            Line(depth, "if (!" + Condition(word) + ") {");
            Emit(pc + 1, dest, depth + 1);
            Line(depth, "}");
            pc = dest;
            continue;
          default:
            if ((op & ~1u) == kCmp) {
              Compare(depth, word);
              break;
            }
            RDebug::Printf("OOT3D vs unsupported opcode 0x%02x at %u", op, pc);
            Fatal("unsupported vertex shader instruction", word);
        }
      }
      ++pc;
    }
  }

  void Outputs(string* out) {
    string semantic[kSemanticCount];
    uint32_t k = 0;
    for (uint32_t reg = 0; reg < 16; ++reg) {
      if (!(key_.output_mask & (1u << reg))) {
        continue;
      }
      if (k >= 7) {
        Fatal("more than 7 vertex shader outputs", key_.output_mask);
      }
      for (uint32_t i = 0; i < 4; ++i) {
        const uint32_t s = Bits(key_.outmap[k], 8 * i, 5);
        if (s < kSemanticCount) {
          semantic[s] = Format("o%u.%c", reg, "xyzw"[i]);
        }
      }
      ++k;
    }
    auto get = [&](uint32_t s, const char* fallback) {
      return semantic[s].empty() ? string(fallback) : semantic[s];
    };
    *out += "  vec4 p = vec4(" + get(kPosX, "0.0") + ", " + get(kPosX + 1, "0.0") + ", " +
            get(kPosX + 2, "0.0") + ", " + get(kPosX + 3, "1.0") + ");\n";
    // PICA clips 0 >= z >= -w and maps depth with u_depth; this lands the
    // mapped depth range on GL's [-w, w].
    *out +=
        "  gl_Position = vec4(p.xy, 2.0 * (u_depth.x * p.z + u_depth.y * p.w) - p.w, "
        "p.w);\n";
    *out += "  v_color = min(abs(vec4(" + get(kColorR, "0.0") + ", " + get(kColorR + 1, "0.0") +
            ", " + get(kColorR + 2, "0.0") + ", " + get(kColorR + 3, "0.0") +
            ")), vec4(1.0));\n";
    *out += "  v_tc0 = vec4(" + get(kTc0U, "0.0") + ", " + get(kTc0V, "0.0") + ", " +
            get(kTc0W, "0.0") + ", 0.0);\n";
    *out += "  v_tc12 = vec4(" + get(kTc1U, "0.0") + ", " + get(kTc1V, "0.0") + ", " +
            get(kTc2U, "0.0") + ", " + get(kTc2V, "0.0") + ");\n";
    *out += "  v_quat = vec4(" + get(kQuatX, "0.0") + ", " + get(kQuatX + 1, "0.0") + ", " +
            get(kQuatX + 2, "0.0") + ", " + get(kQuatX + 3, "0.0") + ");\n";
    *out += "  v_view = vec3(" + get(kViewX, "0.0") + ", " + get(kViewX + 1, "0.0") + ", " +
            get(kViewX + 2, "0.0") + ");\n";
  }

  const VertexShaderKey& key_;
  string body_;
};

}  // namespace

string TranslateVertexShader(const VertexShaderKey& key) {
  return Translator(key).Run();
}

}  // namespace oot3d::gpu
