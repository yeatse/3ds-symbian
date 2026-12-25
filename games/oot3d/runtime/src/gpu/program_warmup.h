// A small set of previously drawn source pairs, never GL object names.
// Decode the entire file before passing any text to the driver.
#pragma once

#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace oot3d::gpu::warmup {

constexpr unsigned kMaxPrograms = 16;
constexpr unsigned kMaxBytes = 256 * 1024;
constexpr unsigned kMaxStage = 32 * 1024;
constexpr unsigned kBudgetUs = 1000000;

struct Entry {
  std::string_view vertex, fragment;
  std::uint32_t mask, cost_us;
  bool split;
};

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

// The caller supplies the most expensive links first. The build string also
// invalidates old generator outputs when the runtime is upgraded.
inline unsigned Encode(const std::vector<Entry>& links, std::string_view build,
                       std::string& bytes) {
  bytes = "GLW1";
  bytes.append(build);
  bytes.push_back('\0');
  unsigned n = 0;
  for (const auto& e : links) {
    if (n == kMaxPrograms) {
      break;
    }
    if (e.mask > 0xffff || !ValidStage(e.vertex) || !ValidStage(e.fragment)) {
      continue;
    }
    const std::uint32_t header[] = {e.mask | (std::uint32_t(e.split) << 16),
                                    e.cost_us, std::uint32_t(e.vertex.size()),
                                    std::uint32_t(e.fragment.size())};
    if (bytes.size() + sizeof(header) + e.vertex.size() + e.fragment.size() +
            sizeof(std::uint32_t) >
        kMaxBytes) {
      continue;
    }
    bytes.append(reinterpret_cast<const char*>(header), sizeof(header));
    bytes.append(e.vertex);
    bytes.append(e.fragment);
    ++n;
  }
  const auto sum = Checksum(bytes);
  bytes.append(reinterpret_cast<const char*>(&sum), sizeof(sum));
  return n;
}

inline bool Decode(std::string_view bytes, std::string_view build,
                   std::vector<Entry>& links) {
  links.clear();
  if (bytes.size() > kMaxBytes || bytes.size() < 9 + build.size()) {
    return false;
  }
  std::uint32_t sum;
  std::memcpy(&sum, bytes.data() + bytes.size() - sizeof(sum), sizeof(sum));
  bytes.remove_suffix(sizeof(sum));
  if (!bytes.starts_with("GLW1") || bytes.substr(4, build.size()) != build ||
      bytes[4 + build.size()] || Checksum(bytes) != sum) {
    return false;
  }
  bytes.remove_prefix(5 + build.size());
  std::vector<Entry> decoded;
  while (!bytes.empty()) {
    std::uint32_t header[4];
    if (decoded.size() >= kMaxPrograms || bytes.size() < sizeof(header)) {
      return false;
    }
    std::memcpy(header, bytes.data(), sizeof(header));
    bytes.remove_prefix(sizeof(header));
    if (header[0] > 0x1ffff || header[2] > kMaxStage || header[3] > kMaxStage ||
        header[2] + header[3] > bytes.size()) {
      return false;
    }
    const auto vs = bytes.substr(0, header[2]);
    const auto fs = bytes.substr(header[2], header[3]);
    if (!ValidStage(vs) || !ValidStage(fs)) {
      return false;
    }
    decoded.push_back(
        {vs, fs, header[0] & 0xffff, header[1], bool(header[0] & 0x10000)});
    bytes.remove_prefix(header[2] + header[3]);
  }
  links.swap(decoded);
  return !links.empty();
}

int Read(std::string& bytes);
int Write(const std::string& bytes);

}  // namespace oot3d::gpu::warmup
