// Quantitative performance counters, HUD text updates, and optional CSV logger.
#pragma once

#include <cstddef>
#include <cstdint>

#include "gpu/perf_format.h"

namespace oot3d::gpu {

extern bool gPerfEnabled;
extern bool gPerfDetailed;
extern int gPerfHudMode;

void ConfigurePerf(int show_fps, int perf_log);

inline bool PerfEnabled() { return gPerfEnabled; }
inline bool PerfDetailed() { return gPerfDetailed; }
inline int PerfHudMode() { return gPerfHudMode; }

std::uint64_t PerfNowUs();

// Owned exclusively by GpuThread (zero atomics needed for per-draw counters).
struct PerfFrameAccum {
  std::uint64_t cmd_us = 0;
  std::uint64_t other_gsp_us = 0;
  std::uint64_t present_us = 0;
  std::uint64_t swap_us = 0;
  std::uint64_t wait_us = 0;
  std::uint64_t poll_us = 0;
  std::uint64_t prog_us = 0;
  std::uint64_t compile_us = 0;
  std::uint64_t uniform_us = 0;
  std::uint64_t tex_us = 0;
  std::uint64_t state_us = 0;
  std::uint64_t attr_us = 0;
  std::uint64_t draw_us = 0;

  std::uint32_t cmd_lists = 0;
  std::uint32_t cmd_bytes = 0;
  std::uint32_t draws = 0;
  std::uint32_t skipped_bottom = 0;
  std::uint32_t gs_draws = 0;
  std::uint32_t verts = 0;
  std::uint32_t vbuf_bytes = 0;
  std::uint32_t skin_draws = 0;
  std::uint32_t skin_verts = 0;
  std::uint32_t fog_draws = 0;
  std::uint32_t blend_draws = 0;
  std::uint32_t prog_switches = 0;
  std::uint32_t compiles = 0;
  std::uint32_t total_programs = 0;
  std::uint32_t tex_binds = 0;
  std::uint32_t tex_hashes = 0;
  std::uint32_t tex_hash_bytes = 0;
  std::uint32_t tex_uploads = 0;
  std::uint32_t tex_upload_bytes = 0;
  std::uint32_t tex_evictions = 0;
  std::uint32_t tex_count = 0;
  std::uint32_t tex_vram_bytes = 0;
};

PerfFrameAccum& PerfAccum();

// Cross-thread relaxed-atomic recorders (called only when PerfEnabled()).
void PerfRecordSvc(std::uint32_t number);
void PerfRecordFsRead(std::uint32_t bytes, bool hit, std::uint32_t io_us);
void PerfRecordDspMix(std::uint32_t us);
void PerfSetDspCpuUs(std::int64_t cpu_us);

// GpuThread lifecycle hooks.
void PerfInitOnGpuThread();
void PerfClose();
void PerfOnFrameEnd(char* hud_line1, std::size_t n1, char* hud_line2,
                    std::size_t n2);

}  // namespace oot3d::gpu
