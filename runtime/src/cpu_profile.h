// cpu_profile: a 1 ms sampler that records where each thread of this process
// was preempted, weighted by the CPU time it used since the last sample.
#pragma once

namespace oot3d::profile {

// 0 off, otherwise start sampling this many seconds after launch.
void Start(int delay_s);
// Flushes and closes E:\oot3d\profile.bin. Safe to call more than once.
void Stop();

}  // namespace oot3d::profile
