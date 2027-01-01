// The stage the game loads, told by what it reads from the RomFS: each one has a
// file StageData/<name>StageMap1.szs. Its place in romfs.bin is the stage's id,
// the same on the phone and the desktop.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string_view>
#include <vector>

namespace ctr::gpu {

struct Stages {
  static constexpr std::uint32_t kHeader = 40;  // bytes

  std::vector<std::uint32_t> ids;  // sorted
  // The title, and the map read right after it, before its demo is played.
  std::uint32_t title = 0, demo = 0;

  bool Has(std::uint32_t id) const { return std::binary_search(ids.begin(), ids.end(), id); }

  // `header` has the first kHeader bytes of the image. Where its file table is.
  static std::uint32_t TableAt(const std::uint8_t* header) { return Word(header + 28); }
  static std::uint32_t TableSize(const std::uint8_t* header) { return Word(header + 32); }

  // False if the table is damaged.
  bool Parse(const std::uint8_t* header, const std::uint8_t* table) {
    const std::uint32_t size = TableSize(header), data = Word(header + 36);
    for (std::uint32_t at = 0; at < size;) {
      // Directory, sibling, offset64, size64, hash chain, length of the name.
      if (size - at < 32) return false;
      const std::uint32_t length = Word(table + at + 28);
      if (length > size - at - 32 || length % 2) return false;
      const std::uint8_t* const name = table + at + 32;
      if (Ends(name, length, "StageMap1.szs")) {
        const std::uint32_t id = data + Word(table + at + 8);
        ids.push_back(id);
        if (Is(name, length, "TitleStageMap1.szs")) title = id;
        if (Is(name, length, "DemoGameOverStageMap1.szs")) demo = id;
      }
      at += 32 + ((length + 3) & ~3u);
    }
    std::sort(ids.begin(), ids.end(), [](std::uint32_t a, std::uint32_t b) { return a < b; });
    return true;
  }

 private:
  static std::uint32_t Word(const std::uint8_t* p) {
    std::uint32_t v;
    std::memcpy(&v, p, sizeof(v));
    return v;
  }

  static bool Is(const std::uint8_t* utf16, std::uint32_t bytes, std::string_view name) {
    return bytes == 2 * name.size() && Ends(utf16, bytes, name);
  }

  static bool Ends(const std::uint8_t* utf16, std::uint32_t bytes, std::string_view end) {
    if (bytes < 2 * end.size()) return false;
    utf16 += bytes - 2 * end.size();
    for (std::size_t i = 0; i < end.size(); ++i) {
      if (utf16[2 * i] != static_cast<std::uint8_t>(end[i]) || utf16[2 * i + 1]) return false;
    }
    return true;
  }
};

// Reads the table of romfs.bin. A Symbian error code.
int LoadStages();
const Stages& GetStages();

// Any thread: the game reads from `offset` of romfs.bin.
void OnRomFsRead(std::uint32_t offset);
// The stage whose map was read last, 0 before the first.
std::uint32_t RequestedStage();

}  // namespace ctr::gpu
