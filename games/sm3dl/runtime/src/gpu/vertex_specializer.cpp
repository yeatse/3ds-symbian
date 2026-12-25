#include "gpu/vertex_specializer.h"

#include <bitset>
#include <cstring>
#include <memory>

#include <cmath>

namespace sm3dl::gpu {
namespace {

using std::uint32_t;
using std::uint8_t;

enum : uint32_t {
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
  kCmp = 0x2E,
  kMadi = 0x30,
  kMad = 0x38,
};

constexpr uint32_t kMaxNodes = 2048;
constexpr uint32_t kMaxUnroll = 8;
constexpr uint32_t kUniformReg = 0x20;
// Mode switches come from one constant, bone indices from two. Values mixed from
// more are animation, such as a matrix times a constant normal: deciding by it
// would need a new evaluation in every frame.
constexpr size_t kMaxMixed = 2;

uint32_t Bits(uint32_t v, uint32_t pos, uint32_t len) {
  return (v >> pos) & ((1u << len) - 1);
}

using Lanes = std::bitset<4 * (kFloatUniforms + 16)>;

struct Value {
  bool known = false;
  float v = 0;
  Lanes from;
};

struct State {
  Value temp[16][4];
  Value cc[2];
  Value address[2];  // a0.x, a0.y as whole numbers
};

struct Node {
  enum Kind : uint8_t { Plain, If, Loop, End, Break } kind = Plain;

  uint32_t word = 0;
  std::vector<Node> then, other;
  int step = -1;  // DerivedRows step whose result this instruction applies
};

// Register operands of an arithmetic, compare or multiply-add instruction.
struct Operands {
  uint32_t op = 0, pattern = 0, dest = 0, mask = 0;
  uint32_t count = 2, reg[3] = {};
  uint32_t address = 0;   // of the source below: 0, a0.x, a0.y or aL
  uint32_t relative = 0;  // which source may be relative
  uint32_t reg_shift = 0, address_shift = 0;  // where the word encodes it

  Operands(const VertexShaderKey& key, uint32_t word) {
    op = word >> 26;
    if (op >= kMadi) {
      const bool inverted = op < kMad;
      op = kMad;
      pattern = key.swizzle[Bits(word, 0, 5)];
      dest = Bits(word, 24, 5);
      count = 3;
      relative = inverted ? 2 : 1;
      reg_shift = inverted ? 5 : 10;
      address_shift = 22;
      reg[0] = Bits(word, 17, 5);
      reg[1] = inverted ? Bits(word, 12, 5) : Bits(word, 10, 7);
      reg[2] = inverted ? Bits(word, 5, 7) : Bits(word, 5, 5);
    } else {
      const bool inverted = op >= kDphi && op <= kSlti;
      pattern = key.swizzle[Bits(word, 0, 7)];
      dest = Bits(word, 21, 5);
      relative = inverted ? 1 : 0;
      reg_shift = inverted ? 7 : 12;
      address_shift = 19;
      reg[0] = inverted ? Bits(word, 14, 5) : Bits(word, 12, 7);
      reg[1] = inverted ? Bits(word, 7, 7) : Bits(word, 7, 5);
      if ((op & ~1u) == kCmp) {
        op = kCmp;
        dest = 0;
      }
    }
    mask = op == kCmp ? 0 : pattern & 15;
    // Only uniforms can be read relative to an address register.
    if (reg[relative] >= kUniformReg) {
      address = Bits(word, address_shift, 2);
    }
  }

  uint32_t Selector(uint32_t source, uint32_t lane) const {
    static constexpr uint32_t kShift[] = {5, 14, 23};
    return Bits(pattern, kShift[source] + 6 - 2 * lane, 2);
  }

  bool Negated(uint32_t source) const {
    static constexpr uint32_t kShift[] = {4, 13, 22};
    return Bits(pattern, kShift[source], 1);
  }

  // Swizzle positions of each source that destination lane l depends on.
  void Reads(uint32_t l, uint8_t positions[3]) const {
    const uint8_t own = 1u << l;
    positions[0] = positions[1] = positions[2] = 0;
    switch (op) {
      case kAdd:
      case kMul:
      case kSge:
      case kSlt:
      case kMax:
      case kMin:
      case kSgei:
      case kSlti:
      case kCmp:
        positions[0] = positions[1] = own;
        return;
      case kMad:
        positions[0] = positions[1] = positions[2] = own;
        return;
      case kMov:
      case kFlr:
      case kMova:
        positions[0] = own;
        return;
      case kDp3:
        positions[0] = positions[1] = 7;
        return;
      case kDp4:
        positions[0] = positions[1] = 15;
        return;
      case kDph:
      case kDphi:
        positions[0] = 7;
        positions[1] = 15;
        return;
      case kDst:
      case kDsti:
        if (l == 1) {
          positions[0] = positions[1] = 2;
        }
        if (l == 2) {
          positions[0] = 4;
        }
        if (l == 3) {
          positions[1] = 8;
        }
        return;
      default:  // EX2, LG2, RCP, RSQ
        positions[0] = 1;
    }
  }
};

bool Supported(uint32_t op) {
  return op <= kLg2 || (op >= kMul && op <= kRsq) || op == kMova ||
         op == kMov || (op >= kDphi && op <= kSlti);
}

float PicaMul(float a, float b) {
  return a == 0 || b == 0 ? 0 : a * b;
}

float Compute(uint32_t op, uint32_t l, const float s[3][4]) {
  const float *a = s[0], *b = s[1];
  switch (op) {
    case kAdd:
      return a[l] + b[l];
    case kMul:
      return PicaMul(a[l], b[l]);
    case kMad:
      return a[l] * b[l] + s[2][l];
    case kDp3:
      return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
    case kDp4:
      return a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3];
    case kDph:
    case kDphi:
      return a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + b[3];
    case kDst:
    case kDsti:
      return l == 0 ? 1.f : l == 1 ? a[1] * b[1] : l == 2 ? a[2] : b[3];
    case kSge:
    case kSgei:
      return a[l] >= b[l] ? 1.f : 0.f;
    case kSlt:
    case kSlti:
      return a[l] < b[l] ? 1.f : 0.f;
    case kMax:
      return a[l] > b[l] ? a[l] : b[l];
    case kMin:
      return a[l] < b[l] ? a[l] : b[l];
    case kFlr:
      return std::floor(a[l]);
    case kEx2:
      return std::exp2(a[0]);
    case kLg2:
      return std::log2(a[0]);
    case kRcp:
      return 1.f / a[0];
    case kRsq:
      return 1.f / std::sqrt(a[0]);
    default:
      return a[l];  // MOV
  }
}

bool Compare(uint32_t op, float a, float b) {
  switch (op) {
    case 0:
      return a == b;
    case 1:
      return a != b;
    case 2:
      return a < b;
    case 3:
      return a <= b;
    case 4:
      return a > b;
    default:
      return a >= b;
  }
}

class Evaluator {
 public:
  Evaluator(const VertexShaderKey& key, const DrawConstants& draw)
      : key_(key), draw_(draw), state_(new State) {
    // Unwritten temporaries read as zero, as in the generated GLSL.
    for (auto& reg : state_->temp) {
      for (auto& lane : reg) {
        lane.known = true;
      }
    }
  }

  bool Run(std::vector<Node>* out) {
    Walk(key_.entry, kShaderCodeWords, *out, 0);
    return ok_;
  }

  const Lanes& used() const { return used_; }

 private:
  bool Fail() {
    ok_ = false;
    return false;
  }

  Value Constant(uint32_t lane) const {
    Value v;
    const uint32_t bits = draw_.Lane(lane);
    v.known = true;
    std::memcpy(&v.v, &bits, 4);
    v.from.set(lane);
    return v;
  }

  Value Read(uint32_t reg, uint32_t address, uint32_t lane) const {
    if (reg < 0x10) {
      if (!(key_.input_mask & (1u << reg))) {
        Value zero;
        zero.known = true;
        return zero;
      }
      return draw_.fixed_mask & (1u << reg)
                 ? Constant(4 * (kFloatUniforms + reg) + lane)
                 : Value{};
    }
    if (reg < kUniformReg) {
      return state_->temp[reg - 0x10][lane];
    }
    return address || reg - kUniformReg >= kFloatUniforms
               ? Value{}
               : Constant(4 * (reg - kUniformReg) + lane);
  }

  // Replaces a relative read by a direct one where the address is known.
  void Resolve(uint32_t* word, Operands* o) {
    if (!o->address || o->address == 3) {
      return;
    }
    const Value& a = state_->address[o->address - 1];
    if (!a.known) {
      return;
    }
    used_ |= a.from;
    const float index = a.v + static_cast<float>(o->reg[o->relative]);
    if (!(index >= kUniformReg && index < kUniformReg + kFloatUniforms)) {
      return;
    }
    const uint32_t reg = static_cast<uint32_t>(index);
    *word &= ~(127u << o->reg_shift | 3u << o->address_shift);
    *word |= reg << o->reg_shift;
    o->reg[o->relative] = reg;
    o->address = 0;
  }

  // Fetches what lane l reads. False if any of it is unknown.
  bool Fetch(const Operands& o, uint32_t l, float s[3][4], Lanes* from) const {
    uint8_t positions[3];
    o.Reads(l, positions);
    for (uint32_t n = 0; n < o.count; ++n) {
      for (uint32_t i = 0; i < 4; ++i) {
        if (!(positions[n] & (1u << i))) {
          continue;
        }
        const Value v =
            Read(o.reg[n], n == o.relative ? o.address : 0, o.Selector(n, i));
        if (!v.known) {
          return false;
        }
        s[n][i] = o.Negated(n) ? -v.v : v.v;
        *from |= v.from;
      }
    }
    return from->count() <= kMaxMixed;
  }

  bool Instruction(uint32_t word, std::vector<Node>& out) {
    Operands o(key_, word);
    if (o.op != kMad && o.op != kCmp && !Supported(o.op)) {
      return Fail();
    }
    Resolve(&word, &o);
    undecided_ += o.address != 0;
    Value result[4];
    if (o.op == kCmp) {
      for (uint32_t i = 0; i < 2; ++i) {
        const uint32_t test = Bits(word, 24 - 3 * i, 3);
        if (test > 5) {
          return Fail();
        }
        float s[3][4];
        Value& r = result[i];
        r.known = Fetch(o, i, s, &r.from);
        if (r.known) {
          r.v = Compare(test, s[0][i], s[1][i]);
        }
      }
      state_->cc[0] = result[0];
      state_->cc[1] = result[1];
    } else {
      if (o.op != kMova && o.dest >= 0x20) {
        return Fail();
      }
      for (uint32_t l = 0; l < 4; ++l) {
        if (!(o.mask & (8u >> l))) {
          continue;
        }
        float s[3][4];
        Value& r = result[l];
        r.known = Fetch(o, l, s, &r.from);
        if (r.known) {
          r.v = Compute(o.op, l, s);
        }
      }
      for (uint32_t l = 0; l < 4; ++l) {
        if (!(o.mask & (8u >> l))) {
          continue;
        }
        if (o.op == kMova) {
          if (l < 2) {
            // Out of the register file's reach means leaving it to the GPU.
            result[l].known = result[l].known && std::fabs(result[l].v) < 256.f;
            result[l].v = std::trunc(result[l].v);
            state_->address[l] = result[l];
          }
        } else if (o.dest >= 0x10) {
          state_->temp[o.dest - 0x10][l] = result[l];
        }
      }
    }
    return Add(out, {Node::Plain, word, {}, {}, -1});
  }

  bool Add(std::vector<Node>& out, Node node) {
    if (++nodes_ > kMaxNodes) {
      return Fail();
    }
    out.push_back(std::move(node));
    return true;
  }

  // 1 or 0 for a decided condition, -1 for one that varies by vertex.
  int Condition(uint32_t word) {
    const uint32_t mode = Bits(word, 22, 2);
    int side[2];
    for (uint32_t i = 0; i < 2; ++i) {
      const Value& cc = state_->cc[i];
      const bool read = mode < 2 || mode - 2 == i;
      side[i] = -1;
      if (read && cc.known) {
        used_ |= cc.from;
        side[i] = (cc.v != 0) == bool(Bits(word, 25 - i, 1));
      }
    }
    switch (mode) {
      case 0:
        return side[0] == 1 || side[1] == 1 ? 1 : side[0] | side[1] ? -1 : 0;
      case 1:
        return !side[0] || !side[1] ? 0 : side[0] < 0 || side[1] < 0 ? -1 : 1;
      default:
        return side[mode - 2];
    }
  }

  bool BoolUniform(uint32_t word) const {
    return key_.bools & (1u << Bits(word, 22, 4));
  }

  void Merge(Value& a, const Value& b) {
    if (a.known && b.known) {
      used_ |= a.from | b.from;
      a.known = std::memcmp(&a.v, &b.v, 4) == 0;
    } else {
      a.known = false;
    }
  }

  // Walks both sides of an undecided branch. False if neither continues.
  bool Fork(uint32_t condition, uint32_t then_pc, uint32_t then_end,
            uint32_t other_pc, uint32_t other_end, std::vector<Node>& out,
            int depth) {
    Node node{Node::If, condition, {}, {}, -1};
    std::unique_ptr<State> before(new State(*state_));
    const bool a = Walk(then_pc, then_end, node.then, depth + 1);
    std::swap(state_, before);
    const bool b = Walk(other_pc, other_end, node.other, depth + 1);
    if (!ok_) {
      return false;
    }
    if (a && b) {
      for (int r = 0; r < 16; ++r) {
        for (int l = 0; l < 4; ++l) {
          Merge(state_->temp[r][l], before->temp[r][l]);
        }
      }
      for (int i = 0; i < 2; ++i) {
        Merge(state_->cc[i], before->cc[i]);
        Merge(state_->address[i], before->address[i]);
      }
    } else if (a) {
      std::swap(state_, before);
    }
    return Add(out, std::move(node)) && (a || b);
  }

  // Negated condition bits of a conditional instruction.
  static uint32_t Negate(uint32_t word) {
    word ^= 3u << 24;
    if (Bits(word, 22, 2) < 2) {
      word ^= 1u << 22;
    }
    return word;
  }

  static bool HasExit(const std::vector<Node>& nodes) {
    for (const Node& node : nodes) {
      if (node.kind == Node::Break || node.kind == Node::End || HasExit(node.then) ||
          HasExit(node.other)) {
        return true;
      }
    }
    return false;
  }

  // Repeats the body of a loop, such as the one over the lights, if that turns
  // all its relative reads into direct ones. The 808 takes few of the former.
  bool Unroll(uint32_t word, uint32_t pc, std::vector<Node>& out, int depth) {
    const uint32_t dest = Bits(word, 10, 12);
    const uint32_t count = (key_.ints[Bits(word, 22, 2)] & 255) + 1;
    if (count > kMaxUnroll) return false;
    const State before = *state_;
    const Lanes used = used_;
    const uint32_t nodes = nodes_, undecided = undecided_;
    std::vector<Node> body;
    bool good = true;
    for (uint32_t i = 0; good && i < count; ++i) {
      good = Walk(pc + 1, dest + 1, body, depth + 1);
    }
    if (good && undecided_ == undecided && !HasExit(body)) {
      for (Node& node : body) out.push_back(std::move(node));
      return true;
    }
    ok_ = true;
    *state_ = before;
    used_ = used;
    nodes_ = nodes;
    undecided_ = undecided;
    return false;
  }

  // Appends [pc, end). False once every path has left the scope.
  bool Walk(uint32_t pc, uint32_t end, std::vector<Node>& out, int depth) {
    if (depth > 24) {
      return Fail();
    }
    while (ok_ && pc < end) {
      if (pc >= kShaderCodeWords) {
        return Fail();
      }
      const uint32_t word = key_.code[pc];
      const uint32_t op = word >> 26;
      const uint32_t dest = Bits(word, 10, 12);
      const uint32_t num = Bits(word, 0, 8);
      if (op >= kCmp || op < kBreak) {
        if (!Instruction(word, out)) {
          return false;
        }
        ++pc;
        continue;
      }
      switch (op) {
        case kNop:
          break;
        case kEnd:
          Add(out, {Node::End, 0, {}, {}, -1});
          return false;
        case kBreak:
          Add(out, {Node::Break, word, {}, {}, -1});
          return false;
        case kBreakc:
          Add(out, {Node::Break, word, {}, {}, -1});
          break;
        case kCallu:
          if (!BoolUniform(word)) {
            break;
          }
          [[fallthrough]];
        case kCall:
          if (!Walk(dest, dest + num, out, depth + 1)) {
            return false;
          }
          break;
        case kCallc: {
          const int taken = Condition(word);
          if (!taken) {
            break;
          }
          if (!(taken > 0 ? Walk(dest, dest + num, out, depth + 1)
                          : Fork(word, dest, dest + num, 0, 0, out, depth))) {
            return false;
          }
          break;
        }
        case kIfu:
        case kIfc: {
          const int taken = op == kIfu ? BoolUniform(word) : Condition(word);
          if (!(taken < 0
                    ? Fork(word, pc + 1, dest, dest, dest + num, out, depth)
                : taken ? Walk(pc + 1, dest, out, depth + 1)
                        : Walk(dest, dest + num, out, depth + 1))) {
            return false;
          }
          pc = dest + num;
          continue;
        }
        case kLoop: {
          if (Unroll(word, pc, out, depth)) {
            pc = dest + 1;
            continue;
          }
          // Registers hold unknown values from the second iteration on.
          Node node{Node::Loop, word, {}, {}, -1};
          state_.reset(new State);
          Walk(pc + 1, dest + 1, node.then, depth + 1);
          state_.reset(new State);
          if (!Add(out, std::move(node))) {
            return false;
          }
          pc = dest + 1;
          continue;
        }
        case kJmpu:
        case kJmpc: {
          const int taken =
              op == kJmpu ? BoolUniform(word) == !(num & 1) : Condition(word);
          if (!taken) {
            break;
          }
          if (dest <= pc || dest > end) {
            return Fail();
          }
          if (taken > 0) {
            pc = dest;
            continue;
          }
          // As in the translator: a skipped block that ends in a jump makes
          // the code up to that jump's target the other branch.
          const uint32_t last = key_.code[dest - 1];
          const uint32_t past = Bits(last, 10, 12);
          const bool diamond = dest - 1 > pc && (last >> 26) == kJmpu &&
                               BoolUniform(last) == !(last & 1) &&
                               past > dest && past <= end;
          if (!Fork(Negate(word), pc + 1, diamond ? dest - 1 : dest, dest,
                    diamond ? past : dest, out, depth)) {
            return false;
          }
          pc = diamond ? past : dest;
          continue;
        }
        default:
          return Fail();
      }
      ++pc;
    }
    return ok_;
  }

  const VertexShaderKey& key_;
  const DrawConstants& draw_;
  std::unique_ptr<State> state_;
  Lanes used_;
  uint32_t nodes_ = 0;
  uint32_t undecided_ = 0;  // relative reads that stay relative
  bool ok_ = true;
};

// Lanes read later, as bit masks in xyzw order from bit 0.
struct Live {
  uint8_t temp[16]{}, out[16]{};
  uint8_t cc = 0, address = 0;

  void Join(const Live& o) {
    for (int i = 0; i < 16; ++i) {
      temp[i] |= o.temp[i], out[i] |= o.out[i];
    }
    cc |= o.cc;
    address |= o.address;
  }

  void All(const Live& exit) {
    *this = exit;
    for (auto& t : temp) {
      t = 15;
    }
    cc = address = 3;
  }
};

class Pruner {
 public:
  Pruner(const VertexShaderKey& key, uint32_t varyings) : key_(key) {
    for (uint32_t reg = 0, k = 0; reg < 16 && k < 7; ++reg) {
      if (!(key.output_mask & (1u << reg))) {
        continue;
      }
      for (uint32_t c = 0; c < 4; ++c) {
        if (Used(Bits(key.outmap[k], 8 * c, 5), varyings)) {
          exit_.out[reg] |= 1u << c;
        }
      }
      ++k;
    }
  }

  void Run(std::vector<Node>& nodes) {
    Live live = exit_;
    Prune(nodes, live);
  }

 private:
  static bool Used(uint32_t semantic, uint32_t varyings) {
    if (semantic < 4) {
      return true;
    }
    if (semantic < 8) {
      return varyings & (kVaryNormal | kVaryTangent);
    }
    if (semantic < 12) {
      return varyings & kVaryColor;
    }
    if (semantic < 14 || semantic == 16) {
      return varyings & 1;
    }
    if (semantic < 16) {
      return varyings & 2;
    }
    if (semantic >= 18 && semantic < 21) {
      return varyings & kVaryView;
    }
    return (semantic == 22 || semantic == 23) && (varyings & 4);
  }

  // Updates `live` across one instruction. False if nothing needs it.
  bool Step(uint32_t word, Live& live) const {
    const Operands o(key_, word);
    uint32_t lanes = 0;  // written and needed
    if (o.op == kCmp) {
      lanes = live.cc;
      live.cc = 0;
    } else {
      for (uint32_t l = 0; l < 4; ++l) {
        if (o.mask & (8u >> l)) {
          lanes |= 1u << l;
        }
      }
      uint8_t& target = o.op == kMova   ? live.address
                        : o.dest < 0x10 ? live.out[o.dest]
                                        : live.temp[o.dest - 0x10];
      const uint32_t written = lanes;
      lanes &= target;
      target &= ~written;
    }
    if (!lanes) {
      return false;
    }
    for (uint32_t l = 0; l < 4; ++l) {
      if (!(lanes & (1u << l))) {
        continue;
      }
      uint8_t positions[3];
      o.Reads(l, positions);
      for (uint32_t n = 0; n < o.count; ++n) {
        if (o.reg[n] < 0x10 || o.reg[n] >= kUniformReg) {
          continue;
        }
        for (uint32_t i = 0; i < 4; ++i) {
          if (positions[n] & (1u << i)) {
            live.temp[o.reg[n] - 0x10] |= 1u << o.Selector(n, i);
          }
        }
      }
    }
    if (o.address == 1 || o.address == 2) {
      live.address |= o.address;
    }
    return true;
  }

  void Prune(std::vector<Node>& nodes, Live& live) const {
    size_t kept = nodes.size();
    for (size_t i = nodes.size(); i-- > 0;) {
      Node& node = nodes[i];
      bool keep = true;
      switch (node.kind) {
        case Node::Plain:
          keep = Step(node.word, live);
          break;
        case Node::End:
          live = exit_;
          break;
        case Node::Break:
          live.All(exit_);
          break;
        case Node::Loop: {
          live.All(exit_);
          Live body = live;
          Prune(node.then, body);
          break;
        }
        case Node::If: {
          Live other = live;
          Prune(node.then, live);
          Prune(node.other, other);
          keep = !node.then.empty() || !node.other.empty();
          live.Join(other);
          if (keep) {
            const uint32_t mode = Bits(node.word, 22, 2);
            live.cc |= mode < 2 ? 3 : 1u << (mode - 2);
          }
          break;
        }
      }
      if (keep && --kept != i) {
        nodes[kept] = std::move(node);
      }
    }
    nodes.erase(nodes.begin(), nodes.begin() + kept);
  }

  const VertexShaderKey& key_;
  Live exit_;
};

template <typename Visit>
void ForEach(const std::vector<Node>& nodes, Visit visit) {
  for (const Node& node : nodes) {
    visit(node);
    ForEach(node.then, visit);
    ForEach(node.other, visit);
  }
}

// Finds temporaries and outputs that are affine in one vertex input through
// more than one product, and computes them from the input directly.
class Folder {
 public:
  Folder(const VertexShaderKey& key, const DrawConstants& draw)
      : key_(key),
        inputs_(draw.implied_w & ~draw.fixed_mask & key.input_mask) {}

  // Returns false, with the nodes unchanged, if nothing was folded.
  bool Run(std::vector<Node>& nodes, uint32_t varyings,
           SpecializedVertex* out) {
    bool relative = false;
    std::bitset<kSwizzleWords> patterns;
    ForEach(nodes, [&](const Node& node) {
      if (node.kind != Node::Plain) {
        return;
      }
      relative |= Operands(key_, node.word).address != 0;
      patterns.set(node.word >> 26 >= kMadi ? node.word & 31 : node.word & 127);
    });
    if (relative) {
      return false;  // every uniform row may be in use
    }
    out->swizzle.assign(key_.swizzle, key_.swizzle + kSwizzleWords);
    uint32_t free = kSwizzleWords;
    for (uint32_t l = 0; l < 4; ++l) {
      while (free && patterns[free - 1]) {
        --free;
      }
      if (!free) {
        return false;
      }
      pattern_[l] = --free;
      out->swizzle[free] = 0x1bu << 5 | 0x1bu << 14 | 8u >> l;
    }
    VertexShaderKey key = key_;
    key.swizzle = out->swizzle.data();

    std::vector<Node> folded;
    for (const Node& node : nodes) {
      folded.push_back(node);
      if (node.kind == Node::Plain) {
        Track(node.word, folded);
      } else {
        ForEach(node.then, [&](const Node& n) { Forget(n); });
        ForEach(node.other, [&](const Node& n) { Forget(n); });
      }
    }
    Pruner(key, varyings).Run(folded);
    if (!Finish(folded, out)) {
      return false;
    }
    nodes = std::move(folded);
    return true;
  }

 private:
  struct Symbol {
    enum Kind : uint8_t { Unknown, Constant, Affine } kind = Unknown;

    uint8_t input = 0;
    bool offset = false;  // has a constant term
    uint16_t operand = 0;
  };

  Symbol Read(const Operands& o, uint32_t n, uint32_t position) const {
    const uint32_t reg = o.reg[n], lane = o.Selector(n, position);
    Symbol s;
    if (reg >= kUniformReg) {
      if (reg - kUniformReg >= kFloatUniforms) {
        return s;
      }
      s.kind = Symbol::Constant;
      s.operand = static_cast<uint16_t>(4 * (reg - kUniformReg) + lane);
      return s;
    }
    if (reg >= 0x10) {
      return temp_[reg - 0x10][lane];
    }
    if (!(inputs_ & (1u << reg))) {
      return s;
    }
    s.kind = lane == 3 ? Symbol::Constant : Symbol::Affine;
    s.input = static_cast<uint8_t>(reg);
    s.operand = static_cast<uint16_t>(DerivedRows::kInput + lane);
    return s;
  }

  void Forget(const Node& node) {
    if (node.kind != Node::Plain) {
      return;
    }
    const Operands o(key_, node.word);
    if (o.op == kCmp || o.op == kMova || o.dest < 0x10) {
      return;
    }
    for (uint32_t l = 0; l < 4; ++l) {
      if (o.mask & (8u >> l)) {
        temp_[o.dest - 0x10][l] = {};
      }
    }
  }

  // Result of lane l as a new step. `chained` tells that it goes through an
  // earlier product, so that computing it from the input saves something.
  Symbol Sum(const Operands& o, uint32_t l, bool* chained) {
    std::vector<DerivedRows::Term> terms;
    Symbol result;
    result.kind = Symbol::Constant;
    bool ok = steps_.size() < DerivedRows::kMaxSteps;
    const auto add = [&](Symbol x, Symbol k, float sign) {
      if (x.kind == Symbol::Constant) {
        std::swap(x, k);
      }
      if (x.kind == Symbol::Unknown || k.kind != Symbol::Constant) {
        ok = false;
        return;
      }
      if (x.kind == Symbol::Affine) {
        if (result.kind == Symbol::Affine && result.input != x.input) {
          ok = false;
        }
        result.kind = Symbol::Affine;
        result.input = x.input;
        result.offset |= x.offset;
        *chained |= x.operand >= DerivedRows::kStep;
      } else {
        result.offset = true;
      }
      terms.push_back({x.operand, k.operand, sign});
    };
    const auto sign = [&](uint32_t n) {
      return o.Negated(n) ? -1.f : 1.f;
    };
    const auto product = [&](uint32_t i) {
      add(Read(o, 0, i), Read(o, 1, i), sign(0) * sign(1));
    };
    Symbol one;
    one.kind = Symbol::Constant;
    one.operand = DerivedRows::kOne;
    const auto single = [&](uint32_t n, uint32_t i) {
      add(Read(o, n, i), one, sign(n));
    };
    switch (o.op) {
      case kMov:
        single(0, l);
        break;
      case kAdd:
        single(0, l), single(1, l);
        break;
      case kMul:
        product(l);
        break;
      case kMad:
        product(l), single(2, l);
        break;
      case kDp3:
        for (uint32_t i = 0; i < 3; ++i) {
          product(i);
        }
        break;
      case kDp4:
        for (uint32_t i = 0; i < 4; ++i) {
          product(i);
        }
        break;
      case kDph:
      case kDphi:
        for (uint32_t i = 0; i < 3; ++i) {
          product(i);
        }
        single(1, 3);
        break;
      default:
        ok = false;
    }
    if (!ok) {
      return {};
    }
    result.operand = static_cast<uint16_t>(DerivedRows::kStep + steps_.size());
    steps_.push_back({std::move(terms), result.input});
    return result;
  }

  void Track(uint32_t word, std::vector<Node>& out) {
    const Operands o(key_, word);
    if (o.op == kCmp || o.op == kMova) {
      return;
    }
    Symbol result[4];
    for (uint32_t l = 0; l < 4; ++l) {
      if (!(o.mask & (8u >> l))) {
        continue;
      }
      if (o.op == kMov && !o.Negated(0)) {
        result[l] = Read(o, 0, l);
        continue;
      }
      bool chained = false;
      result[l] = Sum(o, l, &chained);
      const bool wide =
          o.op == kDp3 || o.op == kDp4 || o.op == kDph || o.op == kDphi;
      if (result[l].kind != Symbol::Affine || !chained || !wide) {
        continue;
      }
      // The uniform row is filled in by Finish.
      Node node;
      node.step = result[l].operand - DerivedRows::kStep;
      const uint32_t input = result[l].input;
      node.word =
          o.dest << 21 | pattern_[l] |
          (result[l].offset ? kDphi << 26 | input << 14 | kUniformReg << 7
                            : kDp3 << 26 | kUniformReg << 12 | input << 7);
      out.push_back(std::move(node));
    }
    if (o.dest < 0x10) {
      return;
    }
    for (uint32_t l = 0; l < 4; ++l) {
      if (o.mask & (8u >> l)) {
        temp_[o.dest - 0x10][l] = result[l];
      }
    }
  }

  bool Finish(std::vector<Node>& nodes, SpecializedVertex* out) {
    std::bitset<kFloatUniforms> used;
    ForEach(nodes, [&](const Node& node) {
      if (node.kind != Node::Plain || node.step >= 0) {
        return;
      }
      const Operands o(key_, node.word);
      for (uint32_t n = 0; n < o.count; ++n) {
        if (o.reg[n] >= kUniformReg &&
            o.reg[n] - kUniformReg < kFloatUniforms) {
          used.set(o.reg[n] - kUniformReg);
        }
      }
    });
    auto& derived = out->derived;
    derived = {};
    std::vector<int> row(steps_.size(), -1);
    std::vector<bool> needed(steps_.size());
    uint32_t next = kFloatUniforms;
    for (Node& node : nodes) {
      if (node.step < 0) {
        continue;
      }
      if (row[node.step] < 0) {
        while (next && used[next - 1]) {
          --next;
        }
        if (!next || derived.count == DerivedRows::kMaxRows) {
          return false;
        }
        out->derived_row[derived.count] = static_cast<uint8_t>(--next);
        row[node.step] = derived.count++;
        needed[node.step] = true;
      }
      const uint32_t posed = out->derived_row[row[node.step]];
      node.word |= posed << (node.word >> 26 == kDphi ? 7 : 12);
    }
    if (!derived.count) {
      return false;
    }
    for (size_t n = steps_.size(); n-- > 0;) {
      if (!needed[n]) {
        continue;
      }
      for (const auto& t : steps_[n].terms) {
        for (const uint16_t operand : {t.x, t.k}) {
          if (operand >= DerivedRows::kStep) {
            needed[operand - DerivedRows::kStep] = true;
          }
        }
      }
    }
    std::vector<uint16_t> renamed(steps_.size());
    std::bitset<kFloatUniforms> sources;
    for (size_t n = 0; n < steps_.size(); ++n) {
      if (!needed[n]) {
        continue;
      }
      renamed[n] =
          static_cast<uint16_t>(DerivedRows::kStep + derived.steps.size());
      derived.steps.push_back({static_cast<uint8_t>(steps_[n].terms.size()),
                               static_cast<int8_t>(row[n])});
      for (auto t : steps_[n].terms) {
        for (uint16_t* operand : {&t.x, &t.k}) {
          if (*operand >= DerivedRows::kStep) {
            *operand = renamed[*operand - DerivedRows::kStep];
          } else if (*operand < DerivedRows::kInput) {
            sources.set(*operand / 4);
          }
        }
        derived.terms.push_back(t);
      }
      auto& step = derived.steps.back();
      DerivedRows::FindLead(&derived.terms.back() + 1 - step.terms, &step);
    }
    for (uint32_t i = 0; i < kFloatUniforms; ++i) {
      if (sources[i]) {
        derived.sources.push_back(static_cast<uint8_t>(i));
      }
    }
    return true;
  }

  struct Pending {
    std::vector<DerivedRows::Term> terms;
    uint8_t input;
  };

  const VertexShaderKey& key_;
  uint32_t inputs_;
  uint32_t pattern_[4] = {};
  Symbol temp_[16][4];
  std::vector<Pending> steps_;
};

uint32_t Flow(uint32_t op, uint32_t word, uint32_t dest, uint32_t num) {
  return op << 26 | (word & 0xFu << 22) | dest << 10 | num;
}

// Lays the tree out as code again. False if a range exceeds its field.
bool Emit(const std::vector<Node>& nodes, std::vector<uint32_t>& code) {
  for (const Node& node : nodes) {
    const size_t at = code.size();
    switch (node.kind) {
      case Node::Plain:
      case Node::Break:
        code.push_back(node.word);
        break;
      case Node::End:
        code.push_back(kEnd << 26);
        break;
      case Node::Loop:
        code.push_back(0);
        if (!Emit(node.then, code)) {
          return false;
        }
        if (code.size() == at + 1) {
          code.push_back(kNop << 26);
        }
        code[at] = Flow(kLoop, node.word, code.size() - 1, 0);
        break;
      case Node::If: {
        code.push_back(0);
        if (!Emit(node.then, code)) {
          return false;
        }
        const size_t dest = code.size();
        if (!Emit(node.other, code)) {
          return false;
        }
        const size_t num = code.size() - dest;
        if (num > 255) {
          return false;
        }
        code[at] = Flow(kIfc, node.word, dest, num);
        break;
      }
    }
  }
  return code.size() < kShaderCodeWords;
}

}  // namespace

bool SpecializeVertex(const VertexShaderKey& key, const DrawConstants& draw,
                      std::uint32_t varyings, SpecializedVertex* out) {
  Evaluator evaluator(key, draw);
  std::vector<Node> nodes;
  if (!evaluator.Run(&nodes)) {
    return false;
  }
  Pruner(key, varyings).Run(nodes);
  *out = {};
  out->fixed_mask = draw.fixed_mask;
  out->implied_w = draw.implied_w;
  const auto emit = [&](std::vector<uint32_t>& code) {
    if (!Emit(nodes, code)) {
      return false;
    }
    if (code.empty() || code.back() != kEnd << 26) {
      code.push_back(kEnd << 26);
    }
    return true;
  };
  if (!emit(out->plain)) {
    return false;
  }
  if (Folder(key, draw).Run(nodes, varyings, out)) {
    if (!emit(out->code)) {
      return false;
    }
  } else {
    out->code = out->plain;
    out->swizzle.assign(key.swizzle, key.swizzle + kSwizzleWords);
  }
  for (uint32_t lane = 0; lane < evaluator.used().size(); ++lane) {
    if (evaluator.used()[lane]) {
      out->dependencies.push_back({lane, draw.Lane(lane)});
    }
  }
  return true;
}

}  // namespace sm3dl::gpu
