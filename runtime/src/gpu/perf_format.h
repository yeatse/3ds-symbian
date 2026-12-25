// Performance counters and their HUD and perf.csv formatting. Host testable.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>

namespace oot3d::gpu {

// Normal logging times command lists and first use only. The expanded HUD
// and explicit detail mode also need the six per-draw stage times.
constexpr bool DrawTiming(int hud, int log) {
  return hud >= 2 || log >= 2;
}

#define OOT3D_PERF_COUNTERS(X)                                                \
  X(cmd_lists) X(draws) X(verts) X(compiles) X(tex_uploads)                   \
  X(tex_upload_bytes) X(tex_evictions) X(vbo_upload_bytes)                    \
  X(ebo_upload_bytes) X(vb_gap1) X(vb_gap2) X(vb_gap3) X(vb_gap4plus)         \
  X(merged_presents) X(presents_with_backlog)                                 \
  X(focus_lost_n) X(swap_long) X(cmd_cpu_us) X(cmd_us) X(other_gsp_us)        \
  X(present_us) X(present_queue_us) X(swap_us) X(wait_us) X(poll_us)          \
  X(csv_write_us) X(compile_us) X(links) X(link_us) X(link_status_us)         \
  X(reflect_us) X(first_draw_us) X(rows_93) X(prog_us)                        \
  X(uniform_us) X(tex_us) X(state_us) X(attr_us) X(draw_us)

#define OOT3D_PERF_SHARED(X)                                                  \
  X(fs_reads) X(fs_hits) X(fs_bytes) X(fs_io_us)

#define OOT3D_PERF_GAUGES(X)                                                  \
  X(total_programs) X(tex_count) X(tex_vram_bytes) X(vbo_bytes) X(ebo_bytes)  \
  X(stall_log) X(stall_lost) X(prewarmed)                                     \
  X(prewarm_ms) X(warm_used) X(unfocused) X(cull_px)

struct PerfCounters {
#define X(name) std::uint32_t name = 0;
  OOT3D_PERF_COUNTERS(X)
#undef X

  void Add(const PerfCounters& o) {
#define X(name) name += o.name;
    OOT3D_PERF_COUNTERS(X)
#undef X
  }
};

struct PerfShared {
#define X(name) std::uint32_t name = 0;
  OOT3D_PERF_SHARED(X)
#undef X
};

struct PerfGauges {
#define X(name) std::uint32_t name = 0;
  OOT3D_PERF_GAUGES(X)
#undef X
};

struct PerfWindow {
  std::uint32_t uptime_ms = 0, sec_ms = 0, frames = 0;
  bool draw_timing = true;
  // Percent of wall time, -1 when unknown.
  std::int32_t gpu_cpu_pct = -1, guest_cpu_pct = -1, dsp_cpu_pct = -1,
               total_cpu_pct = -1;
  std::uint32_t dsp_mixes = 0;
  PerfCounters counters;
  PerfShared shared;
  PerfGauges gauges;

  std::uint32_t FpsTenths() const {
    const std::uint32_t ms = sec_ms ? sec_ms : 1;
    return (std::uint64_t{frames} * 10000 + ms / 2) / ms;
  }
  std::uint32_t PerFrame(std::uint32_t total) const {
    return frames ? (total + frames / 2) / frames : 0;
  }
  std::uint32_t PerFrameMs(std::uint32_t us) const {
    return frames ? (std::uint64_t{us} + frames * 500u) / (std::uint64_t{frames} * 1000)
                  : 0;
  }
};

inline void FormatHudLines(const PerfWindow& w, int mode, char* line1,
                           std::size_t n1, char* line2, std::size_t n2) {
  line1[0] = line2[0] = '\0';
  const auto& c = w.counters;
  const unsigned fps = w.FpsTenths();
  const unsigned ms = w.PerFrame(w.sec_ms ? w.sec_ms : 1);
  if (mode == 1) {
    std::snprintf(line1, n1, "%u.%u FPS  %uMS", fps / 10, fps % 10, ms);
    return;
  }
  const unsigned verts = w.PerFrame(c.verts);
  const bool thousands = verts >= 1000;
  std::snprintf(line1, n1, "%u.%u FPS %uMS D:%u V:%u%s", fps / 10, fps % 10, ms,
                unsigned(w.PerFrame(c.draws)), thousands ? (verts + 500) / 1000 : verts,
                thousands ? "K" : "");
  const unsigned cmd = w.PerFrameMs(c.cmd_us), swap = w.PerFrameMs(c.swap_us);
  char cpu[8] = "--";
  if (w.total_cpu_pct >= 0) {
    std::snprintf(cpu, sizeof(cpu), "%d%%", int(w.total_cpu_pct));
  }
  std::snprintf(line2, n2, "CMD:%u DRW:%u TX:%u SWP:%u CPU:%s", cmd,
                unsigned(w.PerFrameMs(c.draw_us)), unsigned(w.PerFrameMs(c.tex_us)),
                swap, cpu);
}

inline const char* PerfCsvHeader() {
#define X(name) "," #name
  return "uptime_ms,sec_ms,frames,fps,draw_timing,gpu_cpu_pct,guest_cpu_pct,"
         "dsp_cpu_pct,total_cpu_pct,dsp_mixes" OOT3D_PERF_COUNTERS(X)
             OOT3D_PERF_SHARED(X) OOT3D_PERF_GAUGES(X) "\n";
#undef X
}

// Buffer that holds a row with every column at its widest.
constexpr std::size_t kPerfCsvRowMax = 832;

// Returns the length written, or 0 if the row does not fit.
inline int FormatPerfCsvRow(const PerfWindow& w, char* out, std::size_t cap) {
  const unsigned fps = w.FpsTenths();
  std::size_t n = std::snprintf(
      out, cap, "%u,%u,%u,%u.%u,%d,%d,%d,%d,%d,%u", unsigned(w.uptime_ms),
      unsigned(w.sec_ms), unsigned(w.frames), fps / 10, fps % 10, int(w.draw_timing),
      int(w.gpu_cpu_pct), int(w.guest_cpu_pct), int(w.dsp_cpu_pct),
      int(w.total_cpu_pct), unsigned(w.dsp_mixes));
  const auto put = [&](std::uint32_t value) {
    if (n < cap) n += std::snprintf(out + n, cap - n, ",%u", unsigned(value));
  };
#define X(name) put(w.counters.name);
  OOT3D_PERF_COUNTERS(X)
#undef X
#define X(name) put(w.shared.name);
  OOT3D_PERF_SHARED(X)
#undef X
#define X(name) put(w.gauges.name);
  OOT3D_PERF_GAUGES(X)
#undef X
  if (n + 1 >= cap) return 0;
  out[n++] = '\n';
  out[n] = '\0';
  return static_cast<int>(n);
}

}  // namespace oot3d::gpu
