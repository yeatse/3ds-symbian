#pragma once

#include <cstdint>
#include <cstring>
#include <vector>

namespace oot3d::gpu::trace {

// Each read has a stable address across repetitions, including unaligned views.
class Reads {
  struct Range {
    std::uintptr_t address;
    unsigned length, offset;
  };
  std::vector<Range> ranges;
  std::vector<std::uint8_t> bytes;
  unsigned cursor = 0;

 public:
  static constexpr unsigned limit = 8 * 1024 * 1024;
  unsigned Size() const { return bytes.size(); }
  void Rewind() { cursor = 0; }
  bool Done() const { return cursor == ranges.size(); }

  bool Save(const std::uint8_t* src, unsigned n) {
    const auto addr = reinterpret_cast<std::uintptr_t>(src);
    const unsigned off = Size() + ((addr - Size()) & 7u);
    if (off > limit || n > limit - off || ranges.size() >= 8192) return false;
    // Shared streams must keep their identity for the VBO and texture caches.
    for (const auto& r : ranges) {
      if (r.address == addr && r.length == n &&
          !std::memcmp(bytes.data() + r.offset, src, n)) {
        const auto copy = r;
        ranges.push_back(copy);
        return true;
      }
    }
    ranges.push_back({addr, n, off});
    bytes.resize(off + n);
    if (n) std::memcpy(bytes.data() + off, src, n);
    return true;
  }

  std::uint8_t* Next(const std::uint8_t* src, unsigned n) {
    if (Done()) return nullptr;
    const auto& r = ranges[cursor];
    if (r.address != reinterpret_cast<std::uintptr_t>(src) || n != r.length)
      return nullptr;
    ++cursor;
    return bytes.data() + r.offset;
  }
};
}  // namespace oot3d::gpu::trace
