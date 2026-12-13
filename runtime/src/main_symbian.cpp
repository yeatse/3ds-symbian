// Route B runtime entry: load the relocated 3DS image and run its _start on
// a 256KB-aligned slot stack. M2 is headless; output goes to RDebug.

#include <e32debug.h>
#include <e32std.h>

#include "audio/audio_out.h"
#include "gpu/dirty_pages.h"
#include "gpu/gpu.h"
#include "gpu/perf_stats.h"
#include "gpu/renderer.h"
#include "gpu/shader_dump.h"
#include "hle/kernel.h"
#include "hle/memory.h"
#include "hle/svc_dispatch.h"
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
    gpu::ConfigurePerf(config.show_fps, config.perf_log);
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
