// Minimal INI integer parser used on both Symbian and host unit tests.
#pragma once

#include <cstddef>
#include <cstring>

namespace oot3d {

inline bool ParseIniInt(const char* data, std::size_t len, const char* key,
                        int* out) {
  if (!data || !key || !out) {
    return false;
  }
  const std::size_t klen = std::strlen(key);
  bool found = false;
  std::size_t i = 0;
  while (i < len) {
    std::size_t end = i;
    while (end < len && data[end] != '\n' && data[end] != '\r') {
      ++end;
    }
    std::size_t p = i;
    while (p < end && (data[p] == ' ' || data[p] == '\t')) {
      ++p;
    }
    if (p < end && data[p] != '#' && data[p] != ';' &&
        end - p >= klen && std::memcmp(data + p, key, klen) == 0) {
      std::size_t q = p + klen;
      while (q < end && (data[q] == ' ' || data[q] == '\t')) {
        ++q;
      }
      if (q < end && data[q] == '=') {
        ++q;
        while (q < end && (data[q] == ' ' || data[q] == '\t')) {
          ++q;
        }
        bool neg = false;
        if (q < end && (data[q] == '-' || data[q] == '+')) {
          neg = (data[q] == '-');
          ++q;
        }
        unsigned val = 0;
        bool any_digit = false;
        while (q < end && data[q] >= '0' && data[q] <= '9') {
          any_digit = true;
          val = val * 10u + static_cast<unsigned>(data[q] - '0');
          ++q;
        }
        while (q < end && (data[q] == ' ' || data[q] == '\t')) {
          ++q;
        }
        if (any_digit &&
            (q == end || data[q] == '#' || data[q] == ';')) {
          *out = neg ? -static_cast<int>(val) : static_cast<int>(val);
          found = true;
        }
      }
    }
    i = end + 1;
  }
  return found;
}

}  // namespace oot3d
