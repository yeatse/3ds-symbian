// Fixed-size little-endian records for tools/stall_trace.py. Numeric tags
// are stable across versions, including gaps for retired probes.
#pragma once

#include <cstdint>

namespace oot3d::stall {

enum class Kind : uint16_t {
  Sync = 0x5301,  // dropped records, current tick, uptime ms, Hz
  Start = 1,      // zero flags and period for a renderer-only session
  Stop = 2,
  List = 10,
  Write = 17,  // 1 = CSV
  Link = 28,   // detail = program number
  LinkStatus = 29,
  Reflect = 30,
  LargeConstants = 33,  // program number (9 bits), vec4 rows (7 bits)
};

struct Record {
  Kind kind;
  uint16_t detail;
  uint32_t begin, end, aux;
};

static_assert(sizeof(Record) == 16);

constexpr uint32_t Threshold(uint32_t hz, uint32_t us) {
  return static_cast<uint32_t>((uint64_t{hz} * us + 999999) / 1000000);
}

// Keep room for Stop and Sync even if the preceding write is still pending.
struct Batch {
  static constexpr unsigned kCapacity = 1024;
  static constexpr unsigned kWriteAt = 256;
  Record records[kCapacity];
  unsigned used = 0;
  uint32_t dropped = 0;

  void Push(Record r) {
    if (used < kCapacity - 2) {
      records[used++] = r;
    } else {
      ++dropped;
    }
  }

  // Submit immediately when the batch reaches kWriteAt or the session ends.
  uint32_t Seal(uint32_t tick, uint32_t ms, uint32_t hz, bool final) {
    if (final) {
      records[used++] = {Kind::Stop, 0, tick, tick, 0};
    }
    const auto lost = dropped;
    dropped = 0;
    const auto n = static_cast<uint16_t>(lost > 65535 ? 65535 : lost);
    records[used++] = {Kind::Sync, n, tick, ms, hz};
    return lost;
  }
};

}  // namespace oot3d::stall
