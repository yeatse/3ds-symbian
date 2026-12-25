// Loads code.bin into one local code chunk, applies <game>.reloc and
// <game>.patch, and builds the trampoline area behind the image.
#pragma once

#include <e32std.h>

namespace ctr {

// config.ini keys (docs/development.md). All default to off.
struct LoaderConfig {
  TInt dummy_pad_mb = 0;  // shift B_code between relocation regression runs
  TInt trace_svc = 0;     // log this many SVCs (except GetSystemTick)
  TInt collect_programs = 0;  // desktop only: see gCollectPrograms
  TInt dump_shaders = 0;  // write generated GLSL to E:\<game>\shaders
  TInt dump_audio = 0;    // seconds of final mix to write to E:\<game>\audio.raw
  TInt show_fps = 0;      // 1 FPS and frame time, 2 adds a breakdown line
  TInt perf_log = 0;      // E:\<game>\perf.csv; 2 adds per-draw timing
  TInt cpu_profile = 0;   // sample thread PCs from this many seconds on
  TInt cull_px = 0;       // also skip draws whose box covers fewer top-screen pixels
  TInt motion_scale = 0;  // tilt aiming sensitivity in percent; 0 is 100
};

TInt ReadConfig(LoaderConfig* config);

TInt LoadImage(const LoaderConfig& config);

}  // namespace ctr
