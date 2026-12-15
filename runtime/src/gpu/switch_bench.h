// Diagnostic (switch_bench=1 or 2): GLES program switch or draw costs, run once on the GPU
// thread before the game starts.
#pragma once

namespace oot3d::gpu {

void SetSwitchBench(int mode);
bool SwitchBenchEnabled();
void RunSwitchBench();

}  // namespace oot3d::gpu
