// PICA200 vertex shader translation. Control flow is rebuilt from the
// structured scopes the ISA encodes: IF/CALL/LOOP carry their ranges, CALLs
// are inlined, uniform branches are resolved from the key, conditional
// forward jumps become if blocks.

#include "game.h"
#include "gpu/vshader_trans.h"

#include "gpu/lighting.h"

#include <e32debug.h>

#include <cctype>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <vector>

#include "runtime.h"

namespace ctr::gpu {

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

bool IsIdentChar(char ch) {
  return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
         (ch >= '0' && ch <= '9') || ch == '_';
}

bool IsDigit(char ch) { return ch >= '0' && ch <= '9'; }

uint8_t LaneMaskBits(char ch) {
  switch (ch) {
    case 'x':
      return 1;
    case 'y':
      return 2;
    case 'z':
      return 4;
    case 'w':
      return 8;
    default:
      return 0;
  }
}

bool HasIdentifier(const string& text, const string& ident) {
  size_t pos = 0;
  while ((pos = text.find(ident, pos)) != string::npos) {
    const bool left_ok = pos == 0 || !IsIdentChar(text[pos - 1]);
    const size_t end = pos + ident.size();
    const bool right_ok = end == text.size() || !IsIdentChar(text[end]);
    if (left_ok && right_ok) {
      return true;
    }
    pos = end;
  }
  return false;
}

size_t FindMatchingParen(const string& text, size_t open_idx) {
  int depth = 0;
  for (size_t i = open_idx; i < text.size(); ++i) {
    if (text[i] == '(') {
      ++depth;
    } else if (text[i] == ')') {
      --depth;
      if (depth == 0) {
        return i;
      }
    }
  }
  return string::npos;
}

string TrimSpaces(const string& s) {
  size_t a = 0;
  while (a < s.size() && s[a] == ' ') {
    ++a;
  }
  size_t b = s.size();
  while (b > a && s[b - 1] == ' ') {
    --b;
  }
  return s.substr(a, b - a);
}

void UnwrapVec4Scalar(string* line) {
  static const char* const kPrefixes[] = {"(vec4(dot(", "(vec4(inversesqrt(",
                                          "(vec4(1.0 / "};
  for (;;) {
    size_t outer_open = string::npos;
    for (const char* prefix : kPrefixes) {
      const size_t pos = line->find(prefix);
      if (pos < outer_open) {
        outer_open = pos;
      }
    }
    if (outer_open == string::npos) {
      return;
    }
    const size_t outer_close = FindMatchingParen(*line, outer_open);
    const size_t vec4_close = FindMatchingParen(*line, outer_open + 5);
    if (outer_close == string::npos || vec4_close != outer_close - 1 ||
        outer_close + 2 >= line->size() || (*line)[outer_close + 1] != '.' ||
        !LaneMaskBits((*line)[outer_close + 2])) {
      return;
    }
    if (outer_close + 3 < line->size()) {
      const char after = (*line)[outer_close + 3];
      if (after != ' ' && after != ';' && after != ')') {
        return;
      }
    }
    const string inner = line->substr(outer_open + 6, vec4_close - outer_open - 6);
    line->replace(outer_open, outer_close + 3 - outer_open, inner);
  }
}

// GLSL register references emitted by Store. A bare register
// reads all four lanes. For chained swizzles the first mask is conservative.
template <typename Visit>
bool VisitRegisters(const string& text, size_t start, char prefix,
                    Visit visit) {
  for (size_t i = start; i + 1 < text.size(); ++i) {
    if (text[i] != prefix || (i && IsIdentChar(text[i - 1])) ||
        !IsDigit(text[i + 1])) {
      continue;
    }
    size_t j = i + 1;
    uint32_t reg = 0;
    while (j < text.size() && IsDigit(text[j])) {
      reg = reg * 10 + (text[j++] - '0');
    }
    if (reg >= 16 || (j < text.size() && IsIdentChar(text[j]))) {
      continue;
    }
    uint8_t lanes = 0;
    if (j < text.size() && text[j] == '.') {
      ++j;
      while (j < text.size() && LaneMaskBits(text[j])) {
        lanes |= LaneMaskBits(text[j++]);
      }
    }
    if (visit(reg, lanes ? lanes : 15)) {
      return true;
    }
    i = j - 1;
  }
  return false;
}

bool UsesHazard(const string& expr, const uint8_t hazard[16]) {
  return VisitRegisters(expr, 0, 'r', [&](unsigned reg, uint8_t lanes) {
    return hazard[reg] & lanes;
  });
}

uint32_t RegisterMask(const string& text, char prefix) {
  uint32_t mask = 0;
  VisitRegisters(text, 0, prefix, [&](unsigned reg, uint8_t) {
    mask |= 1u << reg;
    return false;
  });
  return mask;
}

// Store writes "rN.mask = expr;" or "rN.mask += expr;".
struct RegisterStore {
  char target;
  unsigned reg;
  uint8_t lanes;
  bool accumulate;
  size_t rhs;

  bool Parse(const string& line) {
    size_t i = line.find_first_not_of(' ');
    if (i == string::npos || i + 1 == line.size()) {
      return false;
    }
    target = line[i++];
    if ((target != 'r' && target != 'o') || !IsDigit(line[i])) {
      return false;
    }
    reg = 0;
    while (i < line.size() && IsDigit(line[i])) {
      reg = reg * 10 + (line[i++] - '0');
    }
    if (reg >= 16 || i == line.size() || line[i++] != '.') {
      return false;
    }
    lanes = 0;
    while (i < line.size() && LaneMaskBits(line[i])) {
      lanes |= LaneMaskBits(line[i++]);
    }
    accumulate = line.compare(i, 4, " += ") == 0;
    if (!lanes || (!accumulate && line.compare(i, 3, " = ") != 0)) {
      return false;
    }
    rhs = i + (accumulate ? 4 : 3);
    return true;
  }
};

// Marks what the `used` lanes of a store read if each lane of the result comes
// from the same position of every source. False, with nothing marked, if not.
bool ReadsByLane(const string& line, size_t rhs, uint8_t used, uint8_t live[16]) {
  for (const char* mixing : {"dot(", "vec4(", "inversesqrt(", "exp2(", "log2(", " / "}) {
    if (line.find(mixing, rhs) != string::npos) return false;
  }
  uint8_t reads[16]{};
  for (size_t i = rhs; i + 1 < line.size(); ++i) {
    if (line[i] != 'r' || IsIdentChar(line[i - 1]) || !IsDigit(line[i + 1])) continue;
    unsigned reg = 0;
    for (++i; IsDigit(line[i]); ++i) reg = reg * 10 + (line[i] - '0');
    if (reg >= 16 || line[i] != '.') return false;
    for (unsigned lane = 0; lane < 4; ++lane) {
      const uint8_t source = LaneMaskBits(line[++i]);
      if (!source) return false;
      if (used >> lane & 1) reads[reg] |= source;
    }
    if (IsIdentChar(line[i + 1])) return false;
  }
  for (unsigned reg = 0; reg < 16; ++reg) live[reg] |= reads[reg];
  return true;
}

// PICA outputs cannot be source registers. Only discard whole, pure stores
// in a single basic block. Address updates and skinning locals stay in order.
void PruneStores(std::vector<string>& lines, const string& outputs) {
  for (const auto& line : lines) {
    if (line.find_first_of("{}") != string::npos ||
        HasIdentifier(line, "break") || HasIdentifier(line, "return")) {
      return;
    }
  }
  uint8_t live[16]{}, out[16]{};
  VisitRegisters(outputs, 0, 'o', [&](unsigned reg, uint8_t lanes) {
    out[reg] |= lanes;
    return false;
  });
  VisitRegisters(outputs, 0, 'r', [&](unsigned reg, uint8_t lanes) {
    live[reg] |= lanes;
    return false;
  });
  for (auto it = lines.rbegin(); it != lines.rend(); ++it) {
    auto& line = *it;
    RegisterStore store;
    size_t rhs = 0;
    if (store.Parse(line)) {
      auto& needed = store.target == 'r' ? live[store.reg] : out[store.reg];
      if (!(needed & store.lanes)) {
        line.clear();
        continue;
      }
      const uint8_t used = needed & store.lanes;
      if (!store.accumulate) {
        needed &= ~store.lanes;
        if (ReadsByLane(line, store.rhs, used, live)) continue;
      }
      rhs = store.rhs;
    }
    VisitRegisters(line, rhs, 'r', [&](unsigned reg, uint8_t lanes) {
      live[reg] |= lanes;
      return false;
    });
  }
}

// Uses a plain product where neither operand can be infinite or NaN: PICA
// defines 0 * inf as 0, and only RCP, RSQ, EX2 and LG2 make infinities out of
// the finite uniforms and attributes games upload.
void RewritePicaMulLine(string* line, uint8_t hazard[16], int* depth,
                        bool* force_keep_mul) {
  // The scan is linear, so inside a branch hazards may only be added: that is
  // the union of both sides after it. A loop can carry one backwards.
  const string trimmed = TrimSpaces(*line);
  if (trimmed.rfind("for (", 0) == 0) {
    *force_keep_mul = true;
  }
  if (trimmed.rfind("}", 0) == 0) {
    --*depth;
  }
  if (!trimmed.empty() && trimmed.back() == '{') {
    ++*depth;
    return;
  }
  const size_t mul_pos = line->find("(picaMul(");
  if (mul_pos != string::npos) {
    const size_t outer_close = FindMatchingParen(*line, mul_pos);
    const size_t call_open = mul_pos + 8;
    const size_t call_close = FindMatchingParen(*line, call_open);
    if (outer_close != string::npos && call_close == outer_close - 1 &&
        outer_close + 2 < line->size() && (*line)[outer_close + 1] == '.') {
      int depth = 0;
      size_t comma = string::npos;
      for (size_t p = call_open + 1; p < call_close; ++p) {
        if ((*line)[p] == '(') {
          ++depth;
        } else if ((*line)[p] == ')') {
          --depth;
        } else if ((*line)[p] == ',' && depth == 0) {
          comma = p;
          break;
        }
      }
      size_t mask_len = 0;
      while (mask_len < 4 && outer_close + 2 + mask_len < line->size() &&
             LaneMaskBits((*line)[outer_close + 2 + mask_len])) {
        ++mask_len;
      }
      if (comma != string::npos && mask_len > 0) {
        const string arg_a = TrimSpaces(line->substr(call_open + 1, comma - call_open - 1));
        const string arg_b = TrimSpaces(line->substr(comma + 1, call_close - comma - 1));
        const string mask = line->substr(outer_close + 2, mask_len);
        const bool needs_guard =
            *force_keep_mul || UsesHazard(arg_a, hazard) || UsesHazard(arg_b, hazard);
        if (!needs_guard) {
          line->replace(mul_pos, outer_close + 2 + mask_len - mul_pos,
                        "(" + arg_a + " * " + arg_b + ")." + mask);
        }
      }
    }
  }
  RegisterStore store;
  if (!store.Parse(*line) || store.target != 'r') {
    return;
  }
  const string rhs = line->substr(store.rhs);
  const bool rhs_haz = *force_keep_mul ||
                       rhs.find("inversesqrt(") != string::npos ||
                       rhs.find("1.0 /") != string::npos ||
                       rhs.find("log2(") != string::npos ||
                       rhs.find("exp2(") != string::npos ||
                       UsesHazard(rhs, hazard);
  if (rhs_haz) {
    hazard[store.reg] |= store.lanes;
  } else if (!store.accumulate && !*depth) {
    hazard[store.reg] &= static_cast<uint8_t>(~store.lanes);
  }
}

class Translator {
 public:
  explicit Translator(const VertexShaderKey& key) : key_(key) {}

  string Run(VertexConstants* constants, const VertexTail& tail) {
    tail_ = &tail;
    varyings_ = tail.varyings;
    Outputs(&outputs_);
    if (constants) {
      *constants = {};
    }
    body_.reserve(8192);
    Emit(key_.entry, kShaderCodeWords, 1);
    // Emit once with original register numbers, even when the first
    // relative reference is near the end of the program.
    const bool prune = constants || varyings_ != kAllVaryings;
    const bool inline_main = prune && CleanBody();
    if (constants) {
      if (indirect_) {
        constants->count = kFloatUniforms;
        for (uint32_t i = 0; i < kFloatUniforms; ++i) {
          constants->source[i] = i;
        }
      } else if (!CompactStaticUniforms(constants)) {
        Fatal("invalid static vertex constant", key_.entry);
      }
    }
    const auto& outputs = outputs_;
    string out;
    out.reserve(body_.size() + outputs.size() + 2048);
    const uint32_t count = constants ? constants->count : kFloatUniforms;
    if (count) out += Format("uniform vec4 c[%u];\n", count);
    out += "uniform vec2 u_depth;\n";
    const uint32_t inputs =
        prune || key_.fixed_mask ? key_.input_mask & RegisterMask(body_, 'v')
                                 : key_.input_mask;
    for (uint32_t i = 0; i < 16; ++i) {
      if (inputs & (1u << i)) {
        out += Format("%s vec4 v%u;\n",
                      key_.fixed_mask & (1u << i) ? "uniform" : "attribute", i);
      }
    }
    if (varyings_ & 1) {
      out += "varying vec4 v_tc0;\n";
    }
    if (varyings_ & 6) {
      out += "varying vec4 v_tc12;\n";
    }
    out += tail_->declarations;
    const uint32_t temps = prune ? RegisterMask(body_, 'r') : 0xffff;
    const uint32_t written =
        prune ? RegisterMask(body_, 'o') | RegisterMask(outputs, 'o') : 0xffff;
    const char* decl_indent = inline_main ? "  " : "";
    string decls;
    for (uint32_t i = 0; i < 16; ++i) {
      if (temps & (1u << i)) {
        decls += Format("%svec4 r%u = vec4(0.0);\n", decl_indent, i);
      }
      if (written & (1u << i)) {
        decls += Format("%svec4 o%u = vec4(0.0);\n", decl_indent, i);
      }
    }
    if (!prune || HasIdentifier(body_, "a0")) {
      decls += Format("%sivec2 a0 = ivec2(0);\n", decl_indent);
    }
    if (!prune || HasIdentifier(body_, "aL")) {
      decls += Format("%sint aL = 0;\n", decl_indent);
    }
    if (!prune || HasIdentifier(body_, "cc")) {
      decls += Format("%sbvec2 cc = bvec2(false);\n", decl_indent);
    }
    if (!inline_main) {
      out += decls;
    }
    // Zero times infinity is zero: sprites divide by a component that may be.
    if (body_.find("picaMul(") != string::npos) {
      out += R"(float mulLane(float a, float b) {
  return a == 0.0 || b == 0.0 ? 0.0 : a * b;
}
vec4 picaMul(vec4 a, vec4 b) {
  return vec4(mulLane(a.x,b.x), mulLane(a.y,b.y),
              mulLane(a.z,b.z), mulLane(a.w,b.w));
}
)";
    }
    if (inline_main) {
      out += "void main() {\n";
      out += decls;
      out += body_;
      out += outputs;
      out += "}\n";
    } else {
      out += "void run() {\n";
      out += body_;
      out += "}\n";
      out += "void main() {\n  run();\n";
      out += outputs;
      out += "}\n";
    }
    return out;
  }

 private:
  bool CleanBody() {
    std::vector<string> lines;
    size_t pos = 0;
    while (pos < body_.size()) {
      const size_t end = body_.find('\n', pos);
      if (end == string::npos) {
        lines.push_back(body_.substr(pos));
        break;
      }
      lines.push_back(body_.substr(pos, end - pos));
      pos = end + 1;
    }
    bool can_inline = true;
    for (size_t i = 0; i + 1 < lines.size(); ++i) {
      if (HasIdentifier(lines[i], "return")) {
        can_inline = false;
        break;
      }
    }
    if (can_inline && !lines.empty() && TrimSpaces(lines.back()) == "return;") {
      lines.pop_back();
    }
    LimitDynamicReads(lines);
    SkipQuaternion(lines);
    auto is_cc_write = [](const string& line) {
      const size_t pos = line.find_first_not_of(' ');
      return pos != string::npos &&
             (line.compare(pos, 7, "cc.x = ") == 0 ||
              line.compare(pos, 7, "cc.y = ") == 0) &&
             line.find("cc", pos + 7) == string::npos;
    };
    bool cc_read = false;
    for (const auto& line : lines) {
      if (!is_cc_write(line) && HasIdentifier(line, "cc")) {
        cc_read = true;
        break;
      }
    }
    if (!cc_read) {
      for (auto& line : lines) {
        if (is_cc_write(line)) {
          line.clear();
        }
      }
    }
    if (can_inline && varyings_ != kAllVaryings) {
      PruneStores(lines, outputs_);
    }
    body_.clear();
    uint8_t hazard[16]{};
    bool force_keep_mul = false;
    int branch_depth = 0;
    for (string& line : lines) {
      if (line.empty()) {
        continue;
      }
      UnwrapVec4Scalar(&line);
      RewritePicaMulLine(&line, hazard, &branch_depth, &force_keep_mul);
      body_ += line;
      body_ += '\n';
    }
    return can_inline;
  }

  bool CompactStaticUniforms(VertexConstants* constants) {
    uint8_t slots[kFloatUniforms]{};  // One-based, zero means unseen.
    VertexConstants packed;
    string rebuilt;
    rebuilt.reserve(body_.size());
    size_t start = 0;
    for (size_t i = body_.find("c["); i != string::npos;
         i = body_.find("c[", start)) {
      size_t j = i + 2;
      if (j == body_.size() || !IsDigit(body_[j])) {
        return false;
      }
      uint32_t index = 0;
      while (j < body_.size() && IsDigit(body_[j])) {
        index = index * 10 + (body_[j++] - '0');
        if (index >= kFloatUniforms) {
          return false;
        }
      }
      if (j == body_.size() || body_[j] != ']') {
        return false;
      }
      if (!slots[index]) {
        packed.source[packed.count++] = index;
        slots[index] = packed.count;
      }
      rebuilt.append(body_, start, i - start);
      rebuilt += "c[" + std::to_string(slots[index] - 1) + "]";
      start = j + 1;
    }
    if (start) {
      rebuilt.append(body_, start, string::npos);
      body_.swap(rebuilt);
    }
    *constants = packed;
    return true;
  }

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
    if (address) indirect_ = true;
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

  bool BoolUniform(uint32_t word) const {
    return key_.bools & (1u << Bits(word, 22, 4));
  }

  void Arithmetic(int depth, uint32_t word, uint32_t op) {
    const uint32_t pattern = key_.swizzle[Bits(word, 0, 7)];
    const bool inverted = op >= kDphi && op <= kSlti;
    const uint32_t address = Bits(word, 19, 2);
    const uint32_t dest = Bits(word, 21, 5);
    string a, b;
    if (inverted) {
      a = Source(Bits(word, 14, 5), 0, pattern, 1);
      b = Source(Bits(word, 7, 7), address, pattern, 2);
    } else {
      a = Source(Bits(word, 12, 7), address, pattern, 1);
      b = Source(Bits(word, 7, 5), 0, pattern, 2);
    }
    switch (op) {
      case kAdd:
        return Store(depth, dest, pattern, a + " + " + b);
      case kMul:
        return Store(depth, dest, pattern, "picaMul(" + a + ", " + b + ")");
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
        RDebug::Printf(GAME_TAG " vs unsupported opcode 0x%02x word 0x%08x", op, word);
        Fatal("unsupported vertex shader instruction", word);
    }
  }

  void Compare(int depth, uint32_t word) {
    static const char* const kOps[] = {"==", "!=", "<", "<=", ">", ">="};
    const uint32_t pattern = key_.swizzle[Bits(word, 0, 7)];
    const uint32_t ops[2] = {Bits(word, 24, 3), Bits(word, 21, 3)};
    if (ops[0] > 5 || ops[1] > 5) {
      Fatal("unknown vertex shader compare", word);
    }
    const string a = Source(Bits(word, 12, 7), Bits(word, 19, 2), pattern, 1);
    const string b = Source(Bits(word, 7, 5), 0, pattern, 2);
    for (int i = 0; i < 2; ++i) {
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
          case kIfc: {
            Line(depth, "if " + Condition(word) + " {");
            Emit(pc + 1, dest, depth + 1);
            if (num) {
              Line(depth, "} else {");
              Emit(dest, dest + num, depth + 1);
            }
            Line(depth, "}");
            pc = dest + num;
            continue;
          }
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
            if (op == kJmpu && BoolUniform(word) != !(num & 1)) {
              break;
            }
            if (dest <= pc || dest > end) {
              RDebug::Printf(GAME_TAG " vs jump at %u to %u, scope end %u", pc, dest, end);
              Fatal("vertex shader jump leaves its scope", word);
            }
            if (op == kJmpu) {
              pc = dest;
              continue;
            }
            Line(depth, "if (!" + Condition(word) + ") {");
            // An early return: the skipped block ends in a jump past `dest`,
            // which makes the code up to there the other branch.
            if (const uint32_t past = JumpTaken(dest - 1);
                dest - 1 > pc && past > dest && past <= end) {
              Emit(pc + 1, dest - 1, depth + 1);
              Line(depth, "} else {");
              Emit(dest, past, depth + 1);
              pc = past;
            } else {
              Emit(pc + 1, dest, depth + 1);
              pc = dest;
            }
            Line(depth, "}");
            continue;
          default:
            if ((op & ~1u) == kCmp) {
              Compare(depth, word);
              break;
            }
            RDebug::Printf(GAME_TAG " vs unsupported opcode 0x%02x at %u", op, pc);
            Fatal("unsupported vertex shader instruction", word);
        }
      }
      ++pc;
    }
  }

  // Target of the JMPU at `pc` if the bool uniforms make it jump, else 0.
  uint32_t JumpTaken(uint32_t pc) const {
    const uint32_t word = key_.code[pc];
    return (word >> 26) == kJmpu && BoolUniform(word) == !(word & 1)
               ? Bits(word, 10, 12)
               : 0;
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
    if (varyings_ & 1) {
      *out += "  v_tc0 = vec4(" + get(kTc0U, "0.0") + ", " + get(kTc0V, "0.0") +
              ", " + get(kTc0W, "0.0") + ", 0.0);\n";
    }
    if (varyings_ & 6) {
      auto tex = [&](uint32_t semantic, const char* fallback) {
        return (varyings_ & (semantic < kTc2U ? 2 : 4))
                   ? get(semantic, fallback)
                   : string(fallback);
      };
      *out += "  v_tc12 = vec4(" + tex(kTc1U, "0.0") + ", " +
              tex(kTc1V, "0.0") + ", " + tex(kTc2U, "0.0") + ", " +
              tex(kTc2V, "0.0") + ");\n";
    }
    // Unused ones are for the compiler to drop when there is no tail.
    if (varyings_ & kVaryColor) {
      *out += "  vec4 cl = min(abs(vec4(" + get(kColorR, "0.0") + ", " +
              get(kColorR + 1, "0.0") + ", " + get(kColorR + 2, "0.0") + ", " +
              get(kColorR + 3, "0.0") + ")), vec4(1.0));\n";
    }
    if (varyings_ & (kVaryNormal | kVaryTangent)) {
      const string quat = "vec4(" + get(kQuatX, "0.0") + ", " +
                          get(kQuatX + 1, "0.0") + ", " + get(kQuatX + 2, "0.0") +
                          ", " + get(kQuatX + 3, "0.0") + ")";
      *out += "  vec4 lq = " + quat + ";\n" + kNormalOfQuaternion;
    }
    if (varyings_ & kVaryTangent) {
      *out += "  vec3 lT = vec3(1.0 - 2.0 * (lq.y * lq.y + lq.z * lq.z), "
              "2.0 * (lq.x * lq.y + lq.w * lq.z), 2.0 * (lq.x * lq.z - lq.w * lq.y));\n";
    }
    if (varyings_ & kVaryView) {
      *out += "  vec3 lW = vec3(" + get(kViewX, "0.0") + ", " + get(kViewX + 1, "0.0") +
              ", " + get(kViewX + 2, "0.0") + ");\n";
    }
    *out += tail_->body;
  }

  // The third column of the quaternion's rotation.
  static constexpr char kNormalOfQuaternion[] =
      "  vec3 lN = vec3(2.0 * (lq.x * lq.z + lq.w * lq.y), "
      "2.0 * (lq.y * lq.z - lq.w * lq.x), "
      "1.0 - 2.0 * (lq.x * lq.x + lq.y * lq.y));\n";

  // Matches `text` against a pattern in which every # is a number. (The SDK's
  // sscanf crashes on some of these.)
  static bool Scan(const string& text, const char* pattern, unsigned* values) {
    const char* p = text.c_str();
    for (; *pattern; ++pattern) {
      if (*pattern != '#') {
        if (*p++ != *pattern) return false;
        continue;
      }
      if (!IsDigit(*p)) return false;
      for (*values = 0; IsDigit(*p); ++p) *values = *values * 10 + (*p - '0');
      ++values;
    }
    return !*p;
  }

  // The game's conversion of a normal and tangent to a quaternion: from the
  // normal's squared length in r6.x, with the normal in r14 and the tangent in
  // r13, to the end of the branches that leave the quaternion in r0.
  static constexpr uint32_t kFrameToQuaternion = 0x8185950du;
  static constexpr size_t kFrameLines = 78;

  // Independent of uniform numbers and of how a product or scalar is spelled.
  static uint32_t HashLine(string line, uint32_t h) {
    UnwrapVec4Scalar(&line);
    for (size_t i = 0; i < line.size(); ++i) {
      if (!line.compare(i, 7, "picaMul")) i += 7;
      if (!line.compare(i, 4, "vec4")) i += 4;
      char c = line[i];
      if (c == ' ' || c == '(' || c == ')') continue;
      if (c == '[') {
        while (line[i] != ']') ++i;
        continue;
      }
      if (c == ',') c = '*';
      h = (h ^ static_cast<uint8_t>(c)) * 16777619u;
    }
    return h;
  }

  // The quaternion's axes are the orthonormal frame it was made from, so take
  // them from there.
  bool SkipFrameQuaternion(std::vector<string>& lines) {
    const size_t quat = outputs_.find("  vec4 lq = ");
    unsigned o[4];
    if (quat == string::npos ||
        !Scan(outputs_.substr(quat, outputs_.find('\n', quat) - quat),
              "  vec4 lq = vec4(o#.x, o#.y, o#.z, o#.w);", o) ||
        o[1] != o[0] || o[2] != o[0] || o[3] != o[0]) {
      return false;
    }
    const string move = Format("o%u.xyzw = ((r0.xyzw)).xyzw;", o[0]);
    size_t end = 0;
    while (end < lines.size() && TrimSpaces(lines[end]) != move) ++end;
    if (end >= lines.size() || end < kFrameLines) return false;
    const size_t begin = end - kFrameLines;
    uint32_t h = 2166136261u;
    for (size_t i = begin; i < end; ++i) h = HashLine(lines[i], h);
    if (h != kFrameToQuaternion) return false;
    for (size_t i = end + 1; i < lines.size(); ++i) {
      const string line = TrimSpaces(lines[i]);
      if (line.starts_with("r13.") || line.starts_with("r14.")) return false;
    }
    lines[begin + 1] = "  r14.xyz = ((r14.xyzz) * inversesqrt(max(r6.x, 1e-20))).xyz;";
    for (size_t i = begin + 2; i <= end; ++i) lines[i].clear();
    const auto replace = [&](const string& from, const string& to) {
      if (const size_t at = outputs_.find(from); at != string::npos) {
        outputs_.replace(at, from.size(), to);
      }
    };
    outputs_.erase(quat, outputs_.find('\n', quat) + 1 - quat);
    if (const size_t t = outputs_.find("  vec3 lT = "); t != string::npos) {
      outputs_.replace(t, outputs_.find('\n', t) + 1 - t,
                       "  vec3 lB = cross(lN, r13.xyz);\n"
                       "  lB *= inversesqrt(max(dot(lB, lB), 1e-20));\n"
                       "  vec3 lT = cross(lB, lN);\n");
      replace("cross(lN, lT)", "lB");
    }
    replace(kNormalOfQuaternion, "  vec3 lN = r14.xyz;\n");
    return true;
  }

  static size_t CountReads(const std::vector<string>& lines) {
    size_t n = 0;
    for (const auto& line : lines) n += CountDynamicReads(line);
    return n;
  }

  // Index of the line that closes the block line `at` is in, or `at` itself
  // outside of any.
  static size_t EndOfBlock(const std::vector<string>& lines, size_t at) {
    int depth = 0;
    for (size_t i = 0; i <= at; ++i) {
      if (lines[i].find('}') != string::npos) --depth;
      if (lines[i].find('{') != string::npos) ++depth;
    }
    while (depth > 0 && at + 1 < lines.size()) {
      ++at;
      if (lines[at].find('}') != string::npos) --depth;
      if (lines[at].find('{') != string::npos) ++depth;
    }
    return at;
  }

  void LimitDynamicReads(std::vector<string>& lines) {
    if (CountReads(lines) > kMaxDynamicReads && !SimplifyPane(lines)) {
      SimplifySkinFrame(lines);
    }
    MergeReads(lines);
  }

  // Reads outside of dot products count for more: a sum of 14 rows links and
  // fails its first draw, 15 dot products do not. Reads a row once for several
  // such uses, but for few rows, because each stays in registers.
  static void MergeReads(std::vector<string>& lines) {
    for (unsigned merged = 0; merged < kMaxSharedReads; ++merged) {
      if (CountReads(lines) <= kMaxMixedReads) return;
      size_t best = 0, best_end = lines.size();
      string row;
      // The pair of reads closest to each other.
      for (size_t i = 0; i < lines.size(); ++i) {
        const size_t at = lines[i].find("c[");
        const size_t end = at == string::npos ? at : lines[i].find(']', at);
        if (end == string::npos || lines[i].find("dot(") != string::npos) continue;
        const string text = lines[i].substr(at, end + 1 - at);
        const size_t reg = text.find("a0.");
        if (reg == string::npos) continue;
        const string set = text.substr(reg, 4) + " = ";
        int depth = 0;  // the variable lives as long as the block of line i
        for (size_t k = i + 1; k < lines.size() && k - i < best_end - best; ++k) {
          depth -= lines[k].find('}') != string::npos;
          if (depth < 0 || lines[k].find(set) != string::npos ||
              lines[k].find("for (") != string::npos) {
            break;
          }
          depth += lines[k].find('{') != string::npos;
          if (lines[k].find(text) == string::npos || lines[k].find("dot(") != string::npos) continue;
          best = i, best_end = k, row = text;
          break;
        }
      }
      if (row.empty()) return;
      const string name = Format("shared%u", merged);
      for (const size_t i : {best, best_end}) {
        for (size_t at; (at = lines[i].find(row)) != string::npos;) {
          lines[i].replace(at, row.size(), name);
        }
      }
      const size_t indent = lines[best].find_first_not_of(' ');
      lines.insert(lines.begin() + best,
                   lines[best].substr(0, indent) + "vec4 " + name + " = " + row + ";");
    }
  }

  // The layout engine's shader for a pane: v0 holds a row of indices and the
  // corner. It reads the pane's rows again in each branch on the corner and has
  // a loop over the texture units. This computes the same with one read each.
  static constexpr uint32_t kPane = 0xaa56db07u;
  static constexpr uint32_t kPaneParallax = 0x7ec8d767u;  // with c[4].w, the 3D depth
  static constexpr const char* kPaneLines[] = {
      "  a0.x = int(v0.x);",
      "  r0 = c[6 + a0.x].wzyx;",
      "  r1 = vec4(v0.zw, c[5].xy);",
      "  a0.x = int(r0.x);",
      "  a0.y = int(r0.y);",
      "  r2 = c[64 + a0.y];",
      "  r4 = vec4(dot(r1, vec4(r2.w, c[5].xx, r2.y)), "
      "dot(r1, vec4(c[5].x, r2.z, c[5].x, r2.x)), r1.zw);",
      "  r3.x = dot(c[32 + a0.x].wzyx, r4);",
      "  r3.y = dot(c[33 + a0.x].wzyx, r4);",
      "  r3.z = dot(c[34 + a0.x].wzyx, r4);",
      "  r3.w = r1.w;",
      "  o0 = vec4(dot(c[0].wzyx, r3), dot(c[1].wzyx, r3), "
      "dot(c[2].wzyx, r3), dot(c[3].wzyx, r3));",
      "  cc = notEqual(v0.zw, c[5].xx);",
      "  if (c[5].y >= r0.w) {",
      "    o1 = vec4(c[5].yyy, r0.w);",
      "  } else {",
      "    a0.y = int(r0.w) + (cc.x ? 1 : 0) + (cc.y ? 2 : 0);",
      "    o1 = c[32 + a0.y].wzyx;",
      "  }",
      "  r5 = vec4(cc.x ? c[5].y : c[5].x, cc.y ? c[5].x : c[5].y, c[5].yy);",
      "  r6 = r5;",
      "  r7 = r5;",
  };

  bool SimplifyPane(std::vector<string>& lines) {
    size_t loop = 0;
    while (loop < lines.size() && !TrimSpaces(lines[loop]).starts_with("for (")) ++loop;
    if (loop == lines.size()) return false;
    const size_t end = EndOfBlock(lines, loop);
    uint32_t h = 2166136261u;
    unsigned count[4];
    if (!Scan(TrimSpaces(lines[loop]), "for (int i# = 0; i# <= #; ++i#) {", count)) {
      return false;
    }
    for (size_t i = 0; i <= end; ++i) {
      if (i == loop) continue;
      for (const char c : TrimSpaces(lines[i])) {
        h = (h ^ static_cast<uint8_t>(c)) * 16777619u;
      }
    }
    string rest;
    for (size_t i = end + 1; i < lines.size(); ++i) rest += lines[i] + "\n";
    if (h != kPane && h != kPaneParallax) return false;
    for (const char* reg : {"r0", "r1", "r2", "r3", "r4", "r8", "a0", "cc", "o0", "o1"}) {
      if (HasIdentifier(rest, reg)) return false;
    }
    std::vector<string> out;
    for (const char* line : kPaneLines) {
      if (h == kPaneParallax && string(line).starts_with("  o0 = ")) {
        out.push_back("  r2.x = abs(c[34 + a0.x].x) + c[4].y;");
        out.push_back("  if (c[4].w != c[5].x && r2.x != c[5].x) {");
        out.push_back("    r3.x += c[4].w * ((r2.x - c[4].z) / r2.x);");
        out.push_back("  }");
      }
      out.push_back(line);
    }
    // Iteration 1 takes the coordinates from the rows of the first matrix and
    // each after c[5].w the ones of two corners from the second.
    if (count[2]) {
      out.push_back("  if (c[5].x == 0.0) {");
      out.push_back(Format("    bool wide = c[5].w < %u.0 * c[5].y && cc.x != cc.y;", count[2]));
      out.push_back("    a0.y = int(r0.z) + (wide ? 3 : 0);");
      out.push_back("    bool top = cc.y != wide;");
      // One dot product per lane, see SimplifySkinFrame() about shared rows.
      out.push_back("    r2 = vec4(0.0, cc.x ? 1.0 : 0.0, 0.0, cc.x ? 0.0 : 1.0);");
      out.push_back("    r3 = vec4(top ? 1.0 : 0.0, 0.0, top ? 0.0 : 1.0, 0.0);");
    }
    for (unsigned unit = 0; count[2] && unit < 3; ++unit) {
      if (!HasIdentifier(rest, Format("r%u", 5 + unit).c_str())) continue;
      out.push_back(Format("    r%u.x = dot(c[%u + a0.y], r2);", 5 + unit, 64 + unit));
      out.push_back(Format("    r%u.y = dot(c[%u + a0.y], r3);", 5 + unit, 64 + unit));
    }
    if (count[2]) out.push_back("  }");
    out.insert(out.end(), lines.begin() + end + 1, lines.end());
    lines.swap(out);
    return true;
  }

  // True if text reads one of the lanes of a register, given as "r4.".
  static bool ReadsLane(const string& text, const string& reg, const string& lanes) {
    for (size_t at = 0; (at = text.find(reg, at)) != string::npos; at += reg.size()) {
      if (at && (std::isalnum(static_cast<uint8_t>(text[at - 1])) || text[at - 1] == '_')) {
        continue;
      }
      const size_t from = at + reg.size();
      const string read = text.substr(from, text.find_first_not_of("xyzw", from) - from);
      if (read.find_first_of(lanes) != string::npos) return true;
    }
    return false;
  }

  // True if x, y or z of temporary register temp matters from line start on
  // before a line outside of any block has written it.
  bool ReadsStale(const std::vector<string>& lines, size_t start, unsigned temp) const {
    const string reg = Format("r%u.", temp);
    string stale = "xyz";
    int depth = 0;
    for (size_t i = start; i < lines.size() && !stale.empty(); ++i) {
      const string line = TrimSpaces(lines[i]);
      const size_t assign = line.find(" = ");
      const bool writes = line.starts_with(reg) && assign != string::npos;
      unsigned v[2];
      if (Scan(line, "o#.xyzw = ((r#.xyzw)).xyzw;", v) && v[1] == temp) {
        // A copy of all lanes; what counts is which of them the varyings use.
        if (ReadsLane(outputs_, Format("o%u.", v[0]), stale)) return true;
      } else if (ReadsLane(writes ? line.substr(assign) : line, reg, stale)) {
        return true;
      }
      if (writes && depth == 0) {
        const string lanes = line.substr(reg.size(), assign - reg.size());
        std::erase_if(stale, [&](char c) { return lanes.find(c) != string::npos; });
      }
      depth += line.find('{') != string::npos;
      depth -= line.find('}') != string::npos;
    }
    return false;
  }

  // Skinning with three or four bones: all of them move the position, but the
  // normal and tangent follow the heaviest one only. A palette row must not be
  // read once for both the position and those: the driver links that and then
  // fails the first draw.
  bool SimplifySkinFrame(std::vector<string>& lines) {
    struct Vector {
      unsigned temp, source, sum;
    };
    std::vector<Vector> vectors;
    std::vector<string> out = lines;
    unsigned base = 0, weight = 0;
    size_t last = 0;
    const auto text_of = [&](size_t i) {
      string line = lines[i];
      UnwrapVec4Scalar(&line);
      return TrimSpaces(line);
    };
    for (size_t i = 0; i + 2 < lines.size(); ++i) {
      unsigned v[3];
      if (!Scan(text_of(i), "r#.x = dot((c[# + a0.x].xyzw).xyz, (r#.xyzw).xyz);", v)) continue;
      const auto row = [&](unsigned k) {
        return Format("r%u.%c = dot((c[%u + a0.x].xyzw).xyz, (r%u.xyzw).xyz);",
                      v[0], "xyz"[k], v[1] + k, v[2]);
      };
      if (text_of(i + 1) != row(1) || text_of(i + 2) != row(2)) {
        return false;
      }
      if (vectors.empty()) base = v[1];
      if (v[1] != base) return false;
      size_t at = i + 3;
      unsigned a[4] = {};
      for (;; ++at) {
        if (at == lines.size() || lines[at].find_first_of("{}") != string::npos) return false;
        if (Scan(TrimSpaces(lines[at]),
                 "r#.xyzw = ((r#.wwww) * (r#.xyzw) + (r#.xyzw)).xyzw;", a) &&
            a[2] == v[0]) {
          break;
        }
      }
      if (a[3] != a[0] || (vectors.size() && a[1] != weight)) return false;
      weight = a[1];
      size_t n = 0;
      while (n < vectors.size() && vectors[n].source != v[2]) ++n;
      if (n == vectors.size()) {
        vectors.push_back({v[0], v[2], a[0]});
      } else if (vectors[n].temp != v[0] || vectors[n].sum != a[0]) {
        return false;
      }
      out[i].clear(), out[i + 1].clear(), out[i + 2].clear();
      out[at] = n ? string()
                  : Format("    sB = r%u.w > sW ? a0.x : sB;\n    sW = max(sW, r%u.w);",
                           weight, weight);
      last = at;
    }
    if (vectors.empty()) return false;
    last = EndOfBlock(lines, last);
    // Nothing later may depend on what the removed lines left behind.
    for (size_t i = last + 1; i < lines.size(); ++i) {
      if (HasIdentifier(lines[i], "a0")) return false;
    }
    for (const auto& vector : vectors) {
      if (ReadsStale(lines, last + 1, vector.temp)) return false;
    }
    string tail = "\n  a0.x = sB;";
    const bool shared = vectors.size() > 1;
    for (unsigned k = 0; shared && k < 3; ++k) {
      tail += Format("\n  vec3 s%u = c[%u + a0.x].xyz;", k, base + k);
    }
    for (const auto& vector : vectors) {
      tail += Format("\n  r%u.xyz = vec3(", vector.sum);
      for (unsigned k = 0; k < 3; ++k) {
        tail += k ? ", dot(" : "dot(";
        tail += shared ? Format("s%u", k) : Format("c[%u + a0.x].xyz", base + k);
        tail += Format(", r%u.xyz)", vector.source);
      }
      tail += ");";
    }
    out[last] += tail;
    out[0] = "  float sW = 0.0;\n  int sB = 0;\n" + out[0];
    // One entry per line again.
    string text;
    for (const auto& line : out) {
      if (!line.empty()) text += line + "\n";
    }
    lines.clear();
    for (size_t at = 0; at < text.size();) {
      const size_t end = text.find('\n', at);
      lines.push_back(text.substr(at, end - at));
      at = end + 1;
    }
    return true;
  }

  // The game turns a unit normal into the quaternion that rotates z onto it.
  // Takes the normal from before that detour if nothing else needs the rotation.
  void SkipQuaternion(std::vector<string>& lines) {
    if (!(varyings_ & kVaryNormal) || SkipFrameQuaternion(lines)) return;
    const size_t frame = outputs_.find(kLightInFrame);
    if (varyings_ & kVaryTangent) {  // for anything but the light's direction?
      string rest = outputs_;
      if (frame != string::npos) rest.erase(frame, sizeof(kLightInFrame) - 1);
      rest.erase(rest.find("  vec3 lT = "), 12);
      if (HasIdentifier(rest, "lT")) return;
    }
    const size_t quat = outputs_.find("  vec4 lq = ");
    if (quat == string::npos) return;
    unsigned o[4], v[4];
    if (!Scan(outputs_.substr(quat, outputs_.find('\n', quat) - quat),
              "  vec4 lq = vec4(o#.x, o#.y, o#.z, o#.w);", o) ||
        o[1] != o[0] || o[2] != o[0] || o[3] != o[0]) {
      return;
    }
    const unsigned out_reg = o[0];
    const auto at = [&](size_t i) {
      return i < lines.size() ? TrimSpaces(lines[i]) : string();
    };
    for (size_t i = 1; i + 3 < lines.size(); ++i) {
      if (at(i) != "if (!cc.x) {") continue;
      const string target = at(i + 1).substr(0, at(i + 1).find('.'));
      if (!Scan(at(i + 1).substr(target.size()), ".z = (vec4(1.0 / (r#.xxxx).x)).z;", v)) {
        continue;
      }
      const unsigned root = v[0];
      if (at(i + 2).compare(0, target.size(), target) ||
          !Scan(at(i + 2).substr(target.size()),
                ".xy = (picaMul((r#.xyzw), (r#.xyzw))).xy;", v) ||
          v[1] != root) {
        continue;
      }
      // r<scaled> = c * normal, and r<root> came from c + normal.z.
      const unsigned scaled = v[0];
      size_t source = i;
      while (source-- > 0) {
        if (Scan(at(source), "r#.xyzw = (picaMul((c[#].zzzz), (r#.xyzw))).xyzw;", v) &&
            v[0] == scaled && v[2] != root) {
          break;
        }
      }
      if (source > lines.size()) return;
      const unsigned normal = v[2];
      bool sum = false;
      for (size_t k = 0; k < i; ++k) {
        sum |= Scan(at(k), "r#.xyzw = ((c[#].yyyy) + (r#.zzzz)).xyzw;", v) && v[0] == root &&
               v[2] == normal;
      }
      if (!sum) return;
      size_t end = i + 3;
      while (end < lines.size() && at(end) != "}") ++end;
      const string written = Format("r%u.", normal);
      for (size_t k = source; k < lines.size(); ++k) {
        if (at(k).starts_with(written)) return;
      }
      // Zero stays zero without the 0 * infinity rule if the root is finite.
      for (size_t k = 0; k + 1 < source; ++k) {
        if (!Scan(at(k), "r#.x = (vec4(inversesqrt((r#.xxxx).x))).x;", v)) continue;
        const unsigned length = v[0], from = v[1];
        for (const char* lanes : {"xyzz", "xyzw"}) {
          const string to = lanes[3] == 'z' ? "xyz" : "xyzw";
          if (at(k + 1) != Format("r%u.%s = (picaMul((r%u.%s), (r%u.xxxx))).%s;", normal,
                                  to.c_str(), normal, lanes, length, to.c_str())) {
            continue;
          }
          lines[k].clear();
          lines[k + 1] = Format("  r%u.xyz = ((r%u.xyzz) * inversesqrt(max(r%u.x, "
                                "1e-20))).xyz;", normal, normal, from);
        }
      }
      const string output = Format("o%u", out_reg);
      if (target != output) {
        const string move = output + ".xyzw = ((" + target + ".xyzw)).xyzw;";
        size_t k = end;
        while (k < lines.size() && at(k) != move) ++k;
        if (k >= lines.size()) return;
        lines[k].clear();
      }
      for (size_t k = i; k <= end && k < lines.size(); ++k) lines[k].clear();
      lines[i] = Format("  o%u.xyz = ((r%u.xyzz)).xyz;", out_reg, normal);
      const auto drop = [&](const char* start) {
        const size_t line = outputs_.find(start);
        if (line != string::npos) outputs_.erase(line, outputs_.find('\n', line) + 1 - line);
      };
      drop("  vec4 lq = ");
      drop("  vec3 lT = ");
      if (const size_t f = outputs_.find(kLightInFrame); f != string::npos) {
        outputs_.replace(f, sizeof(kLightInFrame) - 1, kLightInShortestFrame);
      }
      const size_t from = outputs_.find(kNormalOfQuaternion);
      outputs_.replace(from, sizeof(kNormalOfQuaternion) - 1,
                       Format("  vec3 lN = o%u.xyz;\n", out_reg));
      return;
    }
  }

  const VertexShaderKey& key_;
  const VertexTail* tail_ = nullptr;
  uint32_t varyings_ = kAllVaryings;
  string outputs_;
  bool indirect_ = false;
  string body_;
};

}  // namespace

std::size_t CountDynamicReads(const std::string& source) {
  std::size_t reads = 0;
  for (std::size_t pos = 0;
       (pos = source.find(" + a0.", pos)) != std::string::npos; pos += 6) {
    ++reads;
  }
  return reads;
}

string TranslateVertexShader(const VertexShaderKey& key, VertexConstants* constants,
                             const VertexTail& tail) {
  return Translator(key).Run(constants, tail);
}

}  // namespace ctr::gpu
