// 256KB-aligned stack slots holding each thread's TLS. A guest thread runs with
// SP inside its slot; the TLS stubs clear the low 18 bits of SP to find the
// slot base, which holds the 3DS TLS block (IPC command buffer at +0x80).
#pragma once

#include <e32std.h>

#include <cstdint>

namespace sm3dl {

using std::uint32_t;

inline constexpr uint32_t kSlotSize = 0x40000;
inline constexpr uint32_t kTlsSize = 0x200;
inline constexpr uint32_t kIpcBufferOffset = 0x80;

struct Slot {
  uint32_t base = 0;  // 3DS TLS block
  uint32_t top = 0;   // initial SP, 8-byte aligned
};

TInt InitSlots(TInt count);

// Lowest slot; every guest stack lies above it.
uint32_t FirstSlot();

// Returns KErrNoMemory once every slot is taken.
TInt AllocateSlot(Slot* slot);

void FreeSlot(const Slot& slot);

// Slot of the calling thread, from its SP.
inline uint32_t CurrentSlotBase() {
  uint32_t sp;
  asm volatile("mov %0, sp" : "=r"(sp));
  return sp & ~(kSlotSize - 1);
}

inline uint32_t* IpcBuffer() {
  return reinterpret_cast<uint32_t*>(CurrentSlotBase() + kIpcBufferOffset);
}

}  // namespace sm3dl

extern "C" {
// Calls fn(arg) with SP = stack_top and restores the caller's SP afterwards.
std::uint32_t sm3dl_call_on_stack(std::uint32_t fn, std::uint32_t stack_top,
                                  std::uint32_t arg);
// Common SVC entry; the per-number stubs in the trampoline area jump here.
void sm3dl_svc_common();
}
