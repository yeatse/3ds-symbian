// Host threads of the runtime (GPU, VBlank, HID). Each gets a cleanup stack
// for SDK code that leaves, and is process-critical: a panic stops the whole
// runtime instead of leaving the guest waiting on a dead thread.
#pragma once

#include <e32std.h>

namespace oot3d {

void StartHostThread(const TDesC& name, TThreadFunction function, TAny* arg,
                     TInt stack_size = 0x2000,
                     TThreadPriority priority = EPriorityMore);

}  // namespace oot3d
