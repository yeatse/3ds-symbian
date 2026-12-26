// Programs to link at startup, as source pairs, never GL object names: the list
// that ships with the game data, and those drawn in earlier sessions.
// Decode the entire file before passing any text to the driver.
#pragma once

#include <cstdint>
#include <cstring>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <vector>

#include "native_heap.h"

namespace ctr::gpu::warmup {

constexpr unsigned kMaxPrograms = 1200;  // in a list
// A linked program takes 150 KB of the 808's 128 MB of graphics memory, of which
// the system has 26 MB and the rest of the game up to 20 MB.
constexpr unsigned kMaxWarm = 320;    // linked at startup
constexpr unsigned kMaxLinked = 440;  // at any time
constexpr unsigned kMaxBytes = 6 * 1024 * 1024;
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

// The programs to link at startup: the first `max` different ones of both lists.
inline std::vector<Entry> Select(const std::vector<Entry>& learned,
                                 const std::vector<Entry>& shipped, unsigned max = kMaxWarm) {
  std::vector<Entry> out;
  std::set<std::tuple<std::string_view, std::string_view, std::uint32_t>> seen;
  for (const auto* list : {&learned, &shipped}) {
    for (const auto& e : *list) {
      if (out.size() == max) return out;
      if (seen.insert({e.vertex, e.fragment, e.mask}).second) out.push_back(e);
    }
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
inline unsigned Encode(const std::vector<Entry>& links,
                       const std::vector<Entry>& older, std::string_view build,
                       Bytes& bytes, unsigned max_programs = kMaxPrograms,
                       unsigned max_bytes = kMaxBytes) {
  std::unordered_map<std::string_view, std::uint32_t> index;
  std::vector<std::string_view> stages;
  std::set<std::tuple<std::uint32_t, std::uint32_t, std::uint32_t>> seen;
  std::string table;
  std::size_t size = 4 + build.size() + 1 + 3 * sizeof(std::uint32_t);
  unsigned n = 0;
  for (const auto* list : {&links, &older}) {
    for (const auto& e : *list) {
      if (n == max_programs) break;
      if (e.mask > 0xffff || !ValidStage(e.vertex) || !ValidStage(e.fragment)) {
        continue;
      }
      std::size_t added = 3 * sizeof(std::uint32_t) + sizeof(DrawState);
      for (const auto text : {e.vertex, e.fragment}) {
        if (!index.contains(text)) added += sizeof(std::uint32_t) + text.size();
      }
      if (size + added > max_bytes) continue;
      auto stage = [&](std::string_view text) {
        const auto [it, fresh] = index.emplace(text, stages.size());
        if (fresh) stages.push_back(text);
        return it->second;
      };
      const std::uint32_t vertex = stage(e.vertex), fragment = stage(e.fragment);
      if (!seen.insert({vertex, fragment, e.mask}).second) continue;
      size += added;
      PutWord(table, vertex);
      PutWord(table, fragment);
      PutWord(table, e.mask);
      table.append(reinterpret_cast<const char*>(&e.state), sizeof(e.state));
      ++n;
    }
  }
  bytes.clear();
  bytes.reserve(size);
  bytes = "GLW3";
  bytes.append(build);
  bytes.push_back('\0');
  PutWord(bytes, stages.size());
  for (const auto text : stages) {
    PutWord(bytes, text.size());
    bytes.append(text);
  }
  PutWord(bytes, n);
  bytes.append(table);
  PutWord(bytes, Checksum(View(bytes)));
  return n;
}

inline bool Decode(std::string_view bytes, std::string_view build,
                   std::vector<Entry>& links) {
  links.clear();
  std::uint32_t sum;
  if (bytes.size() > kMaxBytes || bytes.size() < 5 + build.size() + sizeof(sum)) {
    return false;
  }
  std::memcpy(&sum, bytes.data() + bytes.size() - sizeof(sum), sizeof(sum));
  bytes.remove_suffix(sizeof(sum));
  if (!bytes.starts_with("GLW3") || bytes.substr(4, build.size()) != build ||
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
  std::vector<Entry> decoded;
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
    decoded.push_back(e);
  }
  if (!bytes.empty()) return false;
  links.swap(decoded);
  return !links.empty();
}

// The build string of the shipped list. It outlives runtime versions: an entry
// the shader generator no longer produces costs time but never shows.
inline constexpr std::string_view kShippedBuild = "collected";

int Read(Bytes& bytes);
int ReadShipped(Bytes& bytes);  // E:\<game>\programs.bin
int Write(const Bytes& bytes);

}  // namespace ctr::gpu::warmup
