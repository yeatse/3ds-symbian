// PICA200 vertex shader translation. Control flow is rebuilt from the
// structured scopes the ISA encodes: IF/CALL/LOOP carry their ranges, CALLs
// are inlined, uniform branches are resolved from the key, conditional
// forward jumps become if blocks.

#include "gpu/vshader_trans.h"

#include <e32debug.h>

#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <vector>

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

bool UsesHazard(const string& expr, const uint8_t hazard[16]) {
  for (size_t i = 0; i < expr.size(); ++i) {
    if (expr[i] != 'r' || (i > 0 && IsIdentChar(expr[i - 1]))) {
      continue;
    }
    size_t j = i + 1;
    if (j >= expr.size() || !IsDigit(expr[j])) {
      continue;
    }
    uint32_t reg = 0;
    while (j < expr.size() && IsDigit(expr[j])) {
      reg = reg * 10 + static_cast<uint32_t>(expr[j] - '0');
      ++j;
    }
    if (reg >= 16 || (j < expr.size() && IsIdentChar(expr[j]))) {
      continue;
    }
    if (!hazard[reg]) {
      continue;
    }
    if (j < expr.size() && expr[j] == '.') {
      uint8_t used = 0;
      size_t k = j + 1;
      while (k < expr.size()) {
        const uint8_t bit = LaneMaskBits(expr[k]);
        if (!bit) {
          break;
        }
        used |= bit;
        ++k;
      }
      if (used & hazard[reg]) {
        return true;
      }
    } else {
      return true;
    }
  }
  return false;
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
  // Parse assignment "rN.mask [= or +=] rhs;" to update lane hazards.
  const string updated = TrimSpaces(*line);
  if (updated.size() < 6 || updated[0] != 'r' || !IsDigit(updated[1])) {
    return;
  }
  size_t idx = 1;
  uint32_t reg = 0;
  while (idx < updated.size() && IsDigit(updated[idx])) {
    reg = reg * 10 + static_cast<uint32_t>(updated[idx] - '0');
    ++idx;
  }
  if (reg >= 16 || idx >= updated.size() || updated[idx] != '.') {
    return;
  }
  ++idx;
  uint8_t wmask = 0;
  while (idx < updated.size() && LaneMaskBits(updated[idx])) {
    wmask |= LaneMaskBits(updated[idx]);
    ++idx;
  }
  if (!wmask) {
    return;
  }
  bool accumulate = false;
  if (updated.compare(idx, 3, " = ") == 0) {
    idx += 3;
  } else if (updated.compare(idx, 4, " += ") == 0) {
    accumulate = true;
    idx += 4;
  } else {
    return;
  }
  const string rhs = updated.substr(idx);
  const bool rhs_haz = *force_keep_mul ||
                       rhs.find("inversesqrt(") != string::npos ||
                       rhs.find("1.0 /") != string::npos ||
                       rhs.find("log2(") != string::npos ||
                       rhs.find("exp2(") != string::npos ||
                       UsesHazard(rhs, hazard);
  if (rhs_haz) {
    hazard[reg] |= wmask;
  } else if (!accumulate) {
    hazard[reg] &= static_cast<uint8_t>(~wmask);
  }
}

class Translator {
 public:
  explicit Translator(const VertexShaderKey& key) : key_(key) {}

  string Run(VertexConstants* constants, VertexPath path, SkinDecisions skin) {
    skin_ = skin;
    ResetMoves();
    path_ = path;
    constants_ = constants;
    if (constants) {
      *constants = {};
    }
    body_.reserve(8192);
    Emit(key_.entry, kShaderCodeWords, 1);
    if (path_ != VertexPath::Dynamic) Fatal("unmatched vertex selector", key_.entry);
    // Relative indexing needs the original register numbers throughout.
    if (constants && indirect_) {
      body_.clear();
      path_ = path;
      inner_ = false;
      known_ = -1;
      ResetMoves();
      constants_ = nullptr;
      Emit(key_.entry, kShaderCodeWords, 1);
      constants->count = kFloatUniforms;
      for (uint32_t i = 0; i < kFloatUniforms; ++i) constants->source[i] = i;
    }
    bool inline_main = false;
    bool cleaned = false;
    // Split 3/4-bone skinning across cb/cs; CleanBody handles the rest.
    if (skin_.bits && constants && CountDynamicReads(body_) >= 16) {
      SplitSkin(constants, &inline_main);
    } else if (skin_.bits) {
      inline_main = CleanBody();
      cleaned = true;
    }
    string outputs;
    Outputs(&outputs);
    const bool split = constants && constants->split_skin;
    const bool prune = split || cleaned;
    string out;
    out.reserve(body_.size() + outputs.size() + 2048);
    if (split) {
      out += Format("uniform vec4 cb[%u];\n", 2 * constants->bone_rows);
      if (constants->count) {
        out += Format("uniform vec4 cs[%u];\n", constants->count);
      }
    } else {
      const uint32_t count = constants ? constants->count : kFloatUniforms;
      if (count) out += Format("uniform vec4 c[%u];\n", count);
    }
    out += "uniform vec2 u_depth;\n";
    for (uint32_t i = 0; i < 16; ++i) {
      if ((key_.input_mask & (1u << i)) &&
          (!prune || HasIdentifier(body_, Format("v%u", i)))) {
        out += Format("attribute vec4 v%u;\n", i);
      }
    }
    out +=
        "varying vec4 v_color;\nvarying vec4 v_tc0;\nvarying vec4 v_tc12;\n"
        "varying vec4 v_quat;\nvarying vec3 v_view;\n";
    const string combined = prune ? body_ + outputs : string();
    const char* decl_indent = inline_main ? "  " : "";
    string decls;
    for (uint32_t i = 0; i < 16; ++i) {
      const string r = Format("r%u", i);
      if (!prune || HasIdentifier(combined, r)) {
        decls += Format("%svec4 %s = vec4(0.0);\n", decl_indent, r.c_str());
      }
      const string o = Format("o%u", i);
      if (!prune || HasIdentifier(combined, o)) {
        decls += Format("%svec4 %s = vec4(0.0);\n", decl_indent, o.c_str());
      }
    }
    if (!prune || HasIdentifier(combined, "a0")) {
      decls += Format("%sivec2 a0 = ivec2(0);\n", decl_indent);
    }
    if (!prune || HasIdentifier(combined, "aL")) {
      decls += Format("%sint aL = 0;\n", decl_indent);
    }
    if (!prune || HasIdentifier(combined, "cc")) {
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
    constants_ = nullptr;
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
    size_t a0y_start = 0;
    size_t dots_start = 0;
    size_t block_end = 0;
    bool has_acc = false;
  };

  // BCM2763 fails QPU draw allocation if dynamic vec4 loads are reused across
  // vertex/normal consumers, so normals read their own copy of the rows in the
  // second half of cb[]. One array keeps the bone upload to one call per draw;
  // each multi-row glUniform*v blocks the 808 driver for 20-35 us.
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
      blocks.push_back({indent, a0y_start, dots_start, block_end, has_acc});
      pos = block_end;
    }
    if ((blocks.size() != 3 && blocks.size() != 4) ||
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
    for (size_t i = blocks.size(); i-- > 0;) {
      const auto& b = blocks[i];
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
            repl += b.indent + Format("r11.%c += r1.w * dot(cb[a0.y + %u%s].xyz, r14.xyz);\n",
                                      "xyz"[k], kSkinBoneRows, idx.c_str());
          } else {
            repl += b.indent + Format("r4.%c = dot(cb[a0.y + %u%s].xyz, r14.xyz);\n",
                                      "xyz"[k], kSkinBoneRows, idx.c_str());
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
            repl += b.indent + Format("%s.%c = dot(cb[a0.y + %u%s].xyz, r14.xyz);\n",
                                      norm, "xyz"[k], kSkinBoneRows, idx.c_str());
          }
        }
        body_.replace(b.a0y_start, b.block_end - b.a0y_start, repl);
      }
    }

    bool can_inline = CleanBody();
    if (!CompactStaticUniforms(constants)) {
      body_ = saved_body;
      return false;
    }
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
      const string t = TrimSpaces(line);
      if (t.rfind("cc.x = ", 0) != 0 && t.rfind("cc.y = ", 0) != 0) {
        return false;
      }
      return !HasIdentifier(t.substr(7), "cc");
    };
    bool cc_read = false;
    for (const auto& line : lines) {
      if (!is_cc_write(line) && HasIdentifier(line, "cc")) {
        cc_read = true;
        break;
      }
    }
    string cleaned;
    cleaned.reserve(body_.size());
    uint8_t hazard[16]{};
    bool force_keep_mul = false;
    for (string& line : lines) {
      if (!cc_read && is_cc_write(line)) {
        continue;
      }
      UnwrapVec4Scalar(&line);
      RewritePicaMulLine(&line, hazard, &force_keep_mul);
      cleaned += line;
      cleaned += '\n';
    }
    body_.swap(cleaned);
    return can_inline;
  }

  bool CompactStaticUniforms(VertexConstants* constants) {
    bool used[kFloatUniforms]{};
    for (size_t i = 0; i < body_.size(); ++i) {
      if (body_[i] != 'c' || (i > 0 && IsIdentChar(body_[i - 1])) ||
          i + 2 >= body_.size() || body_[i + 1] != '[') {
        continue;
      }
      const size_t close = body_.find(']', i + 2);
      if (close == string::npos || close == i + 2) {
        return false;
      }
      uint32_t idx = 0;
      for (size_t k = i + 2; k < close; ++k) {
        if (!IsDigit(body_[k])) {
          return false;
        }
        idx = idx * 10 + static_cast<uint32_t>(body_[k] - '0');
        if (idx >= kFloatUniforms) {
          return false;
        }
      }
      used[idx] = true;
    }
    int slot_of[kFloatUniforms];
    uint32_t count = 0;
    for (uint32_t i = 0; i < kFloatUniforms; ++i) {
      if (used[i]) {
        slot_of[i] = static_cast<int>(count);
        constants->source[count++] = static_cast<uint8_t>(i);
      } else {
        slot_of[i] = -1;
      }
    }
    if (2 * kSkinBoneRows + count + 1 > 128) {
      return false;
    }
    string rebuilt;
    rebuilt.reserve(body_.size());
    for (size_t i = 0; i < body_.size();) {
      if (body_[i] == 'c' && (i == 0 || !IsIdentChar(body_[i - 1])) &&
          i + 2 < body_.size() && body_[i + 1] == '[') {
        const size_t close = body_.find(']', i + 2);
        uint32_t idx = 0;
        for (size_t k = i + 2; k < close; ++k) {
          idx = idx * 10 + static_cast<uint32_t>(body_[k] - '0');
        }
        rebuilt += Format("cs[%d]", slot_of[idx]);
        i = close + 1;
      } else {
        rebuilt += body_[i++];
      }
    }
    body_.swap(rebuilt);
    constants->count = count;
    constants->split_skin = true;
    constants->bone_base = kSkinBoneBase;
    constants->bone_rows = kSkinBoneRows;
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
    if (constants_ && !address) {
      uint32_t slot = 0;
      while (slot < constants_->count && constants_->source[slot] != index) ++slot;
      if (slot == constants_->count) constants_->source[constants_->count++] = index;
      return Format("c[%u]", slot);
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
    if (op != kMova) {
      const int reg = Bits(word, 12, 7);
      TrackStore(dest, pattern, op == kMov && !address && !(pattern & 16) && reg >= 32
                                    ? reg - 32 : -1);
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
        RDebug::Printf("OOT3D vs unsupported opcode 0x%02x word 0x%08x", op, word);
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
    const string a = Source(Bits(word, 12, 7), Bits(word, 19, 2), pattern, 1);
    const string b = Source(Bits(word, 7, 5), 0, pattern, 2);
    known_ = Decision(word, pattern);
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
    TrackStore(Bits(word, 24, 5), pattern);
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
  VertexConstants* constants_ = nullptr;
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

SkinDecisions SkinDecisions::From(const float (*c)[4]) {
  SkinDecisions result{1u << 17};
  for (int i = 0; i < 2; ++i) {
    result.bits |= unsigned(c[95][i] <= c[92][3]) << i;
    for (int j = 0; j < 3; ++j) {
      result.bits |= unsigned(c[95][i] == c[92][j]) << (5 + 2*j + i);
      result.bits |= unsigned(c[93][i] == c[89][j]) << (11 + 2*j + i);
    }
  }
  for (int j = 0; j < 3; ++j) {
    result.bits |= unsigned(c[93][1] == c[80 + 3*j][3]) << (2 + j);
  }
  return result;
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

string TranslateVertexShader(const VertexShaderKey& key, VertexConstants* constants,
                             VertexPath path, SkinDecisions skin) {
  return Translator(key).Run(constants, path, skin);
}

}  // namespace oot3d::gpu
