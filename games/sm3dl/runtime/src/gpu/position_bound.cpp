#include "gpu/position_bound.h"

#include <cmath>
#include <cstring>

namespace sm3dl::gpu {
namespace {

using std::uint32_t;
using std::uint8_t;

// Register file slots: inputs, temporaries, outputs, then float uniforms.
constexpr uint8_t kTemp = 16, kOutput = 32, kUniform = 48, kSlots = kUniform + 96;
constexpr uint8_t kOne = 0xFF;  // the constant 1 in a flattened term

enum : uint32_t {
  kAdd = 0x00, kDp3 = 0x01, kDp4 = 0x02, kDph = 0x03, kDst = 0x04, kEx2 = 0x05,
  kLg2 = 0x06, kMul = 0x08, kSge = 0x09, kSlt = 0x0A, kFlr = 0x0B, kMax = 0x0C,
  kMin = 0x0D, kRcp = 0x0E, kRsq = 0x0F, kMova = 0x12, kMov = 0x13, kDphi = 0x18,
  kDsti = 0x19, kSgei = 0x1A, kSlti = 0x1B, kBreak = 0x20, kNop = 0x21, kEnd = 0x22,
  kBreakc = 0x23, kCall = 0x24, kCallc = 0x25, kCallu = 0x26, kIfu = 0x27,
  kIfc = 0x28, kLoop = 0x29, kJmpc = 0x2C, kJmpu = 0x2D, kCmp = 0x2E, kMadi = 0x30,
  kMad = 0x38, kMadOp = 0x40,  // MAD/MADI after decoding
};

uint32_t Bits(uint32_t v, uint32_t pos, uint32_t len) {
  return (v >> pos) & ((1u << len) - 1);
}

struct Traced {
  PositionSlice::Op op;
  bool dynamic;  // may not run, or may run more than once
  bool bad;      // relative addressing or an unsupported operation
};

class Walker {
 public:
  explicit Walker(const VertexShaderKey& key) : key_(key) {}

  bool Run() {
    Walk(key_.entry, kShaderCodeWords, false, 0);
    return ok_;
  }
  std::vector<Traced> trace;

 private:
  uint8_t Slot(uint32_t reg, uint32_t address, bool* bad) const {
    if (reg < 0x10) return static_cast<uint8_t>(reg);
    if (reg < 0x20) return static_cast<uint8_t>(kTemp + reg - 0x10);
    if (address) *bad = true;
    return static_cast<uint8_t>(kUniform + reg - 0x20);
  }

  void Source(PositionSlice::Op& op, int n, uint32_t reg, uint32_t address,
              uint32_t pattern, bool* bad) {
    static const uint32_t kNegate[] = {4, 13, 22};
    static const uint32_t kSelector[] = {5, 14, 23};
    op.src[n] = Slot(reg, address, bad);
    op.negate[n] = (pattern >> kNegate[n]) & 1;
    const uint32_t selector = Bits(pattern, kSelector[n], 8);
    for (int i = 0; i < 4; ++i) op.lane[n][i] = (selector >> (6 - 2 * i)) & 3;
  }

  void Dest(PositionSlice::Op& op, uint32_t dest, uint32_t pattern, bool* bad) {
    if (dest < 0x10) {
      op.dest = static_cast<uint8_t>(kOutput + dest);
    } else if (dest < 0x20) {
      op.dest = static_cast<uint8_t>(kTemp + dest - 0x10);
    } else {
      *bad = true;
    }
    op.mask = pattern & 15;
  }

  void Arithmetic(uint32_t word, uint32_t op, bool dynamic) {
    if (op == kMova) return;  // only feeds relative reads, which are rejected
    const uint32_t pattern = key_.swizzle[Bits(word, 0, 7)];
    const bool inverted = op >= kDphi && op <= kSlti;
    const uint32_t address = Bits(word, 19, 2);
    Traced t{{}, dynamic, false};
    t.op.op = static_cast<uint8_t>(op);
    t.op.sources = 2;
    if (inverted) {
      Source(t.op, 0, Bits(word, 14, 5), 0, pattern, &t.bad);
      Source(t.op, 1, Bits(word, 7, 7), address, pattern, &t.bad);
    } else {
      Source(t.op, 0, Bits(word, 12, 7), address, pattern, &t.bad);
      Source(t.op, 1, Bits(word, 7, 5), 0, pattern, &t.bad);
    }
    Dest(t.op, Bits(word, 21, 5), pattern, &t.bad);
    trace.push_back(t);
  }

  void MultiplyAdd(uint32_t word, bool inverted, bool dynamic) {
    const uint32_t pattern = key_.swizzle[Bits(word, 0, 5)];
    const uint32_t address = Bits(word, 22, 2);
    Traced t{{}, dynamic, false};
    t.op.op = kMadOp;
    t.op.sources = 3;
    Source(t.op, 0, Bits(word, 17, 5), 0, pattern, &t.bad);
    if (inverted) {
      Source(t.op, 1, Bits(word, 12, 5), 0, pattern, &t.bad);
      Source(t.op, 2, Bits(word, 5, 7), address, pattern, &t.bad);
    } else {
      Source(t.op, 1, Bits(word, 10, 7), address, pattern, &t.bad);
      Source(t.op, 2, Bits(word, 5, 5), 0, pattern, &t.bad);
    }
    Dest(t.op, Bits(word, 24, 5), pattern, &t.bad);
    trace.push_back(t);
  }

  bool BoolUniform(uint32_t word) const { return key_.bools & (1u << Bits(word, 22, 4)); }

  // Returns false after a top-level END.
  bool Walk(uint32_t pc, uint32_t end, bool dynamic, int depth) {
    if (depth > 24 || trace.size() > 4096) {
      ok_ = false;
      return false;
    }
    while (pc < end && pc < kShaderCodeWords && ok_) {
      const uint32_t word = key_.code[pc];
      const uint32_t op = word >> 26;
      const uint32_t dest = Bits(word, 10, 12);
      const uint32_t num = Bits(word, 0, 8);
      const bool live = dynamic || ended_;
      if (op >= kMad) {
        MultiplyAdd(word, false, live);
      } else if (op >= kMadi) {
        MultiplyAdd(word, true, live);
      } else if (op < kBreak) {
        Arithmetic(word, op, live);
      } else {
        switch (op) {
          case kNop:
          case kCmp:
          case kCmp + 1:
            break;
          case kEnd:
            if (!live) return false;
            ended_ = true;  // later code runs only on some vertices
            break;
          case kBreak:
          case kBreakc:
            break;  // only inside loops, which are dynamic
          case kCall:
            if (!Walk(dest, dest + num, dynamic, depth + 1)) return false;
            break;
          case kCallu:
            if (BoolUniform(word) && !Walk(dest, dest + num, dynamic, depth + 1)) return false;
            break;
          case kCallc:
            Walk(dest, dest + num, true, depth + 1);
            break;
          case kIfu:
            if (!(BoolUniform(word) ? Walk(pc + 1, dest, dynamic, depth + 1)
                                    : Walk(dest, dest + num, dynamic, depth + 1)))
              return false;
            pc = dest + num;
            continue;
          case kIfc:
            Walk(pc + 1, dest, true, depth + 1);
            if (num) Walk(dest, dest + num, true, depth + 1);
            pc = dest + num;
            continue;
          case kLoop:
            Walk(pc + 1, dest + 1, true, depth + 1);
            pc = dest + 1;
            continue;
          case kJmpu:
            if (dest <= pc || dest > end) {
              ok_ = false;
              return false;
            }
            if (BoolUniform(word) == !(num & 1)) {
              pc = dest;
              continue;
            }
            break;
          case kJmpc:
            if (dest <= pc || dest > end) {
              ok_ = false;
              return false;
            }
            Walk(pc + 1, dest, true, depth + 1);
            pc = dest;
            continue;
          default:
            ok_ = false;
            return false;
        }
      }
      ++pc;
    }
    return true;
  }

  const VertexShaderKey& key_;
  bool ok_ = true;
  bool ended_ = false;
};

bool Componentwise(uint8_t op) {
  switch (op) {
    case kAdd: case kMul: case kSge: case kSlt: case kFlr: case kMax: case kMin:
    case kMov: case kSgei: case kSlti: case kMadOp:
      return true;
    default:
      return false;
  }
}

// Source lanes that destination lane l reads, as a 4-bit mask per source.
void ReadLanes(const PositionSlice::Op& op, int l, uint8_t lanes[3]) {
  lanes[0] = lanes[1] = lanes[2] = 0;
  auto sel = [&](int s, int i) { return uint8_t(1u << op.lane[s][i]); };
  if (Componentwise(op.op)) {
    for (int s = 0; s < op.sources; ++s) lanes[s] = sel(s, l);
    return;
  }
  switch (op.op) {
    case kDp3:
      for (int i = 0; i < 3; ++i) lanes[0] |= sel(0, i), lanes[1] |= sel(1, i);
      return;
    case kDp4:
      for (int i = 0; i < 4; ++i) lanes[0] |= sel(0, i), lanes[1] |= sel(1, i);
      return;
    case kDph:
    case kDphi:
      for (int i = 0; i < 3; ++i) lanes[0] |= sel(0, i);
      for (int i = 0; i < 4; ++i) lanes[1] |= sel(1, i);
      return;
    case kDst:
    case kDsti:
      if (l == 1) lanes[0] = sel(0, 1), lanes[1] = sel(1, 1);
      if (l == 2) lanes[0] = sel(0, 2);
      if (l == 3) lanes[1] = sel(1, 3);
      return;
    default:  // EX2, LG2, RCP, RSQ
      lanes[0] = sel(0, 0);
      return;
  }
}

// Keeps the slice affine in the input: no product of two input-dependent
// values and no nonlinear function of one.
bool AffineStep(const PositionSlice::Op& op, const uint8_t taint[kSlots], uint8_t* result) {
  *result = 0;
  for (int l = 0; l < 4; ++l) {
    if (!(op.mask & (8u >> l))) continue;
    uint8_t lanes[3];
    ReadLanes(op, l, lanes);
    bool t[3];
    for (int s = 0; s < 3; ++s) t[s] = taint[op.src[s]] & lanes[s];
    bool out;
    switch (op.op) {
      case kAdd: case kMov:
        out = t[0] || t[1];
        break;
      case kMul: case kDp3: case kDp4: case kDph: case kDphi:
        if (t[0] && t[1]) return false;
        out = t[0] || t[1];
        break;
      case kMadOp:
        if (t[0] && t[1]) return false;
        out = t[0] || t[1] || t[2];
        break;
      default:
        if (t[0] || t[1] || t[2]) return false;
        out = false;
    }
    if (out) *result |= 1u << l;
  }
  return true;
}

bool Tainted(const uint8_t taint[kSlots], uint8_t slot, uint8_t lane) {
  return slot != kOne && (taint[slot] >> lane & 1);
}

// Appends the steps of one op. Products put the input-dependent factor, if
// any, in x; AffineStep has ensured the other factor is constant.
void Flatten(const PositionSlice::Op& op, uint8_t index, const uint8_t taint[kSlots],
             PositionSlice* slice) {
  auto sign = [&](int s) { return op.negate[s] ? -1.f : 1.f; };
  auto product = [&](int a, int ia, int b, int ib) {
    PositionSlice::Term t;
    const uint8_t la = op.lane[a][ia], lb = op.lane[b][ib];
    if (Tainted(taint, op.src[b], lb)) {
      t = {op.src[b], lb, op.src[a], la, sign(a) * sign(b)};
    } else {
      t = {op.src[a], la, op.src[b], lb, sign(a) * sign(b)};
    }
    slice->terms.push_back(t);
  };
  auto single = [&](int a, int ia) {
    slice->terms.push_back({op.src[a], op.lane[a][ia], kOne, 0, sign(a)});
  };
  size_t last = slice->steps.size();
  for (int l = 0; l < 4; ++l) {
    if (!(op.mask & (8u >> l))) continue;
    PositionSlice::Step step;
    step.dest = op.dest;
    step.lane = static_cast<uint8_t>(l);
    step.op = index;
    step.first = static_cast<uint16_t>(slice->terms.size());
    switch (op.op) {
      case kAdd: single(0, l), single(1, l); break;
      case kMov: single(0, l); break;
      case kMul: product(0, l, 1, l); break;
      case kMadOp: product(0, l, 1, l), single(2, l); break;
      case kDp3: for (int i = 0; i < 3; ++i) product(0, i, 1, i); break;
      case kDp4: for (int i = 0; i < 4; ++i) product(0, i, 1, i); break;
      case kDph: case kDphi:
        for (int i = 0; i < 3; ++i) product(0, i, 1, i);
        single(1, 3);
        break;
      default: step.nonlinear = true;
    }
    step.terms = static_cast<uint8_t>(slice->terms.size() - step.first);
    last = slice->steps.size();
    slice->steps.push_back(step);
  }
  slice->steps[last].last = true;
}

float PicaMul(float a, float b) { return a == 0 || b == 0 ? 0 : a * b; }

// The constant result of a nonlinear op for one lane. Its sources are
// constant, so each register lane's value is its first coefficient.
float Nonlinear(const PositionSlice::Op& op, int l, const float (*r)[4][4],
                const float (*uniforms)[4]) {
  auto get = [&](int s, int i) {
    const uint8_t src = op.src[s], lane = op.lane[s][i];
    const float x = src >= kUniform ? uniforms[src - kUniform][lane] : r[src][lane][0];
    return op.negate[s] ? -x : x;
  };
  switch (op.op) {
    case kMax: return get(0, l) > get(1, l) ? get(0, l) : get(1, l);
    case kMin: return get(0, l) < get(1, l) ? get(0, l) : get(1, l);
    case kFlr: return std::floor(get(0, l));
    case kSge: case kSgei: return get(0, l) >= get(1, l) ? 1.f : 0.f;
    case kSlt: case kSlti: return get(0, l) < get(1, l) ? 1.f : 0.f;
    case kDst: case kDsti:
      return l == 0 ? 1.f : l == 1 ? PicaMul(get(0, 1), get(1, 1)) : l == 2 ? get(0, 2) : get(1, 3);
    case kRcp: return 1.f / get(0, 0);
    case kRsq: return 1.f / std::sqrt(get(0, 0));
    case kEx2: return std::exp2(get(0, 0));
    case kLg2: return std::log2(get(0, 0));
    default: return 0.f;
  }
}

}  // namespace

PositionSlice ExtractPositionSlice(const VertexShaderKey& key) {
  PositionSlice slice;
  // Clip-space position lanes, from the outmap of each written output.
  bool found[4]{};
  for (uint32_t reg = 0, k = 0; reg < 16 && k < 7; ++reg) {
    if (!(key.output_mask & (1u << reg))) continue;
    for (int c = 0; c < 4; ++c) {
      const uint32_t semantic = (key.outmap[k] >> (8 * c)) & 0x1F;
      if (semantic < 4 && !found[semantic]) {
        found[semantic] = true;
        slice.out[semantic] = static_cast<uint8_t>(kOutput + reg);
        slice.out_lane[semantic] = static_cast<uint8_t>(c);
      }
    }
    ++k;
  }
  if (!found[0] || !found[1] || !found[2] || !found[3]) return slice;

  Walker walker(key);
  if (!walker.Run()) return slice;
  const auto& trace = walker.trace;
  uint8_t needed[kSlots]{};
  for (int s = 0; s < 4; ++s) needed[slice.out[s]] |= 1u << slice.out_lane[s];
  std::vector<bool> keep(trace.size());
  for (size_t n = trace.size(); n-- > 0;) {
    const auto& t = trace[n];
    uint8_t written = 0;
    for (int l = 0; l < 4; ++l) {
      if ((t.op.mask & (8u >> l)) && (needed[t.op.dest] & (1u << l))) written |= 1u << l;
    }
    if (!written) continue;
    if (t.dynamic || t.bad) return slice;
    keep[n] = true;
    needed[t.op.dest] &= ~written;
    for (int l = 0; l < 4; ++l) {
      if (!(written & (1u << l))) continue;
      uint8_t lanes[3];
      ReadLanes(t.op, l, lanes);
      for (int s = 0; s < t.op.sources; ++s) needed[t.op.src[s]] |= lanes[s];
    }
  }
  // Unwritten temporaries and outputs read as zero; one input may remain.
  int inputs = 0;
  for (uint8_t i = 0; i < kTemp; ++i) {
    if (needed[i]) {
      if (!(key.input_mask & (1u << i))) return slice;
      slice.input = i;
      ++inputs;
    }
  }
  if (inputs != 1) return slice;
  uint8_t taint[kSlots]{};
  taint[slice.input] = 15;
  for (size_t n = 0; n < trace.size(); ++n) {
    if (!keep[n]) continue;
    const auto& op = trace[n].op;
    uint8_t result;
    if (!AffineStep(op, taint, &result)) return slice;
    if (slice.code.size() > 0xFF) return slice;
    Flatten(op, static_cast<uint8_t>(slice.code.size()), taint, &slice);
    uint8_t written = 0;
    for (int l = 0; l < 4; ++l) {
      if (op.mask & (8u >> l)) written |= 1u << l;
    }
    taint[op.dest] = static_cast<uint8_t>((taint[op.dest] & ~written) | result);
    slice.code.push_back(op);
  }
  bool touched[kUniform]{};
  for (int s = 0; s < 4; ++s) touched[slice.out[s]] = true;
  for (const auto& op : slice.code) {
    touched[op.dest] = true;
    for (int s = 0; s < op.sources; ++s) {
      if (op.src[s] >= kTemp && op.src[s] < kUniform) touched[op.src[s]] = true;
    }
  }
  for (uint8_t i = kTemp; i < kUniform; ++i) {
    if (touched[i]) slice.scratch.push_back(i);
  }
  slice.valid = true;
  return slice;
}

bool ClipOfBox(const PositionSlice& slice, const float (*uniforms)[4],
               const float lo[3], const float hi[3], float out[4][4]) {
  // Each register lane is affine in the box: c + x*u + y*v + z*w for corner
  // coordinates u, v, w in {0, 1}, stored as {c, x, y, z}.
  using Affine = float[4];
  Affine r[kUniform][4];
  // -fno-builtin turns small memset and memcpy into calls: assign instead.
  for (uint8_t s : slice.scratch) {
    for (auto& lane : r[s]) lane[0] = lane[1] = lane[2] = lane[3] = 0;
  }
  Affine* in = r[slice.input];
  for (int i = 0; i < 4; ++i) in[i][0] = in[i][1] = in[i][2] = in[i][3] = 0;
  for (int i = 0; i < 3; ++i) {
    in[i][0] = lo[i];
    in[i][1 + i] = hi[i] - lo[i];
  }
  in[3][0] = 1;
  const PositionSlice::Term* terms = slice.terms.data();
  Affine pending[4];
  uint8_t lanes[4];
  int count = 0;
  for (const auto& step : slice.steps) {
    float* v = pending[count];
    lanes[count++] = step.lane;
    // Locals, not v: stores through v may alias r and would be kept per term.
    float a0 = 0, a1 = 0, a2 = 0, a3 = 0;
    if (step.nonlinear) {
      a0 = Nonlinear(slice.code[step.op], step.lane, r, uniforms);
    } else {
      for (const auto* t = terms + step.first, *end = t + step.terms; t != end; ++t) {
        float k = t->sign;
        if (t->k == kOne) {
        } else if (t->k >= kUniform) {
          k *= uniforms[t->k - kUniform][t->k_lane];
        } else {
          k *= r[t->k][t->k_lane][0];
        }
        if (t->x >= kUniform) {
          a0 += t->x == kOne ? k : uniforms[t->x - kUniform][t->x_lane] * k;
        } else {
          const float* x = r[t->x][t->x_lane];
          a0 += x[0] * k, a1 += x[1] * k, a2 += x[2] * k, a3 += x[3] * k;
        }
      }
    }
    v[0] = a0, v[1] = a1, v[2] = a2, v[3] = a3;
    if (step.last) {
      for (int j = 0; j < count; ++j) {
        float* d = r[step.dest][lanes[j]];
        d[0] = pending[j][0], d[1] = pending[j][1], d[2] = pending[j][2], d[3] = pending[j][3];
      }
      count = 0;
    }
  }
  float sum = 0;
  for (int s = 0; s < 4; ++s) {
    const float* lane = r[slice.out[s]][slice.out_lane[s]];
    for (int i = 0; i < 4; ++i) sum += out[s][i] = lane[i];
  }
  // NaN or infinity anywhere makes the sum non-finite; so may overflow.
  return sum - sum == 0;
}

bool FindClipRows(const VertexShaderKey& key, const PositionSlice& slice,
                  std::uint8_t rows[4]) {
  const PositionSlice own = ExtractPositionSlice(key);
  if (!own.valid || own.input != slice.input) return false;
  // Run it on two sets of distinct constants: only a plain dot product hands
  // back a whole row both times.
  static constexpr float kOrigin[3] = {0, 0, 0}, kUnit[3] = {1, 1, 1};
  float probe[96][4], clip[4][4];
  for (int round = 0; round < 2; ++round) {
    for (int i = 0; i < 96 * 4; ++i) {
      probe[i / 4][i % 4] = static_cast<float>((i * 7919 + 13) % 7001 + 1 + 9000 * round);
    }
    if (!ClipOfBox(own, probe, kOrigin, kUnit, clip)) return false;
    for (int s = 0; s < 4; ++s) {
      int row = 0;
      while (row < 96 && !(probe[row][3] == clip[s][0] && probe[row][0] == clip[s][1] &&
                           probe[row][1] == clip[s][2] && probe[row][2] == clip[s][3])) {
        ++row;
      }
      if (row == 96 || (round && rows[s] != row)) return false;
      rows[s] = static_cast<std::uint8_t>(row);
    }
  }
  return true;
}

bool ClipOfRows(const float* const rows[4], const float lo[3],
                const float hi[3], float out[4][4]) {
  const float x = lo[0], y = lo[1], z = lo[2];
  const float dx = hi[0] - x, dy = hi[1] - y, dz = hi[2] - z;
  float sum = 0;
  for (int s = 0; s < 4; ++s) {
    const float a = rows[s][0], b = rows[s][1], c = rows[s][2];
    const float d = rows[s][3] + a * x + b * y + c * z;
    const float ax = a * dx, by = b * dy, cz = c * dz;
    float* o = out[s];
    o[0] = d, o[1] = ax, o[2] = by, o[3] = cz;
    sum += d + ax + by + cz;
  }
  return sum - sum == 0;
}

Coverage ClassifyBox(const PositionSlice& slice, const float (*uniforms)[4],
                     const float lo[3], const float hi[3], std::uint32_t small_px,
                     FogPlane* fog) {
  if (fog) fog->clear = false;
  float clip[4][4];
  if (!ClipOfBox(slice, uniforms, lo, hi, clip)) return Coverage::Visible;
  return ClassifyClip(clip, small_px, fog);
}

Coverage ClassifyClip(const float clip[4][4], std::uint32_t small_px, FogPlane* fog) {
  if (fog) fog->clear = false;
  // Extremes of an affine plane distance over the box, without per-corner
  // compares: min(0, d) = (d - |d|) / 2 and max(0, d) = (d + |d|) / 2.
  auto lowest = [](float c, float a, float b, float d) {
    return c + 0.5f * (a + b + d - std::fabs(a) - std::fabs(b) - std::fabs(d));
  };
  const float *cx = clip[0], *cy = clip[1], *cw = clip[3];
  if (lowest(cx[0] - cw[0], cx[1] - cw[1], cx[2] - cw[2], cx[3] - cw[3]) > 0 ||    // right
      lowest(-cx[0] - cw[0], -cx[1] - cw[1], -cx[2] - cw[2], -cx[3] - cw[3]) > 0 ||  // left
      lowest(cy[0] - cw[0], cy[1] - cw[1], cy[2] - cw[2], cy[3] - cw[3]) > 0 ||    // above
      lowest(-cy[0] - cw[0], -cy[1] - cw[1], -cy[2] - cw[2], -cy[3] - cw[3]) > 0 ||  // below
      lowest(-cw[0], -cw[1], -cw[2], -cw[3]) >= 0) {                          // behind
    return Coverage::Outside;
  }
  if (fog) {
    const auto distance = [&](unsigned i) {
      return fog->z * clip[2][i] + fog->w * cw[i];
    };
    fog->clear =
        lowest(-distance(0), -distance(1), -distance(2), -distance(3)) > 0.001f;
  }
  if (!small_px) {
    return Coverage::Visible;
  }
  uint32_t behind = 0;
  float minx = 1, maxx = -1, miny = 1, maxy = -1;
  for (int corner = 0; corner < 8; ++corner) {
    float v[4];
    for (int s = 0; s < 4; ++s) {
      v[s] = clip[s][0];
      if (corner & 1) {
        v[s] += clip[s][1];
      }
      if (corner & 2) v[s] += clip[s][2];
      if (corner & 4) v[s] += clip[s][3];
    }
    behind += v[3] <= 0;
    if (v[3] > 1e-6f) {
      const float x = v[0] / v[3], y = v[1] / v[3];
      if (x < minx) minx = x;
      if (x > maxx) maxx = x;
      if (y < miny) miny = y;
      if (y > maxy) maxy = y;
    }
  }
  if (behind) return Coverage::Visible;
  const float w = (maxx < 1.f ? maxx : 1.f) - (minx > -1.f ? minx : -1.f);
  const float h = (maxy < 1.f ? maxy : 1.f) - (miny > -1.f ? miny : -1.f);
  const float area = w > 0 && h > 0 ? w * h * (400.f * 240.f / 4.f) : 0.f;
  return area < static_cast<float>(small_px) ? Coverage::Small : Coverage::Visible;
}

}  // namespace sm3dl::gpu
