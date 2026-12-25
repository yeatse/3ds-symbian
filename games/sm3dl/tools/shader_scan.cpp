// Host half of scan_shaders.py: generates the vertex shaders that the programs
// of a shader binary (DVLB) can turn into. Branches of a program depend on
// uniforms the game sets per draw, so this tries other values for each constant
// that a specialization depended on until nothing new comes up. The relative
// uniform reads are what the 808 limits most, so choices that led to new ones go
// first, and the output tells whether at least those were followed to the end.
//
// Usage: shader_scan DVLB OUTPUT_PREFIX [MAX_CHOICES]
#include <array>
#include <cstdio>
#include <cstring>
#include <deque>
#include <fstream>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

#include "gpu/pica_regs.h"
#include "gpu/vertex_specializer.h"
#include "gpu/vshader_trans.h"

namespace sm3dl {
[[noreturn]] void Fatal(const char* what, std::uint32_t value) {
  throw std::runtime_error(std::string(what) + " " + std::to_string(value));
}
// Only the fog code that comes along with the translator refers to it.
float gpu::Float24(std::uint32_t) { return 0; }
}  // namespace sm3dl

namespace {
using namespace sm3dl::gpu;
using std::uint32_t;

struct Choice {
  std::map<uint32_t, float> lanes;
  uint32_t bools = 0, implied_w = 0;
  std::array<uint32_t, 4> ints{};
  auto operator<=>(const Choice&) const = default;
};

float FromFloat24(uint32_t v) {
  if (!(v & 0x7fffff)) return 0;
  const uint32_t bits = (v >> 23) << 31 | (((v >> 16) & 127) + 64) << 23 | (v & 65535) << 7;
  float f;
  std::memcpy(&f, &bits, 4);
  return f;
}
// The lines with such reads, which tell the variants of interest apart.
std::string RelativeReads(const std::string& text) {
  std::string out;
  for (size_t at = 0; at < text.size();) {
    const size_t end = text.find('\n', at);
    const std::string line = text.substr(at, end - at);
    if (line.find("a0") != std::string::npos) out += line + "\n";
    if (end == std::string::npos) break;
    at = end + 1;
  }
  return out;
}
}  // namespace

int main(int argc, char** argv) {
  std::ifstream in(argv[1], std::ios::binary);
  std::vector<char> d((std::istreambuf_iterator<char>(in)), {});
  d.resize((d.size() + 7) & ~size_t{3});
  const auto word = [&](uint32_t at) {
    uint32_t v;
    std::memcpy(&v, d.data() + at, 4);
    return v;
  };
  const std::string out = argv[2];
  const uint32_t limit = argc > 3 ? std::atoi(argv[3]) : 4000;
  const uint32_t entries = word(4), dvlp = 8 + 4 * entries;
  std::vector<uint32_t> code(kShaderCodeWords), swizzle(kSwizzleWords);
  for (uint32_t i = 0; i < word(dvlp + 12); ++i) code[i] = word(dvlp + word(dvlp + 8) + 4 * i);
  for (uint32_t i = 0; i < word(dvlp + 20); ++i) {
    swizzle[i] = word(dvlp + word(dvlp + 16) + 8 * i);
  }
  static constexpr float kValues[] = {0, 1, 2, 3, 4, 0.5f, -1};
  for (uint32_t e = 0; e < entries; ++e) {
    const uint32_t at = word(8 + 4 * e);
    if ((word(at + 4) >> 16 & 255) != 0) {
      std::printf("entry %u geometry\n", e);
      continue;
    }
    VertexShaderKey key{};
    key.code = code.data();
    key.swizzle = swizzle.data();
    key.entry = word(at + 8);
    key.input_mask = 0xffff;
    Choice first;
    float base[kFloatUniforms][4] = {};
    // The program brings these along, so the game leaves them alone.
    uint32_t fixed_bools = 0, fixed_ints = 0;
    std::set<uint32_t> fixed_rows;
    for (uint32_t i = 0; i < word(at + 28); ++i) {
      const uint32_t c = at + word(at + 24) + 20 * i, type = word(c) & 65535, id = word(c) >> 16;
      if (type == 0) {
        first.bools |= (word(c + 4) & 1) << id;
        fixed_bools |= 1u << id;
      }
      if (type == 1 && id < 4) {
        first.ints[id] = word(c + 4) & 0xffffff;
        fixed_ints |= 1u << id;
      }
      if (type == 2 && id < kFloatUniforms) {
        fixed_rows.insert(id);
        for (int l = 0; l < 4; ++l) base[id][l] = FromFloat24(word(c + 4 + 4 * l));
      }
    }
    for (auto& o : key.outmap) o = 0x1f1f1f1f;
    uint32_t n = 0;
    for (uint32_t reg = 0; reg < 16; ++reg) {
      for (uint32_t i = 0; i < word(at + 44); ++i) {
        const uint32_t o = at + word(at + 40) + 8 * i;
        if (word(o) >> 16 != reg) continue;
        static constexpr int kFirst[] = {0, 4, 8, 12, 16, 14, 22, -1, 18};
        const uint32_t type = word(o) & 65535, mask = word(o + 4) & 15;
        if (type > 8 || kFirst[type] < 0) continue;
        if (!(key.output_mask >> reg & 1)) {
          if (n == 7) break;
          key.output_mask |= 1u << reg;
          ++n;
        }
        int next = kFirst[type];
        for (int l = 0; l < 4; ++l) {
          if (mask >> l & 1) {
            key.outmap[n - 1] = (key.outmap[n - 1] & ~(255u << 8 * l)) | next++ << 8 * l;
          }
        }
      }
    }
    std::set<Choice> seen{first};
    std::deque<Choice> urgent{first}, queue;
    std::set<std::string> read_sets;
    std::set<std::string> texts;
    std::set<std::string> refused;
    uint32_t tried = 0;
    std::vector<Choice> next_choices;
    const auto offer = [&](const Choice& c) {
      if (seen.insert(c).second) next_choices.push_back(c);
    };
    while (tried < limit && !(urgent.empty() && queue.empty())) {
      auto& from = urgent.empty() ? queue : urgent;
      const Choice choice = from.front();
      from.pop_front();
      ++tried;
      next_choices.clear();
      float uniforms[kFloatUniforms][4];
      std::memcpy(uniforms, base, sizeof(base));
      for (const auto& [lane, value] : choice.lanes) uniforms[lane / 4][lane % 4] = value;
      key.bools = choice.bools;
      std::copy(choice.ints.begin(), choice.ints.end(), key.ints);
      DrawConstants draw;
      draw.uniforms = uniforms;
      draw.implied_w = choice.implied_w;
      static constexpr uint32_t kSets[] = {kAllVaryings, 7 | kVaryColor,
                                           1 | kVaryColor | kVaryNormal | kVaryView};
      bool fresh = false, new_reads = false;
      std::vector<uint32_t> lanes;
      for (const uint32_t varyings : kSets) {
        try {
          SpecializedVertex result;
          VertexShaderKey vs = key;
          if (SpecializeVertex(key, draw, varyings, &result)) {
            vs.code = result.code.data();
            vs.swizzle = result.swizzle.data();
            vs.entry = 0;
            for (const auto& dep : result.dependencies) {
              if (dep.lane < 4 * kFloatUniforms && !fixed_rows.count(dep.lane / 4)) lanes.push_back(dep.lane);
            }
          }
          VertexConstants constants;
          VertexTail tail;
          tail.varyings = varyings;
          std::string text =
              TranslateVertexShader(vs, &constants, tail);
          if (texts.insert(text).second) {
            fresh = true;
            new_reads |= read_sets.insert(RelativeReads(text)).second;
            std::ofstream(out + "." + std::to_string(e) + "." +
                          std::to_string(texts.size()) + ".vert")
                << text;
          }
        } catch (const std::exception& error) {
          refused.insert(error.what());
        }
      }
      if (!fresh && tried > 1) continue;  // nothing new down this way
      for (const uint32_t lane : lanes) {
        for (const float value : kValues) {
          Choice next = choice;
          next.lanes[lane] = value;
          offer(next);
        }
      }
      for (int b = 0; b < 16; ++b) {
        if (fixed_bools >> b & 1) continue;
        Choice next = choice;
        next.bools ^= 1u << b;
        offer(next);
      }
      for (int i = 0; i < 4; ++i) {
        for (uint32_t count = 0; count < 4 && !(fixed_ints >> i & 1); ++count) {
          Choice next = choice;
          next.ints[i] = (next.ints[i] & 0xffff00) | count;
          offer(next);
        }
      }
      Choice next = choice;
      next.implied_w ^= 0xffff;
      offer(next);
      auto& to = new_reads ? urgent : queue;
      to.insert(to.end(), next_choices.begin(), next_choices.end());
    }
    std::printf("entry %u (fixed: bools %04x, ints %x, %zu rows): %u choices, %zu shaders%s", e, fixed_bools, fixed_ints, fixed_rows.size(), tried, texts.size(),
                !urgent.empty() ? " (stopped before all relative reads)"
                : !queue.empty() ? " (all relative reads, not all else)" : "");
    for (const auto& r : refused) std::printf("; refused: %s", r.c_str());
    std::printf("\n");
  }
}
