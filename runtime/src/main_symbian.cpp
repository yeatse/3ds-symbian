// Route B runtime entry: load the relocated 3DS image and run its _start on
// a 256KB-aligned slot stack. M2 is headless; output goes to RDebug.

#include <e32debug.h>
#include <e32std.h>

#include "audio/audio_out.h"
#include "gpu/dirty_pages.h"
#include "gpu/gpu.h"
#include "gpu/switch_bench.h"
#include "gpu/trace.h"
#include "gpu/perf_stats.h"
#include "gpu/renderer.h"
#include "gpu/shader_dump.h"
#include "hle/kernel.h"
#include "hle/memory.h"
#include "hle/svc_dispatch.h"
#include "cpu_profile.h"
#include "engine_hooks.h"
#include "loader.h"
#include "runtime.h"
#include "stack_tls.h"

namespace {

constexpr TInt kSlotCount = 16;

}  // namespace

int main() {
  using namespace oot3d;
  RDebug::Printf("OOT3D runtime start");
  LoaderConfig config;
  TInt err = ReadConfig(&config);
  if (err == KErrNone) {
    gpu::SetTopHalfScale(config.aa_2x == 0);
    gpu::gCacheMode = config.cache_mode;
    gpu::SetIndexCache(config.index_cache == 2);
    gpu::SetVertexCache(config.vertex_cache != 0);
    gpu::SetStreamPolicy(config.packed_streams);
    if (config.gpu_bench > 0) {
      gpu::trace::threshold = config.gpu_bench;
      gpu::trace::legacy = config.gpu_bench_legacy;
      config.perf_log = 2;
      if (config.gpu_bench_legacy == 0 && config.group_streams == -1)
        config.group_streams = 2;
    }
    if (config.group_streams > 0) config.perf_log = 2;
    if (config.cmd_stats) gpu::EnableCmdStats(config.cmd_stats);
    gpu::SetSwitchBench(config.switch_bench);
    engine::Configure(config.engine_hle);
    if (config.dump_list > 0) gpu::EnableListDump(config.dump_list, config.dump_after);
    gpu::ConfigurePerf(config.show_fps, config.perf_log, config.group_streams);
    // Before gpu::Start so InitRenderer can record driver strings.
    profile::Start(config.cpu_profile);
    err = InitSlots(kSlotCount);
  }
  if (err == KErrNone) {
    err = InitSharedPages();
  }
  if (err == KErrNone) {
    InitMemory();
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
