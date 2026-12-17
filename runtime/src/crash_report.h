// Crash reports in E:\oot3d\fatal.txt, the file Fatal() also writes.
#pragma once

namespace oot3d {

// Call first in every thread. A CPU fault then writes the thread, the
// exception type and the code addresses found on its stack, and ends the
// process: the threads are process-critical, so it would end anyway.
void WatchFaults();

// Replaces E:\oot3d\fatal.txt with `len` bytes of `text`.
void WriteFatalFile(const char* text, int len);

}  // namespace oot3d
