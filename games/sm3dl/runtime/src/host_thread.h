// Host threads of the runtime (GPU, VBlank, HID). Each gets a cleanup stack
// for SDK code that leaves, and is process-critical: a panic stops the whole
// runtime instead of leaving the guest waiting on a dead thread.
#pragma once

#include <e32std.h>

namespace sm3dl {

// Puts the calling thread in VFP11 RunFast (flush-to-zero, default NaN).
// Symbian starts threads in IEEE mode, where denormal and NaN operands trap
// to the kernel's support code; the guest sets RunFast for its own threads.
extern "C" void sm3dl_set_runfast();

void StartHostThread(const TDesC& name, TThreadFunction function, TAny* arg,
                     TInt stack_size = 0x2000,
                     TThreadPriority priority = EPriorityMore);

// Stops the runtime if a host thread has ended. The C++ runtime exits just the
// calling thread, with KErrNoMemory, when an allocation fails.
void CheckHostThreads();

}  // namespace sm3dl
