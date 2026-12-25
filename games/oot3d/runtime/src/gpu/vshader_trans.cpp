// PICA200 vertex shader translation. Control flow is rebuilt from the
// structured scopes the ISA encodes: IF/CALL/LOOP carry their ranges, CALLs
// are inlined, uniform branches are resolved from the key, conditional
// forward jumps become if blocks.

#include "game.h"
#include "gpu/vshader_trans.h"

#include <e32debug.h>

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

// GLSL register references emitted by Store and SplitSkin. A bare register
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

// Store and SplitSkin write "rN.mask = expr;" or "rN.mask += expr;".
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
      if (!store.accumulate) {
        needed &= ~store.lanes;
      }
      rhs = store.rhs;
    }
    VisitRegisters(line, rhs, 'r', [&](unsigned reg, uint8_t lanes) {
      live[reg] |= lanes;
      return false;
    });
  }
}

bool AnyHazard(const uint8_t hazard[16]) {
  for (int i = 0; i < 16; ++i) {
    if (hazard[i]) {
      return true;
    }
  }
  return false;
}

void RewritePicaMulLine(string* line, uint8_t hazard[16], bool* force_keep_mul) {
  const string trimmed = TrimSpaces(*line);
  if (trimmed.rfind("if (", 0) == 0 || trimmed.rfind("} else", 0) == 0 ||
      trimmed.rfind("else ", 0) == 0 || trimmed == "}" ||
      trimmed.rfind("for (", 0) == 0) {
    if (AnyHazard(hazard)) {
      *force_keep_mul = true;
    }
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
  } else if (!store.accumulate) {
    hazard[store.reg] &= static_cast<uint8_t>(~store.lanes);
  }
}

class Translator {
 public:
  explicit Translator(const VertexShaderKey& key) : key_(key) {}

  string Run(VertexConstants* constants, VertexPath path, SkinDecisions skin,
             uint32_t varyings) {
    varyings_ = varyings;
    Outputs(&outputs_);
    skin_ = skin;
    ResetMoves();
    path_ = path;
    if (constants) {
      *constants = {};
    }
    body_.reserve(8192);
    Emit(key_.entry, kShaderCodeWords, 1);
    if (path_ != VertexPath::Dynamic) Fatal("unmatched vertex selector", key_.entry);
    // Emit once with original register numbers, even when the first
    // relative reference is near the end of the program.
    bool inline_main = false;
    const bool cleaned = skin_.bits || varyings_ != kAllVaryings;
    if (skin_.bits && constants &&
        ((skin_.bits & SkinDecisions::kPreblend) || skin_.LiveSlots() ||
         CountDynamicReads(body_) >= 16)) {
      if (!SplitSkin(constants, &inline_main)) {
        inline_main = CleanBody();
      }
    } else if (cleaned) {
      inline_main = CleanBody();
    }
    if (constants && !constants->split_skin) {
      if (indirect_ && (skin_.bits & SkinDecisions::kRigidPalette) &&
          CompactStaticUniforms(constants, false, true)) {
        constants->rigid_palette = true;
      } else if (indirect_) {
        constants->count = kFloatUniforms;
        for (uint32_t i = 0; i < kFloatUniforms; ++i) {
          constants->source[i] = i;
        }
      } else if (!CompactStaticUniforms(constants, false)) {
        Fatal("invalid static vertex constant", key_.entry);
      }
    }
    const auto& outputs = outputs_;
    const bool split = constants && constants->split_skin;
    const bool prune = split || cleaned;
    string out;
    out.reserve(body_.size() + outputs.size() + 2048);
    if (split) {
      out += Format("uniform vec4 cb[%u];\nuniform vec3 cn[%u];\n",
                    constants->bone_rows, constants->bone_rows);
      if (constants->count) {
        out += Format("uniform vec4 cs[%u];\n", constants->count);
      }
    } else {
      const uint32_t count = constants ? constants->count : kFloatUniforms;
      if (count) out += Format("uniform vec4 c[%u];\n", count);
    }
    out += "uniform vec2 u_depth;\n";
    const uint32_t inputs =
        prune ? key_.input_mask & RegisterMask(body_, 'v') : key_.input_mask;
    for (uint32_t i = 0; i < 16; ++i) {
      if (inputs & (1u << i)) {
        out += Format("attribute vec4 v%u;\n", i);
      }
    }
    if (varyings_ & kVaryColor) {
      out += "varying vec4 v_color;\n";
    }
    if (varyings_ & 1) {
      out += "varying vec4 v_tc0;\n";
    }
    if (varyings_ & 6) {
      out += "varying vec4 v_tc12;\n";
    }
    if (varyings_ & kVaryLighting) {
      out += "varying vec4 v_quat;\nvarying vec3 v_view;\n";
    }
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
    // AQEW multiplies a zero component by its reciprocal for HUD sprites.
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

  uint32_t CollectDecisionMask(VertexPath path) {
    uint32_t mask = 0;
    mask_out_ = &mask;
    skin_ = {};
    ResetMoves();
    path_ = path;
    inner_ = false;
    known_ = -1;
    Emit(key_.entry, kShaderCodeWords, 1);
    mask_out_ = nullptr;
    if (path_ != VertexPath::Dynamic) {
      Fatal("unmatched vertex selector", key_.entry);
    }
    return mask;
  }

 private:
  struct SkinBlock {
    string indent;
    size_t start = 0;
    char lane = 0;
    size_t a0y_start = 0;
    size_t dots_start = 0;
    size_t block_end = 0;
    bool has_acc = false;
  };

  // BCM2763 fails QPU draw allocation if dynamic vec4 loads are reused across
  // vertex/normal consumers. Split into vec4 cb[] + vec3 cn[] with zero reuse.
  bool SplitSkin(VertexConstants* constants, bool* inline_main) {
    if (body_.find(" + aL") != string::npos) {
      return false;
    }
    std::vector<SkinBlock> blocks;
    const string prefix = "r1.xy = (picaMul((c[93].wwww), (v6.";
    size_t pos = 0;
    while (pos < body_.size()) {
      const size_t line_end = body_.find('\n', pos);
      const size_t next_line = line_end == string::npos ? body_.size() : line_end + 1;
      size_t non_ws = pos;
      while (non_ws < body_.size() && body_[non_ws] == ' ') {
        ++non_ws;
      }
      if (body_.compare(non_ws, prefix.size(), prefix) != 0) {
        pos = next_line;
        continue;
      }
      const string indent = body_.substr(pos, non_ws - pos);
      size_t cursor = non_ws + prefix.size();
      if (cursor >= body_.size()) {
        pos = next_line;
        continue;
      }
      const char lane = body_[cursor];
      if (!LaneMaskBits(lane)) {
        pos = next_line;
        continue;
      }
      const string splat(4, lane);
      auto consume = [&](const string& text) {
        if (body_.compare(cursor, text.size(), text) != 0) {
          return false;
        }
        cursor += text.size();
        return true;
      };
      if (!consume(splat + "))).xy;\n") ||
          !consume(indent + "r1.w = (picaMul((c[94].wwww), (v7." + splat + "))).w;\n") ||
          !consume(indent + "a0.x = int((r1.xyyy).x);\n")) {
        pos = next_line;
        continue;
      }
      const size_t a0y_start = cursor;
      if (!consume(indent + "a0.y = int((r1.xyyy).y);\n")) {
        pos = next_line;
        continue;
      }
      const size_t dots_start = cursor;
      bool dots_ok = true;
      for (int k = 0; k < 3; ++k) {
        if (!consume(indent +
                     Format("r3.%c = (vec4(dot((c[%d + a0.x].xyzw), (r15.xyzw)))).%c;\n",
                            "xyz"[k], 20 + k, "xyz"[k]))) {
          dots_ok = false;
          break;
        }
      }
      for (int k = 0; dots_ok && k < 3; ++k) {
        if (!consume(indent +
                     Format("r4.%c = (vec4(dot((c[%d + a0.y].xyzw).xyz, "
                            "(r14.xyzw).xyz))).%c;\n",
                            "xyz"[k], 20 + k, "xyz"[k]))) {
          dots_ok = false;
          break;
        }
      }
      if (!dots_ok) {
        pos = next_line;
        continue;
      }
      size_t block_end = cursor;
      bool has_acc = false;
      if (consume(indent + "r8.xyzw = ((r1.wwww) * (r3.xyzw) + (r8.xyzw)).xyzw;\n") &&
          consume(indent + "r11.xyzw = ((r1.wwww) * (r4.xyzw) + (r11.xyzw)).xyzw;\n")) {
        has_acc = true;
        block_end = cursor;
      }
      blocks.push_back({indent, pos, lane, a0y_start, dots_start, block_end, has_acc});
      pos = block_end;
    }
    if (blocks.size() < 2 || blocks.size() > 4 ||
        CountDynamicReads(body_) != 6 * blocks.size()) {
      return false;
    }
    for (const auto& b : blocks) {
      if (b.has_acc != blocks[0].has_acc) {
        return false;
      }
    }

    const string saved_body = body_;
    const bool four_bone = blocks.size() == 4;
    const bool blend = skin_.bits & SkinDecisions::kPreblend;
    const unsigned live_slots = skin_.LiveSlots();
    if (blend || live_slots) {
      if (four_bone || !blocks.front().has_acc || live_slots > blocks.size()) {
        return false;
      }
      for (size_t i = 0; i < blocks.size(); ++i) {
        if (blocks[i].lane != "xyz"[i]) {
          return false;
        }
      }
    } else if (blocks.size() == 2) {
      return false;
    }
    for (size_t i = blocks.size(); i-- > 0;) {
      const auto& b = blocks[i];
      if (blend || (live_slots && i >= live_slots)) {
        string replacement;
        if (blend && i == 0) {
          // The replacement v6 is a byte offset in rows, not a bone number.
          replacement = b.indent + "a0.x = int(v6.x);\n";
          for (int k = 0; k < 3; ++k) {
            replacement +=
                b.indent +
                Format("r8.%c += dot(cb[a0.x + %d], r15);\n", "xyz"[k], k);
            replacement +=
                b.indent +
                Format("r11.%c += dot(cn[a0.x + %d], r14.xyz);\n", "xyz"[k], k);
          }
        }
        body_.replace(b.start, b.block_end - b.start, replacement);
        continue;
      }
      string repl;
      for (int k = 0; k < 3; ++k) {
        const string idx = k ? Format(" + %d", k) : string();
        if (b.has_acc) {
          repl += b.indent + Format("r8.%c += r1.w * dot(cb[a0.x%s], r15);\n",
                                    "xyz"[k], idx.c_str());
        } else {
          repl += b.indent + Format("r3.%c = dot(cb[a0.x%s], r15);\n",
                                    "xyz"[k], idx.c_str());
        }
      }
      if (!four_bone) {
        for (int k = 0; k < 3; ++k) {
          const string idx = k ? Format(" + %d", k) : string();
          if (b.has_acc) {
            repl += b.indent + Format("r11.%c += r1.w * dot(cn[a0.y%s], r14.xyz);\n",
                                      "xyz"[k], idx.c_str());
          } else {
            repl += b.indent + Format("r4.%c = dot(cn[a0.y%s], r14.xyz);\n",
                                      "xyz"[k], idx.c_str());
          }
        }
        body_.replace(b.dots_start, b.block_end - b.dots_start, repl);
      } else {
        // 4 bones spend 12*4 = 48 scalars on positions, leaving <= 15 for
        // normals; compute dominant-bone normal to stay within 63 scalars.
        if (i == 3) {
          const char* norm = b.has_acc ? "r11" : "r4";
          repl += b.indent + "float bw = v7.x;\n";
          repl += b.indent + "float bi = v6.x;\n";
          repl += b.indent + "float bsel = step(bw, v7.y);\n";
          repl += b.indent + "bw = mix(bw, v7.y, bsel);\n";
          repl += b.indent + "bi = mix(bi, v6.y, bsel);\n";
          repl += b.indent + "bsel = step(bw, v7.z);\n";
          repl += b.indent + "bw = mix(bw, v7.z, bsel);\n";
          repl += b.indent + "bi = mix(bi, v6.z, bsel);\n";
          repl += b.indent + "bsel = step(bw, v7.w);\n";
          repl += b.indent + "bi = mix(bi, v6.w, bsel);\n";
          repl += b.indent + "a0.y = int(c[93].w * bi);\n";
          for (int k = 0; k < 3; ++k) {
            const string idx = k ? Format(" + %d", k) : string();
            repl += b.indent + Format("%s.%c = dot(cn[a0.y%s], r14.xyz);\n",
                                      norm, "xyz"[k], idx.c_str());
          }
        }
        body_.replace(b.a0y_start, b.block_end - b.a0y_start, repl);
      }
    }

    bool can_inline = CleanBody();
    if (!CompactStaticUniforms(constants, true)) {
      body_ = saved_body;
      return false;
    }
    constants->preblend = blend;
    *inline_main = can_inline;
    return true;
  }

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
    if (can_inline && (skin_.bits & SkinDecisions::kNoDiffuse)) {
      // Only remove the RGB add fed by a known zero diffuse product.
      // The product's alpha, ambient term and any normal-based UVs stay live.
      bool zero_rgb = false;
      for (auto& line : lines) {
        if (line.find_first_of("{}") != string::npos) {
          zero_rgb = false;
          continue;
        }
        RegisterStore store;
        if (!store.Parse(line) || store.target != 'r') {
          continue;
        }
        if (store.reg == 4 && (store.lanes & 7)) {
          const auto s = TrimSpaces(line);
          zero_rgb =
              s == "r4.xyzw = (picaMul((c[81].xyzw), (r0.xyzw))).xyzw;" ||
              s == "r4.xyzw = (picaMul((c[84].xyzw), (r0.xyzw))).xyzw;";
        } else if (zero_rgb && store.reg == 10) {
          const auto s = TrimSpaces(line);
          if (s == "r10.xyz = ((r3.xxxx) * (r4.xyzz) + (r10.xyzz)).xyz;" ||
              s == "r10.xyz = ((r3.yyyy) * (r4.xyzz) + (r10.xyzz)).xyz;") {
            line.clear();
          }
        }
      }
    }
    if (can_inline && varyings_ != kAllVaryings) {
      PruneStores(lines, outputs_);
    }
    body_.clear();
    uint8_t hazard[16]{};
    bool force_keep_mul = false;
    for (string& line : lines) {
      if (line.empty()) {
        continue;
      }
      if (skin_.bits) {
        UnwrapVec4Scalar(&line);
        RewritePicaMulLine(&line, hazard, &force_keep_mul);
      }
      body_ += line;
      body_ += '\n';
    }
    return can_inline;
  }

  bool CompactStaticUniforms(VertexConstants* constants, bool split,
                             bool rigid = false) {
    uint8_t slots[kFloatUniforms]{};  // One-based, zero means unseen.
    VertexConstants packed;

    // Keep the palette last so a draw can leave unused bones untouched.
    // Its base is known only once all direct references have been packed.
    struct Fixup {
      size_t pos;
      uint32_t row;
    } fixups[6];

    unsigned fixup_count = 0;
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
      if (j == body_.size()) {
        return false;
      }
      rebuilt.append(body_, start, i - start);
      rebuilt += split ? "cs[" : "c[";
      if (body_[j] == ']') {
        if (!slots[index]) {
          packed.source[packed.count++] = index;
          slots[index] = packed.count;
        }
        rebuilt += std::to_string(slots[index] - 1);
        rebuilt += ']';
        start = j + 1;
      } else {
        if (!rigid || fixup_count == 6 || index < kSkinBoneBase ||
            index >= kSkinBoneBase + 3 ||
            (body_.compare(j, 8, " + a0.x]") &&
             body_.compare(j, 8, " + a0.y]"))) {
          return false;
        }
        fixups[fixup_count++] = {rebuilt.size(), index - kSkinBoneBase};
        rebuilt += '0';
        rebuilt.append(body_, j, 8);
        start = j + 8;
      }
    }
    if (rigid) {
      if (!fixup_count || packed.count + kSkinBoneRows > kFloatUniforms) {
        return false;
      }
      while (fixup_count) {
        const auto& f = fixups[--fixup_count];
        rebuilt.replace(f.pos, 1, std::to_string(packed.count + f.row));
      }
      for (uint32_t row = 0; row < kSkinBoneRows; ++row) {
        packed.source[packed.count++] = kSkinBoneBase + row;
      }
    }
    if (split) {
      if (2 * kSkinBoneRows + packed.count + 1 > 128) {
        return false;
      }
      packed.split_skin = true;
      packed.bone_base = kSkinBoneBase;
      packed.bone_rows = kSkinBoneRows;
    }
    if (start) {
      rebuilt.append(body_, start, string::npos);
      body_.swap(rebuilt);
    }
    *constants = packed;
    return true;
  }

  void Line(int depth, const string& text) {
    if (mask_out_) {
      return;
    }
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

  bool BoolUniform(uint32_t word) {
    return key_.bools & (1u << Bits(word, 22, 4));
  }

  void Arithmetic(int depth, uint32_t word, uint32_t op) {
    const uint32_t pattern = key_.swizzle[Bits(word, 0, 7)];
    const bool inverted = op >= kDphi && op <= kSlti;
    const uint32_t address = Bits(word, 19, 2);
    const uint32_t dest = Bits(word, 21, 5);
    if (op != kMova) {
      const int reg = Bits(word, 12, 7);
      TrackStore(dest, pattern,
                 op == kMov && !address && !(pattern & 16) && reg >= 32
                     ? reg - 32
                     : -1);
    }
    if (mask_out_) {
      if (op > kSlti || (op > kMov && op < kDphi) ||
          (op > kRsq && op < kMova) || op == 7) {
        Fatal("unsupported vertex shader instruction", word);
      }
      return;
    }
    string a, b;
    if (inverted) {
      a = Source(Bits(word, 14, 5), 0, pattern, 1);
      b = Source(Bits(word, 7, 7), address, pattern, 2);
    } else {
      a = Source(Bits(word, 12, 7), address, pattern, 1);
      b = Source(Bits(word, 7, 5), 0, pattern, 2);
    }
    if ((op == kDp3 || op == kDp4) && !address &&
        (pattern & 0x3ffff0) == 0x6c360) {
      // Unnegated identity swizzles on both sources, before uniform compaction.
      const auto row = Bits(word, 12, 7) - 32;
      const auto flags = skin_.bits;
      if ((row >= 4 && row <= 6 && (flags & SkinDecisions::kViewIdentity)) ||
          (row >= 10 && row <= 11 && (flags & SkinDecisions::kUvIdentity))) {
        const char lane = "xyzw"[row >= 10 ? row - 10 : row - 4];
        return Store(depth, dest, pattern, "vec4(" + b + "." + lane + ")");
      }
      if (row < 4 && op == kDp4 && (flags & SkinDecisions::kSparseProjection)) {
        const char lane = "yxzz"[row];
        string sum = a + "." + lane + " * " + b + "." + lane;
        if (row == 2) {
          sum += " + " + a + ".w * " + b + ".w";
        }
        return Store(depth, dest, pattern, "vec4(" + sum + ")");
      }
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

  void ResetMoves() {
    for (auto& reg : moves_) for (auto& lane : reg) lane = -1;
  }

  // Track just direct uniform moves into the first three temporaries.
  void TrackStore(uint32_t dest, uint32_t pattern, int uniform = -1) {
    if ((!skin_.bits && !mask_out_) || dest < 16 || dest > 18) return;
    for (int i = 0; i < 4; ++i) {
      if (pattern & (8u >> i)) {
        moves_[dest - 16][i] = uniform < 0 ? -1 : uniform * 4 + Bits(pattern, 11 - 2 * i, 2);
      }
    }
  }

  int Decision(uint32_t word, uint32_t pattern) {
    const auto src = Bits(word, 7, 5);
    if ((!skin_.bits && !mask_out_) || src < 16 || src > 18 ||
        Bits(word, 19, 2) || Bits(pattern, 4, 1) || Bits(pattern, 13, 1))
      return -1;
    int result = 0;
    uint32_t matched_mask = 0;
    for (int i = 0; i < 2; ++i) {
      const int a = (int(Bits(word, 12, 7)) - 32) * 4 + int(Bits(pattern, 11 - i * 2, 2));
      const int b = moves_[src - 16][Bits(pattern, 20 - i * 2, 2)];
      const int op = Bits(word, 24 - 3 * i, 3);
      int bit = -1;
      if (op == 3 && a == 95 * 4 + i && b == 92 * 4 + 3) bit = i;
      if (op == 0 && a == 93 * 4 + 1 && (b == 80*4+3 || b == 83*4+3 || b == 86*4+3))
        bit = 2 + (b - 80*4 - 3) / 12;
      if (op == 0 && a == 95 * 4 + i && b >= 92*4 && b < 92*4+3)
        bit = 5 + 2 * (b - 92*4) + i;
      if (op == 0 && a == 93 * 4 + i && b >= 89*4 && b < 89*4+3)
        bit = 11 + 2 * (b - 89*4) + i;
      if (bit < 0) return -1;
      matched_mask |= 1u << bit;
      result |= ((skin_.bits >> bit) & 1u) << i;
    }
    if (mask_out_) {
      *mask_out_ |= matched_mask;
      return -1;
    }
    return result;
  }

  bool Take(uint32_t word) const {
    const bool x = (known_ & 1) == int(Bits(word, 25, 1));
    const bool y = (known_ >> 1) == int(Bits(word, 24, 1));
    switch (Bits(word, 22, 2)) {
      case 0: return x || y;
      case 1: return x && y;
      case 2: return x;
      default: return y;
    }
  }

  void Compare(int depth, uint32_t word) {
    static const char* const kOps[] = {"==", "!=", "<", "<=", ">", ">="};
    const uint32_t pattern = key_.swizzle[Bits(word, 0, 7)];
    known_ = Decision(word, pattern);
    const uint32_t ops[2] = {Bits(word, 24, 3), Bits(word, 21, 3)};
    if (ops[0] > 5 || ops[1] > 5) {
      Fatal("unknown vertex shader compare", word);
    }
    if (mask_out_) {
      return;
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
    TrackStore(Bits(word, 24, 5), pattern);
    if (mask_out_) {
      return;
    }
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
            known_ = -1;
            ResetMoves();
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
            if (known_ >= 0 && path_ == VertexPath::Dynamic) {
              if (Take(word)) {
                Emit(pc + 1, dest, depth + 1);
              } else if (num) {
                Emit(dest, dest + num, depth + 1);
              }
              pc = dest + num;
              continue;
            }
            // Only the two leading conditions of the matched shader are uniform.
            if (path_ != VertexPath::Dynamic) {
              if (Bits(word, 22, 2) != (inner_ ? 3u : 2u) ||
                  !Bits(word, inner_ ? 24 : 25, 1) || !num) {
                Fatal("unexpected vertex selector", pc);
              }
              const bool take = path_ == (inner_ ? VertexPath::Second : VertexPath::First);
              if (take || inner_) path_ = VertexPath::Dynamic;
              inner_ = true;
              if (take) {
                Emit(pc + 1, dest, depth + 1);
              } else {
                Emit(dest, dest + num, depth + 1);
              }
              pc = dest + num;
              continue;
            }
            Line(depth, "if " + Condition(word) + " {");
            int saved_moves[3][4]{};
            if (mask_out_) {
              std::memcpy(saved_moves, moves_, sizeof(moves_));
            }
            Emit(pc + 1, dest, depth + 1);
            known_ = -1;
            if (mask_out_) {
              int then_moves[3][4]{};
              std::memcpy(then_moves, moves_, sizeof(moves_));
              std::memcpy(moves_, saved_moves, sizeof(moves_));
              if (num) {
                Line(depth, "} else {");
                Emit(dest, dest + num, depth + 1);
                known_ = -1;
              }
              for (int r = 0; r < 3; ++r) {
                for (int c = 0; c < 4; ++c) {
                  if (moves_[r][c] != then_moves[r][c]) {
                    moves_[r][c] = -1;
                  }
                }
              }
            } else {
              ResetMoves();
              if (num) {
                Line(depth, "} else {");
                Emit(dest, dest + num, depth + 1);
              }
              known_ = -1;
              ResetMoves();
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
            known_ = -1;
            ResetMoves();
            Line(depth, "}");
            pc = dest + 1;
            continue;
          }
          case kJmpu:
          case kJmpc:
            if (dest <= pc || dest > end) {
              RDebug::Printf(GAME_TAG " vs jump at %u to %u, scope end %u", pc, dest, end);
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
            known_ = -1;
            ResetMoves();
            Line(depth, "}");
            pc = dest;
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
    if (varyings_ & kVaryColor) {
      *out += "  v_color = min(abs(vec4(" + get(kColorR, "0.0") + ", " +
              get(kColorR + 1, "0.0") + ", " + get(kColorR + 2, "0.0") + ", " +
              get(kColorR + 3, "0.0") + ")), vec4(1.0));\n";
    }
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
    if (varyings_ & kVaryLighting) {
      *out += "  v_quat = vec4(" + get(kQuatX, "0.0") + ", " +
              get(kQuatX + 1, "0.0") + ", " + get(kQuatX + 2, "0.0") + ", " +
              get(kQuatX + 3, "0.0") + ");\n";
      *out += "  v_view = vec3(" + get(kViewX, "0.0") + ", " +
              get(kViewX + 1, "0.0") + ", " + get(kViewX + 2, "0.0") + ");\n";
    }
  }

  const VertexShaderKey& key_;
  uint32_t varyings_ = kAllVaryings;
  string outputs_;
  bool indirect_ = false;
  VertexPath path_ = VertexPath::Dynamic;
  bool inner_ = false;
  SkinDecisions skin_;
  int moves_[3][4]{};
  int known_ = -1;
  uint32_t* mask_out_ = nullptr;
  string body_;
};

}  // namespace

void SkinDecisions::Specialize(const float (*c)[4], uint32_t varyings) {
  auto identity = [&](unsigned base, unsigned rows) {
    for (unsigned i = 0; i < rows; ++i) {
      for (unsigned j = 0; j < 4; ++j) {
        if (c[base + i][j] != float(i == j)) {
          return false;
        }
      }
    }
    return true;
  };
  if (identity(4, 3)) {
    bits |= kViewIdentity;
  }
  if ((varyings & 7) && identity(10, 2)) {
    bits |= kUvIdentity;
  }
  if (c[0][0] == 0 && c[0][2] == 0 && c[0][3] == 0 && c[1][1] == 0 &&
      c[1][2] == 0 && c[1][3] == 0 && c[2][0] == 0 && c[2][1] == 0 &&
      c[3][0] == 0 && c[3][1] == 0 && c[3][3] == 0) {
    bits |= kSparseProjection;
  }
  if ((varyings & kVaryColor) && c[81][0] == 0 && c[81][1] == 0 &&
      c[81][2] == 0 && c[84][0] == 0 && c[84][1] == 0 && c[84][2] == 0) {
    bits |= kNoDiffuse;
  }
}

uint32_t SkinDecisions::MaskForTexCoords(uint32_t decisions, uint32_t coords) {
  for (unsigned j = 0; j < 3; ++j) {
    if (!(coords & (1u << j))) {
      decisions &= ~((3u << 5 | 3u << 11) << (2 * j));
    }
  }
  return decisions;
}

SkinDecisions SkinDecisions::From(const float (*c)[4], uint32_t mask) {
  uint32_t bits = 0;
  if (mask & 3) {
    bits =
        unsigned(c[95][0] <= c[92][3]) | (unsigned(c[95][1] <= c[92][3]) << 1);
  }
  for (unsigned j = 0; j < 3; ++j) {
    if (mask & (1u << (2 + j))) {
      bits |= unsigned(c[93][1] == c[80 + 3 * j][3]) << (2 + j);
    }
    const unsigned mode = 5 + 2 * j, uv = 11 + 2 * j;
    if (mask & (3u << mode)) {
      bits |= unsigned(c[95][0] == c[92][j]) << mode;
      bits |= unsigned(c[95][1] == c[92][j]) << (mode + 1);
      // TCj reads the UV selector only if neither mode comparison matched.
      if (bits & mask & (3u << mode)) {
        continue;
      }
    }
    if (mask & (3u << uv)) {
      bits |= unsigned(c[93][0] == c[89][j]) << uv;
      bits |= unsigned(c[93][1] == c[89][j]) << (uv + 1);
    }
  }
  return {(bits & mask) | (1u << 17)};
}

bool HasVertexSelector(const VertexShaderKey& key) {
  uint32_t pc = key.entry;
  const auto next = [&]() {
    while (pc < kShaderCodeWords && (key.code[pc] >> 26) == kNop) ++pc;
    return pc < kShaderCodeWords ? key.code[pc++] : 0u;
  };
  const auto move = next();
  const auto cmp = next();
  const auto outer = next();
  if ((move >> 26) != kMov || Bits(move, 21, 5) != 16 || Bits(move, 12, 9) != 32 + 89 ||
      (cmp >> 26) != kCmp || Bits(cmp, 21, 5) != 0 || Bits(cmp, 12, 9) != 32 + 93 ||
      Bits(cmp, 7, 5) != 16 || (outer >> 26) != kIfc || !Bits(outer, 25, 1) ||
      Bits(outer, 22, 2) != 2 || !Bits(outer, 0, 8)) return false;
  const auto m = key.swizzle[move & 127];
  const auto c = key.swizzle[cmp & 127];
  // MOV r0.xy, c89.ww followed by CMP EQ/EQ c93.xy, r0.xy.
  if ((m & 31) != 12 || Bits(m, 9, 4) != 15 || Bits(c, 4, 1) || Bits(c, 13, 1) ||
      Bits(c, 9, 4) != 1 || Bits(c, 18, 4) != 1) return false;
  pc = Bits(outer, 10, 12);
  const auto inner = next();
  return (inner >> 26) == kIfc && Bits(inner, 24, 1) && Bits(inner, 22, 2) == 3 &&
         Bits(inner, 0, 8);
}

std::size_t CountDynamicReads(const std::string& source) {
  std::size_t reads = 0;
  for (std::size_t pos = 0;
       (pos = source.find(" + a0.", pos)) != std::string::npos; pos += 6) {
    ++reads;
  }
  return reads;
}

uint32_t SkinDecisionMask(const VertexShaderKey& key, VertexPath path) {
  return Translator(key).CollectDecisionMask(path);
}

string TranslateVertexShader(const VertexShaderKey& key,
                             VertexConstants* constants, VertexPath path,
                             SkinDecisions skin, uint32_t varyings) {
  return Translator(key).Run(constants, path, skin, varyings);
}

}  // namespace ctr::gpu
