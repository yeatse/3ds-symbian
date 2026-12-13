// Pure-C++ formatting for on-screen FPS HUD and per-second perf.csv rows.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>

namespace oot3d::gpu {

struct PerfWindowSummary {
  std::uint32_t sec_ms = 0;
  std::uint32_t uptime_ms = 0;
  std::uint32_t frames = 0;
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
  std::uint32_t svcs = 0;
  std::uint32_t tick_svcs = 0;
  std::uint32_t ipc_svcs = 0;
  std::uint32_t wait_svcs = 0;
  std::uint32_t fs_reads = 0;
  std::uint32_t fs_hits = 0;
  std::uint32_t fs_bytes = 0;
  std::uint64_t fs_io_us = 0;
  std::uint32_t dsp_mixes = 0;
  std::uint64_t dsp_mix_us = 0;
  std::int32_t gpu_cpu_pct = -1;
  std::int32_t guest_cpu_pct = -1;
  std::int32_t dsp_cpu_pct = -1;
  std::int32_t total_cpu_pct = -1;
};

inline void FormatHudLines(const PerfWindowSummary& s, int mode, char* line1,
                           std::size_t n1, char* line2, std::size_t n2) {
  if (n1 > 0) line1[0] = '\0';
  if (n2 > 0) line2[0] = '\0';
  if (mode <= 0 || n1 == 0) {
    return;
  }
  const std::uint32_t sec_ms = s.sec_ms ? s.sec_ms : 1;
  const std::uint32_t fps_tenths = static_cast<std::uint32_t>(
      (static_cast<std::uint64_t>(s.frames) * 10000ULL + sec_ms / 2) / sec_ms);
  const std::uint32_t frame_ms =
      s.frames ? (sec_ms + s.frames / 2) / s.frames : 0;
  if (mode == 1) {
    std::snprintf(line1, n1, "%u.%u FPS  %uMS", fps_tenths / 10,
                  fps_tenths % 10, frame_ms);
    return;
  }
  const std::uint32_t dpf = s.frames ? (s.draws + s.frames / 2) / s.frames : 0;
  const std::uint32_t vpf = s.frames ? (s.verts + s.frames / 2) / s.frames : 0;
  if (vpf >= 1000) {
    std::snprintf(line1, n1, "%u.%u FPS %uMS D:%u V:%uK", fps_tenths / 10,
                  fps_tenths % 10, frame_ms, dpf, (vpf + 500) / 1000);
  } else {
    std::snprintf(line1, n1, "%u.%u FPS %uMS D:%u V:%u", fps_tenths / 10,
                  fps_tenths % 10, frame_ms, dpf, vpf);
  }
  if (n2 == 0) {
    return;
  }
  const auto per_frame_ms = [&](std::uint64_t us) -> std::uint32_t {
    return s.frames
               ? static_cast<std::uint32_t>((us + s.frames * 500ULL) /
                                            (static_cast<std::uint64_t>(s.frames) *
                                             1000ULL))
               : 0;
  };
  const std::uint32_t cmd_ms = per_frame_ms(s.cmd_us);
  const std::uint32_t drw_ms = per_frame_ms(s.draw_us);
  const std::uint32_t tx_ms = per_frame_ms(s.tex_us);
  const std::uint32_t swp_ms = per_frame_ms(s.swap_us);
  if (s.total_cpu_pct >= 0) {
    std::snprintf(line2, n2, "CMD:%u DRW:%u TX:%u SWP:%u CPU:%d%%", cmd_ms,
                  drw_ms, tx_ms, swp_ms, static_cast<int>(s.total_cpu_pct));
  } else {
    std::snprintf(line2, n2, "CMD:%u DRW:%u TX:%u SWP:%u CPU:--", cmd_ms,
                  drw_ms, tx_ms, swp_ms);
  }
}

inline const char* PerfCsvHeader() {
  return "uptime_ms,sec_ms,frames,fps,cmd_lists,cmd_bytes,draws,"
         "skipped_bottom,gs_draws,verts,vbuf_bytes,skin_draws,skin_verts,"
         "fog_draws,blend_draws,prog_switches,compiles,total_programs,"
         "tex_binds,tex_hashes,tex_hash_bytes,tex_uploads,tex_upload_bytes,"
         "tex_evictions,tex_count,tex_vram_kb,cmd_us,other_gsp_us,prog_us,"
         "compile_us,uniform_us,tex_us,state_us,attr_us,draw_us,present_us,"
         "swap_us,wait_us,poll_us,svcs,tick_svcs,ipc_svcs,wait_svcs,fs_reads,"
         "fs_hits,fs_bytes,fs_io_us,dsp_mixes,dsp_mix_us,gpu_cpu_pct,"
         "guest_cpu_pct,dsp_cpu_pct,total_cpu_pct";
}

inline int FormatPerfCsvRow(const PerfWindowSummary& s, char* out,
                            std::size_t cap) {
  const std::uint32_t sec_ms = s.sec_ms ? s.sec_ms : 1;
  const std::uint32_t fps_tenths = static_cast<std::uint32_t>(
      (static_cast<std::uint64_t>(s.frames) * 10000ULL + sec_ms / 2) / sec_ms);
  const int n = std::snprintf(
      out, cap,
      "%u,%u,%u,%u.%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,"
      "%u,%u,%u,%u,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,"
      "%llu,%u,%u,%u,%u,%u,%u,%u,%llu,%u,%llu,%d,%d,%d,%d\n",
      s.uptime_ms, s.sec_ms, s.frames, fps_tenths / 10, fps_tenths % 10,
      s.cmd_lists, s.cmd_bytes, s.draws, s.skipped_bottom, s.gs_draws, s.verts,
      s.vbuf_bytes, s.skin_draws, s.skin_verts, s.fog_draws, s.blend_draws,
      s.prog_switches, s.compiles, s.total_programs, s.tex_binds, s.tex_hashes,
      s.tex_hash_bytes, s.tex_uploads, s.tex_upload_bytes, s.tex_evictions,
      s.tex_count, s.tex_vram_bytes / 1024u,
      static_cast<unsigned long long>(s.cmd_us),
      static_cast<unsigned long long>(s.other_gsp_us),
      static_cast<unsigned long long>(s.prog_us),
      static_cast<unsigned long long>(s.compile_us),
      static_cast<unsigned long long>(s.uniform_us),
      static_cast<unsigned long long>(s.tex_us),
      static_cast<unsigned long long>(s.state_us),
      static_cast<unsigned long long>(s.attr_us),
      static_cast<unsigned long long>(s.draw_us),
      static_cast<unsigned long long>(s.present_us),
      static_cast<unsigned long long>(s.swap_us),
      static_cast<unsigned long long>(s.wait_us),
      static_cast<unsigned long long>(s.poll_us), s.svcs, s.tick_svcs,
      s.ipc_svcs, s.wait_svcs, s.fs_reads, s.fs_hits, s.fs_bytes,
      static_cast<unsigned long long>(s.fs_io_us), s.dsp_mixes,
      static_cast<unsigned long long>(s.dsp_mix_us),
      static_cast<int>(s.gpu_cpu_pct), static_cast<int>(s.guest_cpu_pct),
      static_cast<int>(s.dsp_cpu_pct), static_cast<int>(s.total_cpu_pct));
  if (n < 0) {
    return 0;
  }
  return static_cast<std::size_t>(n) < cap ? n : static_cast<int>(cap) - 1;
}

}  // namespace oot3d::gpu
