// Route B runtime entry: load the relocated 3DS image and run its _start on
// a 256KB-aligned slot stack. Output goes to RDebug.

#include <e32debug.h>
#include <e32std.h>

#include "audio/audio_out.h"
#include "cpu_profile.h"
#include "crash_report.h"
#include "game.h"
#include "gpu/gpu.h"
#include "gpu/perf_stats.h"
#include "gpu/shader_dump.h"
#include "hle/kernel.h"
#include "hle/memory.h"
#include "hle/svc_dispatch.h"
#include "loader.h"
#include "motion.h"
#include "runtime.h"
#include "stack_tls.h"

namespace {

constexpr TInt kSlotCount = 24;  // a level runs 17 guest threads

}  // namespace

int main() {
  using namespace ctr;
  WatchFaults();
  RDebug::Printf(GAME_TAG " runtime start");
  LoaderConfig config;
  TInt err = ReadConfig(&config);
  if (err == KErrNone) {
    gpu::ConfigurePerf(config.show_fps, config.perf_log);
    gpu::ConfigureCull(config.cull_px);
    motion::Configure(config.motion_scale);
    if (config.cpu_profile > 0) profile::Start(config.cpu_profile);
    err = InitSlots(kSlotCount);
  }
  if (err == KErrNone) {
    err = InitSharedPages();
  }
  if (err == KErrNone) {
    InitMemory();
    gpu::gCollectPrograms = config.collect_programs != 0;
    // GPU startup samples guest CPU time under the kernel lock before WaitReady.
    InitKernel();
    gpu::Start();
  }
  if (err == KErrNone) {
    err = LoadImage(config);
    gpu::WaitReady();
  }
  if (err != KErrNone) {
    Fatal("startup failed", static_cast<uint32_t>(err));
  }
  SetSvcTrace(config.trace_svc);
  if (config.dump_shaders) {
    gpu::EnableShaderDump();
  }
  if (config.dump_audio > 0) {
    audio::EnableDump(config.dump_audio);
  }
  StartMainThread(gImage.entry);
}
