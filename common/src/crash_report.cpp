#include "crash_report.h"
#include "game.h"

#include <e32debug.h>
#include <e32std.h>
#include <f32file.h>

#include <atomic>
#include <cstdint>
#include <cstdio>

#include "runtime.h"
#include "stack_tls.h"

namespace ctr {
namespace {

using std::uint32_t;

std::atomic<bool> gReporting{false};
char gReport[4096];

bool In(uint32_t v, uint32_t lo, uint32_t hi) { return v >= lo && v < hi; }

void OnFault(TExcType type) {
  if (gReporting.exchange(true)) {
    // Another thread is writing its report and will end the process.
    for (;;) User::After(1000000);
  }
  uint32_t sp;
  asm volatile("mov %0, sp" : "=r"(sp));

  // Searched for return addresses and the faulting PC, which the kernel saves
  // just above the handler's frame. A guest thread runs on its slot stack.
  uint32_t end = (sp & ~(kSlotSize - 1)) + kSlotSize;
  TThreadStackInfo stack;
  if (RThread().StackInfo(stack) == KErrNone && In(sp, stack.iLimit, stack.iBase)) {
    end = stack.iBase;
  }
  if (end - sp > 2048) end = sp + 2048;

  uint32_t code_lo = 0, code_hi = 0;
  TProcessMemoryInfo info;
  if (RProcess().GetMemoryInfo(info) == KErrNone) {
    code_lo = info.iCodeBase;
    code_hi = info.iCodeBase + info.iCodeSize;
  }
  const auto guest_lo = reinterpret_cast<uint32_t>(gImage.base);
  const uint32_t guest_hi = gImage.base ? OrigToHost(gImage.orig_end) : 0;

  char name[17] = {};
  const TName thread_name = RThread().Name();
  for (int i = 0; i < 16 && i < thread_name.Length(); ++i) {
    name[i] = static_cast<char>(thread_name[i]);
  }
  int len = std::snprintf(gReport, sizeof(gReport),
                          GAME_TAG " CRASH version=" GAME_VERSION " thread=%s exc=%d sp=0x%08x\n"
                          "exe code 0x%08x-0x%08x, WatchFaults at h:%x, guest delta 0x%08x\n"
                          "stack words, then code addresses on it (h: exe offset, g: guest original):\n",
                          name, static_cast<int>(type), sp, code_lo, code_hi,
                          reinterpret_cast<uint32_t>(&WatchFaults) - code_lo, gImage.delta);
  // EKA2 pushes {type, abort kind, fault address, fault status, cpsr, r0-r15}
  // before it re-enters the process to call this handler.
  for (uint32_t a = sp; a + 21 * 4 <= end; a += 4) {
    const auto* w = reinterpret_cast<const uint32_t*>(a);
    if (w[0] != static_cast<uint32_t>(type) || w[1] > 2 ||
        w[18] != a + 21 * 4) {
      continue;
    }
    const bool guest = In(w[20], guest_lo, guest_hi);
    const int room = static_cast<int>(sizeof(gReport)) - len;
    const int n = std::snprintf(
        gReport + len, room,
        " fault address 0x%08x status 0x%x pc %s%08x lr %08x (g:%08x)\n"
        " r0 %08x %08x %08x %08x r4 %08x %08x %08x %08x\n"
        " r8 %08x %08x %08x %08x r12 %08x\n",
        w[2], w[3], guest ? "g:" : "", guest ? HostToOrig(w[20]) : w[20], w[19],
        HostToOrig(w[19]), w[5], w[6], w[7], w[8], w[9], w[10], w[11], w[12],
        w[13], w[14], w[15], w[16], w[17]);
    if (n > 0 && n < room) len += n;
    break;
  }
  // Raw words first: the saved registers may point into a DLL.
  for (uint32_t a = sp; a + 4 <= end && a < sp + 128; a += 16) {
    const auto* w = reinterpret_cast<const uint32_t*>(a);
    const int room = static_cast<int>(sizeof(gReport)) - len;
    const int n = a + 16 <= end
                      ? std::snprintf(gReport + len, room, " +%03x %08x %08x %08x %08x\n",
                                      a - sp, w[0], w[1], w[2], w[3])
                      : 0;
    if (n <= 0 || n >= room) break;
    len += n;
  }
  int found = 0;
  for (uint32_t a = sp; a + 4 <= end && found < 64; a += 4) {
    const uint32_t v = *reinterpret_cast<const uint32_t*>(a);
    const int room = static_cast<int>(sizeof(gReport)) - len;
    int n = 0;
    if (v != code_lo && In(v, code_lo, code_hi)) {
      n = std::snprintf(gReport + len, room, " +%03x h:%x\n", a - sp, v - code_lo);
    } else if (In(v, guest_lo, guest_hi)) {
      n = std::snprintf(gReport + len, room, " +%03x g:%08x\n", a - sp, HostToOrig(v));
    } else {
      continue;
    }
    if (n <= 0 || n >= room) break;
    len += n;
    ++found;
  }
  RDebug::Printf("%s", gReport);
  WriteFatalFile(gReport, len);
  WIDE_LIT(KCategory, GAME_TAG, "");
  RProcess().Panic(KCategory, 2);
}

}  // namespace

void WatchFaults() {
  User::SetExceptionHandler(OnFault, KExceptionFault | KExceptionInteger);
}

void WriteFatalFile(const char* text, int len) {
  RFs fs;
  if (fs.Connect() != KErrNone) return;
  RFile file;
  WIDE_LIT(KFatalPath, GAME_DIR, "fatal.txt");
  if (file.Replace(fs, KFatalPath, EFileWrite) == KErrNone) {
    file.Write(TPtrC8(reinterpret_cast<const TUint8*>(text), len));
    file.Close();
  }
  fs.Close();
}

}  // namespace ctr
