// Shared state of the Route B runtime: the relocated guest image and the
// helpers every HLE module uses to report and stop.
#pragma once

#include <e32std.h>

#include <cstdint>

namespace oot3d {

using std::uint32_t;

inline constexpr uint32_t kTrampolineAreaSize = 0x40000;

struct Image {
  TUint8* base = nullptr;  // B_code: guest address 0x00100000 lives here
  uint32_t orig_end = 0;   // page-aligned end of .bss, original addresses
  uint32_t delta = 0;      // B_code - 0x00100000
  TUint8* trampolines = nullptr;
  uint32_t entry = 0;      // host address of _start
};

extern Image gImage;

// Host address of a guest address inside the original image range.
inline uint32_t OrigToHost(uint32_t addr) { return addr + gImage.delta; }

inline uint32_t HostToOrig(uint32_t addr) { return addr - gImage.delta; }

// Bring-up rule (SPEC section 0): print the full context, then stop the
// whole process. Never returns.
[[noreturn]] void Fatal(const char* what, uint32_t detail);

// The pages the guest addresses as 0x1FF80000 and 0x1FF81000. They live in
// their own chunk: the EXE's static data sits inside the original image
// range, where every guest access would look like a missed relocation.
extern TUint8* gSharedConfig;
extern TUint8* gSharedPage;

TInt InitSharedPages();

}  // namespace oot3d
