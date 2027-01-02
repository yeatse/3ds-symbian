// Programs to link ahead of their use, as source pairs, never GL object names: the list
// that ships with the game data, and those drawn in earlier sessions.
// Decode the entire file before passing any text to the driver.
#pragma once

#include <cstdint>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <vector>

#include "native_heap.h"

namespace ctr::gpu::warmup {

constexpr unsigned kMaxPrograms = 1200;  // in a list
constexpr unsigned kMaxUses = 32768;
// Programs linked at any time. One takes 110 to 150 KB of the 808's 128 MB of
// graphics memory, of which the system has 26 MB and the rest of the game up to
// 20 MB.
constexpr unsigned kMaxLinked = 440;
// Programs of this many stages are linked at startup, 63 on top of the title's.
constexpr unsigned kCommonStages = 10;
constexpr unsigned kMaxBytes = 6 * 1024 * 1024;
constexpr unsigned kMaxKeys = 4096;
constexpr unsigned kRows = 96;  // kFloatUniforms
constexpr unsigned kMaxStage = 32 * 1024;
constexpr unsigned kMaxAttributes = 16;
constexpr unsigned kMaxStride = 256;

// The GL state of the first draw that the driver may build into the shader.
// The 808 does so with the vertex layout: a draw with another stride or offset
// than the warmup's compiles again. Stored as raw bytes, so it has no padding.
struct DrawState {
  struct Attribute {
    std::uint16_t type;
    std::uint8_t enabled, size, normalized;
    std::uint8_t stream;  // attributes interleaved in one array share it
    std::uint16_t stride, offset;  // offset from the stream's first attribute
  };
  std::uint16_t blend_func[4];  // source and destination color, then alpha
  std::uint16_t blend_equation[2];
  std::uint16_t depth_func, cull_face;  // cull_face is 0 without culling
  std::uint8_t blend, depth_test, stencil_test, color_mask, depth_write, unused;
  Attribute attributes[kMaxAttributes];
};
static_assert(sizeof(DrawState) == 22 + 10 * kMaxAttributes);

// Megabytes, so off the C++ allocator.
using Bytes = std::basic_string<char, std::char_traits<char>, NativeAllocator<char>>;
inline std::string_view View(const Bytes& b) { return {b.data(), b.size()}; }

struct Entry {
  std::string_view vertex, fragment;
  std::uint32_t mask;
  DrawState state;
};

// What the PICA registers of a draw are hashed to, and what else the generator
// has to say about the program they select. Saves generating its text.
struct Key {
  std::uint64_t key, derived;
  std::uint32_t program;  // place in the list
  std::uint32_t light_plan, dynamic_reads, constant_count;
  std::uint8_t constants[kRows];
};
static_assert(sizeof(Key) == 128);

// Hash of a fragment key, and the vertex outputs that material needs.
struct Material {
  std::uint64_t key;
  std::uint32_t varyings, unused;
};
static_assert(sizeof(Material) == 16);

// A program that a stage draws.
struct Use {
  std::uint32_t stage, program;  // id, see stages.h, and place in the list
};

struct List {
  std::vector<Entry> programs;
  std::uint32_t generator = 0;  // hash of the generator's source files
  std::vector<Key, NativeAllocator<Key>> keys;
  std::vector<Material> materials;
  std::vector<Use, NativeAllocator<Use>> uses;
};

// The programs of `stage` in both lists, each once.
inline std::vector<const Entry*> Select(const List& learned, const List& shipped,
                                        std::uint32_t stage) {
  std::vector<const Entry*> out;
  std::set<std::tuple<std::string_view, std::string_view, std::uint32_t>> seen;
  for (const auto* list : {&learned, &shipped}) {
    for (const auto& use : list->uses) {
      if (use.stage != stage) continue;
      const auto& e = list->programs[use.program];
      if (seen.insert({e.vertex, e.fragment, e.mask}).second) out.push_back(&e);
    }
  }
  return out;
}

// The programs of at least `stages` stages.
inline std::vector<const Entry*> SelectCommon(const List& list, unsigned stages) {
  std::set<std::pair<std::uint32_t, std::uint32_t>> uses;
  std::vector<unsigned> counts(list.programs.size());
  for (const auto& use : list.uses) {
    if (uses.insert({use.program, use.stage}).second) ++counts[use.program];
  }
  std::vector<const Entry*> out;
  for (std::size_t i = 0; i < counts.size(); ++i) {
    if (counts[i] >= stages) out.push_back(&list.programs[i]);
  }
  return out;
}

inline std::uint32_t Checksum(std::string_view bytes) {
  std::uint32_t h = 2166136261u;
  for (unsigned char b : bytes) {
    h = (h ^ b) * 16777619u;
  }
  return h;
}

inline bool ValidStage(std::string_view text) {
  return !text.empty() && text.size() <= kMaxStage &&
         text.find('\0') == std::string_view::npos;
}

// Finds the interleaved arrays among the enabled attributes, given where each
// one starts and the buffer it is in.
inline void SetStreams(DrawState& state, const std::uint32_t (&start)[kMaxAttributes],
                       const std::uint32_t (&buffer)[kMaxAttributes]) {
  std::uint32_t first[kMaxAttributes] = {};
  unsigned streams = 0;
  for (unsigned i = 0; i < kMaxAttributes; ++i) {
    auto& a = state.attributes[i];
    if (!a.enabled) continue;
    a.stream = static_cast<std::uint8_t>(streams);
    for (unsigned k = 0; k < i; ++k) {
      const auto& other = state.attributes[k];
      const std::uint32_t apart = start[i] > start[k] ? start[i] - start[k] : start[k] - start[i];
      if (other.enabled && other.stride == a.stride && buffer[k] == buffer[i] && apart < a.stride) {
        a.stream = other.stream;
        break;
      }
    }
    if (a.stream == streams) first[streams++] = start[i];
    first[a.stream] = first[a.stream] < start[i] ? first[a.stream] : start[i];
  }
  for (unsigned i = 0; i < kMaxAttributes; ++i) {
    auto& a = state.attributes[i];
    if (a.enabled) a.offset = static_cast<std::uint16_t>(start[i] - first[a.stream]);
  }
}

template <typename String>
void PutWord(String& bytes, std::uint32_t value) {
  bytes.append(reinterpret_cast<const char*>(&value), sizeof(value));
}

// `links` first, then what `older` has beyond them, so that a full cache drops
// the programs that have gone unused for longest. The build string also
// invalidates old generator outputs when the runtime is upgraded.
inline unsigned Encode(const List& links, const List& older, std::string_view build,
                       Bytes& bytes, unsigned max_programs = kMaxPrograms,
                       unsigned max_bytes = kMaxBytes) {
  std::unordered_map<std::string_view, std::uint32_t> index;
  std::vector<std::string_view> stages;
  std::map<std::tuple<std::uint32_t, std::uint32_t, std::uint32_t>, std::uint32_t> seen;
  std::set<std::uint64_t> keys, materials;
  std::set<std::pair<std::uint32_t, std::uint32_t>> uses;
  std::string table, key_table, material_table, use_table;
  std::size_t size = 4 + build.size() + 1 + 7 * sizeof(std::uint32_t);
  unsigned n = 0;
  for (const auto* list : {&links, &older}) {
    constexpr auto kDropped = ~0u;
    std::vector<std::uint32_t> places(list->programs.size(), kDropped);
    for (std::size_t i = 0; i < places.size(); ++i) {
      const auto& e = list->programs[i];
      if (e.mask > 0xffff || !ValidStage(e.vertex) || !ValidStage(e.fragment)) {
        continue;
      }
      const auto old_vertex = index.find(e.vertex), old_fragment = index.find(e.fragment);
      if (old_vertex != index.end() && old_fragment != index.end()) {
        const auto it = seen.find({old_vertex->second, old_fragment->second, e.mask});
        if (it != seen.end()) {
          places[i] = it->second;
          continue;
        }
      }
      std::size_t added = 3 * sizeof(std::uint32_t) + sizeof(DrawState);
      for (const auto text : {e.vertex, e.fragment}) {
        if (!index.contains(text)) added += sizeof(std::uint32_t) + text.size();
      }
      if (n == max_programs || size + added > max_bytes) continue;
      auto stage = [&](std::string_view text) {
        const auto [it, fresh] = index.emplace(text, stages.size());
        if (fresh) stages.push_back(text);
        return it->second;
      };
      const std::uint32_t vertex = stage(e.vertex), fragment = stage(e.fragment);
      seen.emplace(std::tuple{vertex, fragment, e.mask}, n);
      size += added;
      PutWord(table, vertex);
      PutWord(table, fragment);
      PutWord(table, e.mask);
      table.append(reinterpret_cast<const char*>(&e.state), sizeof(e.state));
      places[i] = n++;
    }
    for (auto use : list->uses) {
      if (use.program >= places.size() || places[use.program] == kDropped ||
          uses.size() == kMaxUses || size + sizeof(use) > max_bytes ||
          !uses.insert({use.stage, places[use.program]}).second) {
        continue;
      }
      use.program = places[use.program];
      use_table.append(reinterpret_cast<const char*>(&use), sizeof(use));
      size += sizeof(use);
    }
    // Keys and materials of another generator are not worth keeping.
    if (list->generator != links.generator) continue;
    for (auto key : list->keys) {
      if (key.program >= places.size() || places[key.program] == kDropped ||
          keys.size() == kMaxKeys || size + sizeof(key) > max_bytes ||
          !keys.insert(key.key).second) {
        continue;
      }
      key.program = places[key.program];
      key_table.append(reinterpret_cast<const char*>(&key), sizeof(key));
      size += sizeof(key);
    }
    for (const auto& material : list->materials) {
      if (materials.size() == kMaxKeys || size + sizeof(material) > max_bytes ||
          !materials.insert(material.key).second) {
        continue;
      }
      material_table.append(reinterpret_cast<const char*>(&material), sizeof(material));
      size += sizeof(material);
    }
  }
  bytes.clear();
  bytes.reserve(size);
  bytes = "GLW5";
  bytes.append(build);
  bytes.push_back('\0');
  PutWord(bytes, stages.size());
  for (const auto text : stages) {
    PutWord(bytes, text.size());
    bytes.append(text);
  }
  PutWord(bytes, n);
  bytes.append(table);
  PutWord(bytes, links.generator);
  PutWord(bytes, keys.size());
  bytes.append(key_table);
  PutWord(bytes, materials.size());
  bytes.append(material_table);
  PutWord(bytes, uses.size());
  bytes.append(use_table);
  PutWord(bytes, Checksum(View(bytes)));
  return n;
}

// The entries of `list` point into `bytes`.
inline bool Decode(std::string_view bytes, std::string_view build, List& list) {
  list = {};
  std::uint32_t sum;
  if (bytes.size() > kMaxBytes || bytes.size() < 5 + build.size() + sizeof(sum)) {
    return false;
  }
  std::memcpy(&sum, bytes.data() + bytes.size() - sizeof(sum), sizeof(sum));
  bytes.remove_suffix(sizeof(sum));
  if (!bytes.starts_with("GLW5") || bytes.substr(4, build.size()) != build ||
      bytes[4 + build.size()] || Checksum(bytes) != sum) {
    return false;
  }
  bytes.remove_prefix(5 + build.size());
  auto take = [&](void* out, std::size_t size) {
    if (bytes.size() < size) return false;
    std::memcpy(out, bytes.data(), size);
    bytes.remove_prefix(size);
    return true;
  };
  std::uint32_t count;
  if (!take(&count, sizeof(count)) || count > 2 * kMaxPrograms) return false;
  std::vector<std::string_view> stages;
  for (; count; --count) {
    std::uint32_t size;
    if (!take(&size, sizeof(size)) || size > bytes.size() ||
        !ValidStage(bytes.substr(0, size))) {
      return false;
    }
    stages.push_back(bytes.substr(0, size));
    bytes.remove_prefix(size);
  }
  if (!take(&count, sizeof(count)) || count > kMaxPrograms) return false;
  List decoded;
  decoded.programs.reserve(count);
  for (; count; --count) {
    std::uint32_t header[3];
    Entry e;
    if (!take(header, sizeof(header)) || !take(&e.state, sizeof(e.state)) ||
        header[0] >= stages.size() || header[1] >= stages.size() ||
        header[2] > 0xffff) {
      return false;
    }
    for (const auto& at : e.state.attributes) {
      if (at.stream >= kMaxAttributes || at.stride > kMaxStride || at.offset > at.stride) return false;
    }
    e.vertex = stages[header[0]];
    e.fragment = stages[header[1]];
    e.mask = header[2];
    decoded.programs.push_back(e);
  }
  if (!take(&decoded.generator, sizeof(decoded.generator)) || !take(&count, sizeof(count)) ||
      count > kMaxKeys) {
    return false;
  }
  decoded.keys.resize(count);
  for (auto& key : decoded.keys) {
    if (!take(&key, sizeof(key)) || key.program >= decoded.programs.size() ||
        key.constant_count > kRows) {
      return false;
    }
  }
  if (!take(&count, sizeof(count)) || count > kMaxKeys) return false;
  decoded.materials.resize(count);
  for (auto& material : decoded.materials) {
    if (!take(&material, sizeof(material))) return false;
  }
  if (!take(&count, sizeof(count)) || count > kMaxUses) return false;
  decoded.uses.resize(count);
  for (auto& use : decoded.uses) {
    if (!take(&use, sizeof(use)) || use.program >= decoded.programs.size()) return false;
  }
  if (!bytes.empty() || decoded.programs.empty()) return false;
  list = std::move(decoded);
  return true;
}

// The build string of the shipped list. It outlives runtime versions: an entry
// the shader generator no longer produces costs time but never shows.
// Keys and materials hold only for the generator that wrote them.
inline constexpr std::string_view kShippedBuild = "collected";

int Read(Bytes& bytes);
int ReadShipped(Bytes& bytes);  // E:\<game>\programs.bin
int Write(const Bytes& bytes);

}  // namespace ctr::gpu::warmup
