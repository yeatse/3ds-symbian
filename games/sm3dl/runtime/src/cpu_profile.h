// cpu_profile: a 1 ms sampler that records where each thread of this process
// was preempted, weighted by the CPU time it used since the last sample.
#pragma once

namespace sm3dl::profile {

// Starts sampling this many seconds from now into a fresh profile.bin.
void Start(int delay_s);
bool Running();
// Flushes and closes E:\sm3dl\profile.bin. Safe to call more than once.
void Stop();

}  // namespace sm3dl::profile
