// Loads code.bin into one local code chunk, applies oot3d.reloc and
// oot3d.patch, and builds the trampoline area behind the image (SPEC 2.1).
#pragma once

#include <e32std.h>

namespace oot3d {

struct LoaderConfig {
  TInt dummy_pad_mb = 0;  // SPEC section 3: shift B_code between runs
  TInt trace_svc = 0;     // log this many SVCs (except GetSystemTick)
  TInt dump_shaders = 0;  // write generated GLSL under the game directory
  TInt dump_audio = 0;    // seconds of final mix to write to E:\oot3d\audio.raw
  TInt aa_2x = 0;         // 1 keeps 480x400 2x AA top FBO; 0 renders native 240x400
  TInt cache_mode = 1;  // 0 full checks, 1 track flushes, 2 audit.
  TInt index_cache = 2;  // 2 static element buffers, otherwise scan.
  TInt vertex_cache = 1;  // Reuse byte-identical vertex buffers across frames.
  TInt show_fps = 0;      // 0=off, 1=FPS+ms, 2=2-line breakdown HUD
  TInt perf_log = 0;      // 1=ABBA draw timing, 2=full timing CSV to E:\oot3d\perf.csv
};

TInt ReadConfig(LoaderConfig* config);

TInt LoadImage(const LoaderConfig& config);

}  // namespace oot3d
