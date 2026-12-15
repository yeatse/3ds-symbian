// Quantitative performance counters, HUD text updates, and optional CSV logger.
#pragma once

#include <cstddef>
#include <cstdint>

#include "gpu/perf_format.h"

namespace oot3d::gpu {

extern bool gPerfEnabled;
extern bool gPerfDetailed;
extern bool gDrawTiming;
extern int gPerfHudMode;

extern bool gGroupStreams;
void ConfigurePerf(int show_fps, int perf_log, int group_streams);

inline bool PerfEnabled() { return gPerfEnabled; }
inline bool PerfDetailed() { return gPerfDetailed; }
inline bool PerfDrawTiming() { return gDrawTiming; }
inline int PerfHudMode() { return gPerfHudMode; }

std::int64_t PerfGpuCpuUs();
// Zero until the perf window clock starts.
std::int64_t PerfStartUs();
std::uint64_t PerfNowUs();
std::int32_t PerfProbeCpuUs();
struct BackgroundCounts {
  std::uint32_t svcs, mixes, mix_us;
};
BackgroundCounts PerfBackgroundCounts();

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
  std::uint64_t lut_us = 0;  // Included in tex_us.
  std::uint64_t hash_us = 0;  // Included in tex_us.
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
  std::uint32_t vbo_check_bytes = 0;
  std::uint32_t vbo_upload_bytes = 0;
  std::uint32_t vbo_reuse_bytes = 0;
  std::uint64_t pre_cmd_wait_us = 0;
  std::uint64_t post_transfer_wait_us = 0;
  std::uint64_t csv_write_us = 0;
  std::uint64_t after_list_us[5] = {};
  std::uint32_t vblank_gaps[4] = {};
  std::uint32_t merged_presents = 0;
  std::uint64_t present_queue_us = 0;
  std::uint32_t index_reuse = 0;
  std::uint32_t ebo_upload_bytes = 0, ebo_reuse_bytes = 0;
  std::uint32_t program_hash_hits = 0;
  std::uint32_t peak_check_bytes = 0;
  std::uint32_t empty_presents = 0, gap_bytes = 0;
  std::uint32_t presents_with_backlog = 0, deferred_commands = 0;
  std::uint32_t prefix_rows = 0, range_queries = 0;
  std::uint32_t long_l2_n = 0;
  std::uint64_t long_l2_wall_us = 0, long_l2_cpu_us = 0;
  std::uint32_t uniform_rows = 0, saved_rows = 0;
  std::uint32_t pad_mask = 0, touch_events = 0;
  std::uint32_t page_bytes = 0, periodic_bytes = 0;
  std::uint32_t list5_samples = 0;
  std::uint64_t list5_elapsed_us = 0;
  std::uint32_t list5_by_33ms = 0;
  std::uint32_t list5_gap3_by_33ms = 0;
  std::uint32_t gap3_order = 0;
  std::uint32_t gap3_submit2 = 0;
  std::uint32_t gap3_done2 = 0;
  std::uint32_t gap3_transfer = 0;
  std::uint32_t gap3_transfer2 = 0;
  ListTiming late5, other5;
  ListPrefix late_prefix, other_prefix;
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
  std::uint32_t focus_lost_n = 0, unfocused = 0;
  std::uint32_t index_scan_bytes = 0, index_cmp_bytes = 0;
  std::uint32_t group_draws = 0, group_indices = 0, group_bytes = 0;
  DrawPeak peak;
  std::uint32_t long_l2_svcs = 0, long_l2_mixes = 0, long_l2_mix_us = 0;
  UniformSplit uni;
  SwapSplit swap;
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
