#include "gpu/geometry.h"

#include <cstring>

#include <cmath>

#include "runtime.h"

namespace sm3dl::gpu {
namespace {
using std::uint32_t;

uint32_t Bits(uint32_t w, int pos, int width) {
  return (w >> pos) & ((1u << width) - 1);
}

struct Stream {
  std::vector<Emitted>& result;
  Emitted memory[3]{};
  unsigned valid = 0;

  void Emit(uint32_t word, const Vec4* output, uint32_t mask) {
    const uint32_t slot = Bits(word, 24, 2);
    if (slot >= 3) {
      Fatal("invalid geometry vertex id", word);
    }
    int n = 0;
    for (int i = 0; i < 16; ++i) {
      if (!(mask & (1u << i))) {
        continue;
      }
      if (n >= 7) {
        Fatal("too many geometry outputs", mask);
      }
      memory[slot].output[n++] = output[i];
    }
    valid |= 1u << slot;
    if (word & (1u << 23)) {
      if (valid != 7) {
        Fatal("incomplete geometry triangle", word);
      }
      const bool flip = (word >> 22) & 1;
      result.push_back(memory[flip ? 1 : 0]);
      result.push_back(memory[flip ? 0 : 1]);
      result.push_back(memory[2]);
    }
  }
};

struct Machine {
  const PicaState& state;
  Stream* stream;
  Vec4 input[16]{}, r[16]{}, out[16]{};
  int address[4]{};
  bool cc[2]{};
  uint32_t emit = 0;
  bool armed = false;
  uint32_t budget = 65536;

  Vec4 Read(uint32_t reg, uint32_t rel, uint32_t desc, int src) {
    Vec4 raw;
    if (reg < 16) {
      raw = input[reg];
    } else if (reg < 32) {
      raw = r[reg - 16];
    } else {
      const uint32_t i = (reg - 32 + address[rel]) & 127;
      if (i >= 96) {
        raw = {{1, 1, 1, 1}};
      } else {
        std::memcpy(raw.v, stream ? state.gs_uniforms[i] : state.uniforms[i],
                    16);
      }
    }
    Vec4 value;
    const uint32_t spec = desc >> (4 + 9 * src);
    for (int i = 0; i < 4; ++i) {
      float x = raw.v[Bits(spec, 7 - 2 * i, 2)];
      value.v[i] = (spec & 1) ? -x : x;
    }
    return value;
  }

  void Math(uint32_t w, uint32_t op) {
    const bool mad = op >= 0x30, inv = op >= 0x18 && op <= 0x1b;
    const uint32_t d =
        (stream ? state.gs_swizzle : state.swizzle)[w & (mad ? 31 : 127)];
    const uint32_t rel = Bits(w, mad ? 22 : 19, 2);
    const uint32_t dest = Bits(w, mad ? 24 : 21, 5);
    Vec4 a, b, c{};
    if (mad) {
      a = Read(Bits(w, 17, 5), 0, d, 0);
      const bool inverse = op < 0x38;
      b = Read(inverse ? Bits(w, 12, 5) : Bits(w, 10, 7), inverse ? 0 : rel, d,
               1);
      c = Read(Bits(w, 5, inverse ? 7 : 5), inverse ? rel : 0, d, 2);
    } else {
      a = Read(inv ? Bits(w, 14, 5) : Bits(w, 12, 7), inv ? 0 : rel, d, 0);
      b = Read(Bits(w, 7, inv ? 7 : 5), inv ? rel : 0, d, 1);
    }
    if (op == 0x2e || op == 0x2f) {
      for (int i = 0; i < 2; ++i) {
        const float x = a.v[i], y = b.v[i];
        switch (Bits(w, i ? 21 : 24, 3)) {
          case 0:
            cc[i] = x == y;
            break;
          case 1:
            cc[i] = x != y;
            break;
          case 2:
            cc[i] = x < y;
            break;
          case 3:
            cc[i] = x <= y;
            break;
          case 4:
            cc[i] = x > y;
            break;
          case 5:
            cc[i] = x >= y;
            break;
          default:
            Fatal("geometry compare", w);
        }
      }
      return;
    }
    float dot = 0;
    if (op == 1 || op == 2 || op == 3 || op == 0x18) {
      for (int i = 0; i < 3; ++i) {
        dot += a.v[i] * b.v[i];
      }
      if (op != 1) {
        dot += (op == 2 ? a.v[3] : 1) * b.v[3];
      }
    }
    for (int i = 0; i < 4; ++i) {
      if (!(d & (8u >> i))) {
        continue;
      }
      const float x = a.v[i], y = b.v[i];
      auto& z = (dest < 16 ? out[dest] : r[dest - 16]).v[i];
      if (mad) {
        z = x * y + c.v[i];
        continue;
      }
      switch (op) {
        case 0:
          z = x + y;
          break;
        case 1:
        case 2:
        case 3:
        case 0x18:
          z = dot;
          break;
        case 4:
        case 0x19:
          z = i == 0 ? 1 : i == 1 ? x * y : i == 2 ? x : y;
          break;
        case 5:
          z = std::exp2(a.v[0]);
          break;
        case 6:
          z = std::log2(a.v[0]);
          break;
        case 8:
          z = (x == 0 || y == 0) ? 0 : x * y;
          break;
        case 9:
        case 0x1a:
          z = x >= y;
          break;
        case 10:
        case 0x1b:
          z = x < y;
          break;
        case 11:
          z = std::floor(x);
          break;
        case 12:
          z = x > y ? x : y;
          break;
        case 13:
          z = x < y ? x : y;
          break;
        case 14:
          z = 1 / a.v[0];
          break;
        case 15:
          z = 1 / std::sqrt(a.v[0]);
          break;
        case 0x12:
          if (i < 2) {
            address[1 + i] = static_cast<int>(x);
          }
          break;
        case 0x13:
          z = x;
          break;
        default:
          Fatal("geometry arithmetic", w);
      }
    }
  }

  enum Flow { Next, End, Break };

  Flow Run(uint32_t pc, uint32_t limit, unsigned level = 0) {
    if (level >= 16 || limit > 4096 || pc > limit) {
      Fatal("geometry control range", pc);
    }
    const uint32_t* u = state.regs + (stream ? 0x280 : 0x2b0);
    while (pc < limit) {
      if (!budget--) {
        Fatal("geometry instruction limit", pc);
      }
      const auto w = (stream ? state.gs_code : state.code)[pc++];
      const auto op = w >> 26;
      if (op < 0x20 || op >= 0x2e) {
        Math(w, op);
        continue;
      }
      const bool x = cc[0] == bool((w >> 25) & 1),
                 y = cc[1] == bool((w >> 24) & 1);
      const int test = Bits(w, 22, 2);
      const bool cond = test == 0   ? x || y
                        : test == 1 ? x && y
                        : test == 2 ? x
                                    : y;
      const bool uniform = u[0] & (1u << Bits(w, 22, 4));
      const uint32_t dst = Bits(w, 10, 12), num = w & 255;
      switch (op) {
        case 0x20:
          return Break;
        case 0x21:
          break;
        case 0x22:
          return End;
        case 0x23:
          if (cond) {
            return Break;
          }
          break;
        case 0x24:
        case 0x25:
        case 0x26:
          if (op == 0x24 || (op == 0x25 ? cond : uniform)) {
            const auto result = Run(dst, dst + num, level + 1);
            if (result != Next) {
              return result;
            }
          }
          break;
        case 0x27:
        case 0x28: {
          bool take = op == 0x27 ? uniform : cond;
          auto result = Run(take ? pc : dst, take ? dst : dst + num, level + 1);
          if (result != Next) {
            return result;
          }
          pc = dst + num;
          break;
        }
        case 0x29: {
          const uint32_t value = u[1 + test];
          const int saved = address[3];
          address[3] = (value >> 8) & 255;
          for (unsigned i = 0; i <= (value & 255); ++i) {
            auto result = Run(pc, dst + 1, level + 1);
            if (result == End) {
              return End;
            }
            if (result == Break) {
              break;
            }
            address[3] += static_cast<std::int8_t>(value >> 16);
          }
          address[3] = saved;
          pc = dst + 1;
          break;
        }
        case 0x2a:
          if (!stream || !armed) {
            Fatal("geometry EMIT without SETEMIT", pc - 1);
          }
          stream->Emit(emit, out, state.regs[kRegGsMask] & 65535);
          armed = false;
          break;
        case 0x2b:
          emit = w;
          armed = true;
          break;
        case 0x2c:
        case 0x2d:
          if (op == 0x2c ? cond : (uniform != bool(num & 1))) {
            pc = dst;
          }
          break;
        default:
          Fatal("geometry instruction", w);
      }
    }
    return Next;
  }
};
uint32_t RunVertex(Machine& vs, const Attribute* attrs, const std::uint8_t* indices,
               bool shorts, uint32_t first, uint32_t i) {
  const auto* r = vs.state.regs;
  uint32_t index = first + i;
  if (indices) {
    index = shorts ? indices[2 * i] + 256u * indices[2 * i + 1] : indices[i];
  }
  for (int j = 0; j < 16; ++j) {
    if (attrs[j].data) {
      vs.input[j] = LoadAttribute(attrs[j], index);
    }
  }
  if (vs.Run(r[kRegVsEntryPoint] & 65535, 4096) != Machine::End) {
    Fatal("unterminated geometry VS", index);
  }
  return index;
}
}  // namespace

Vec4 LoadAttribute(const Attribute& a, uint32_t v) {
  Vec4 value{{0, 0, 0, 1}};
  const auto* ptr = a.data + v * a.stride;
  for (uint32_t i = 0; i < a.size; ++i) {
    if (a.type == 0) {
      value.v[i] = static_cast<std::int8_t>(ptr[i]);
    } else if (a.type == 1) {
      value.v[i] = ptr[i];
    } else if (a.type == 2) {
      std::int16_t n;
      std::memcpy(&n, ptr + 2 * i, 2);
      value.v[i] = n;
    } else {
      std::memcpy(value.v + i, ptr + 4 * i, 4);
    }
  }
  return value;
}

void ExpandGeometry(const PicaState& state, const Attribute* attrs,
                    const std::uint8_t* indices, bool shorts, uint32_t first,
                    uint32_t count, std::vector<Emitted>& triangles) {
  triangles.clear();
  const auto* r = state.regs;
  if (r[kRegGsMisc] != 0 || (r[kRegGeostageConfig] >> 31)) {
    Fatal("geometry variable input or subdivision", r[kRegGsMisc]);
  }
  const unsigned inputs = (r[kRegGsInput] & 15) + 1;
  const std::uint64_t map =
      (std::uint64_t(r[kRegGsMapHigh]) << 32) | r[kRegGsMapLow];
  unsigned filled = 0;
  Stream stream{triangles};
  Machine gs{state, &stream};
  for (uint32_t i = 0; i < count; ++i) {
    Machine vs{state, nullptr};
    const auto index = RunVertex(vs, attrs, indices, shorts, first, i);
    for (int j = 0; j < 16; ++j) {
      if (r[kRegVsOutputMask] & (1u << j)) {
        if (filled >= inputs) {
          Fatal("geometry input overflow", filled);
        }
        gs.input[(map >> (4 * filled++)) & 15] = vs.out[j];
      }
    }
    if (filled == inputs) {
      if (gs.Run(r[kRegGsEntry] & 65535, 4096) != Machine::End) {
        Fatal("unterminated geometry shader", index);
      }
      filled = 0;
      gs.budget = 65536;
    }
  }
  if (filled) {
    Fatal("incomplete geometry primitive", filled);
  }
}
}  // namespace sm3dl::gpu
