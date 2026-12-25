// The render thread owns the trace and its file handles.
#pragma once

#include <e32std.h>

#include "gpu/stall_format.h"

class RFs;

namespace sm3dl::stall {

extern bool gEnabled;
extern uint32_t gThreshold, gListThreshold;
extern int gDirection;

void Start(RFs& fs);
void Collect();
void Stop(bool close);

inline uint32_t Tick() {
  if (gDirection) {
    const uint32_t n = User::FastCounter();
    return gDirection > 0 ? n : -n;
  }
  TTime now;
  now.UniversalTime();
  return static_cast<uint32_t>(now.Int64());
}

void Slow(Kind kind, uint16_t detail, uint32_t begin, uint32_t end,
          int64_t cpu_start);

template <typename F>
inline void Measure(Kind kind, uint16_t detail, int64_t cpu_start, F call) {
  const bool enabled = gEnabled;
  const auto begin = enabled ? Tick() : 0;
  call();
  if (enabled) {
    const auto end = Tick();
    if (end - begin >= (kind == Kind::List ? gListThreshold : gThreshold)) {
      Slow(kind, detail, begin, end, cpu_start);
    }
  }
}

}  // namespace sm3dl::stall
