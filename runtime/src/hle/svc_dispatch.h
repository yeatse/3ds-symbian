#pragma once

#include <cstdint>

namespace oot3d {

struct SvcFrame {
  std::uint32_t r[13];
  std::uint32_t lr;  // return address in the guest
};

void SetSvcTrace(int count);

// Runs the guest's _start on the main thread's slot; never returns.
[[noreturn]] void StartMainThread(std::uint32_t entry);

}  // namespace oot3d
