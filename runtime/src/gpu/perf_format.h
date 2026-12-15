// Pure-C++ formatting for on-screen FPS HUD and per-second perf.csv rows.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>

namespace oot3d::gpu {

// Balance the two modes against linear drift over four CSV windows.
constexpr bool DrawTimingForWindow(int mode, std::uint32_t window) {
  const auto phase = window & 3u;
  return mode != 1 || phase == 0 || phase == 3;
}

// Orthogonal to DrawTimingForWindow (10011001): 01101001 over 8 CSV windows.
constexpr bool LongRecheckForWindow(int mode, std::uint32_t window) {
  constexpr unsigned kPattern = 0b10010110u;
  return mode == 1 && ((kPattern >> (window & 7u)) & 1u) != 0;
}

constexpr bool GroupForWindow(int policy, std::uint32_t window) {
  const auto phase = window & 3u;
  return policy == 1 || (policy == 2 && (phase == 1 || phase == 2));
}

// Same-run A/B switches (policy 2): 00110011 over 8 CSV windows, balanced
// against both patterns above.
constexpr bool AbForWindow(int policy, std::uint32_t window) {
  constexpr unsigned kPattern = 0b00110011u;
  return policy == 1 || (policy == 2 && ((kPattern >> (window & 7u)) & 1u) != 0);
}

// Detailed timing of the uniform phase (perf_log draw timing only): thread
// CPU against wall time, draws that switched program, and time inside each
// kind of glUniform call.
struct UniformSplit {
  std::uint64_t cpu_us = 0, switch_n = 0, switch_us = 0, switch_cpu_us = 0;
  std::uint64_t c_calls = 0, c_rows = 0, c_us = 0;
  std::uint64_t bone_calls = 0, bone_rows = 0, bone_us = 0;
  std::uint64_t misc_calls = 0, misc_us = 0;
  std::uint64_t draw_cpu_us = 0, draw_switch_us = 0;
  void Add(const UniformSplit& o) {
    cpu_us += o.cpu_us;
    switch_n += o.switch_n;
    switch_us += o.switch_us;
    switch_cpu_us += o.switch_cpu_us;
    c_calls += o.c_calls;
    c_rows += o.c_rows;
    c_us += o.c_us;
    bone_calls += o.bone_calls;
    bone_rows += o.bone_rows;
    bone_us += o.bone_us;
    misc_calls += o.misc_calls;
    misc_us += o.misc_us;
    draw_cpu_us += o.draw_cpu_us;
    draw_switch_us += o.draw_switch_us;
  }
};

// How each deferred eglSwapBuffers was issued.
struct SwapSplit {
  std::uint64_t idle = 0;      // swapped after the queue stayed empty
  std::uint64_t forced = 0;    // swapped because the next present arrived first
  std::uint64_t early = 0;     // idle swaps issued before the fifth list
  void Add(const SwapSplit& o) {
    idle += o.idle;
    forced += o.forced;
    early += o.early;
  }
};

struct DrawPeak {
  enum Stage { Program = 1, Uniforms, Texture, State, Attributes, Draw };
  std::uint32_t stage = 0, draw = 0, program = 0, us = 0;

  std::uint64_t Record(Stage part, std::uint32_t ordinal, std::uint32_t shader,
                       std::uint64_t start, std::uint64_t end) {
    const auto dt = end >= start ? end - start : 0;
    if (dt > us && dt <= 0xffffffffu)
      *this = {part, ordinal, shader, static_cast<std::uint32_t>(dt)};
    return dt;
  }
};

struct ListTiming {
  std::uint32_t samples = 0;
  std::uint64_t submit_us = 0, queue_us = 0, run_us = 0;

  std::uint32_t cpu_samples = 0;
  std::uint64_t list2_wall_us = 0, list2_cpu_us = 0;

  std::uint64_t stages[6] = {};
  std::uint64_t tex_bytes = 0, vbo_bytes = 0;
  std::uint64_t page_bytes = 0, periodic_bytes = 0, gap_bytes = 0;

  std::uint32_t first_n = 0, queued_in_swap = 0;
  std::uint64_t prepare = 0, queued = 0, swap_overlap = 0, callback = 0;

  void First(std::uint64_t request, std::uint64_t submit, std::uint64_t start,
             std::uint64_t swap_end, std::uint64_t callback_us) {
    if (submit < request || start < submit || swap_end < request || swap_end > start)
      return;
    ++first_n;
    prepare += submit - request;
    queued += start - submit;
    if (submit < swap_end) {
      ++queued_in_swap;
      swap_overlap += swap_end - submit;
    }
    callback += callback_us;
  }

  void Add(const ListTiming& src) {
    first_n += src.first_n;
    queued_in_swap += src.queued_in_swap;
    prepare += src.prepare;
    queued += src.queued;
    swap_overlap += src.swap_overlap;
    callback += src.callback;
    samples += src.samples;
    submit_us += src.submit_us;
    queue_us += src.queue_us;
    run_us += src.run_us;
    cpu_samples += src.cpu_samples;
    list2_wall_us += src.list2_wall_us;
    list2_cpu_us += src.list2_cpu_us;
    tex_bytes += src.tex_bytes;
    vbo_bytes += src.vbo_bytes;
    gap_bytes += src.gap_bytes;
    page_bytes += src.page_bytes;
    periodic_bytes += src.periodic_bytes;
    for (int i = 0; i < 6; ++i) stages[i] += src.stages[i];
  }
};

struct ListPrefix {
  std::uint32_t samples = 0;
  std::uint64_t first_us = 0, run_us[4] = {}, idle_us = 0;

  void Add(const ListPrefix& src) {
    samples += src.samples;
    first_us += src.first_us;
    for (unsigned i = 0; i < 4; ++i) run_us[i] += src.run_us[i];
    idle_us += src.idle_us;
  }

  // Clip work to the interval ending at submission, not execution, of list 5.
  void Record(std::uint64_t request, std::uint64_t submit,
              const std::uint64_t* starts, const std::uint64_t* ends) {
    if (submit < request || starts[0] < request) return;
    for (unsigned i = 0; i < 4; ++i) {
      if (ends[i] < starts[i] || (i && starts[i] < ends[i - 1])) return;
    }
    ++samples;
    const auto first = starts[0] < submit ? starts[0] : submit;
    first_us += first - request;
    auto remaining = submit - first;
    for (unsigned i = 0; i < 4 && starts[i] < submit; ++i) {
      const auto dt = (ends[i] < submit ? ends[i] : submit) - starts[i];
      run_us[i] += dt;
      remaining -= dt;
    }
    idle_us += remaining;
  }
};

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
  std::uint32_t draw_timing = 1;
  std::uint32_t relay_n = 0;
  std::uint64_t relay_dispatch = 0, relay_relock = 0;
  std::int32_t probe_cpu_us = -1;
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
  std::uint32_t focus_lost_n = 0, unfocused = 0;
  bool long_recheck = false;
  std::uint32_t index_scan_bytes = 0, index_cmp_bytes = 0;
  bool group_streams = false;
  std::uint32_t group_draws = 0, group_indices = 0, group_bytes = 0;
  DrawPeak peak;
  std::uint32_t long_l2_svcs = 0, long_l2_mixes = 0, long_l2_mix_us = 0;
  UniformSplit uni;
  SwapSplit swap;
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
  if (!s.draw_timing) {
    std::snprintf(line2, n2, "CMD:%u DRW:-- TX:-- SWP:%u", cmd_ms, swp_ms);
    return;
  }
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
         "guest_cpu_pct,dsp_cpu_pct,total_cpu_pct,lut_us,hash_us,"
         "vbo_upload_bytes,vbo_reuse_bytes,pre_cmd_wait_us,post_transfer_wait_us,vbo_check_bytes,"
         "csv_write_us,after_list1_us,after_list2_us,after_list3_us,after_list4_us,after_list5plus_us,"
         "vb_gap1,vb_gap2,vb_gap3,vb_gap4plus,merged_presents,present_queue_us,"
         "index_reuse,list5_samples,list5_elapsed_us,list5_by_33ms,list5_gap3_by_33ms,"
         "gap3_order,gap3_submit2,gap3_done2,gap3_transfer,gap3_transfer2,"
         "gap3_n,gap3_submit_us,gap3_queue_us,gap3_run_us,"
         "other_n,other_submit_us,other_queue_us,other_run_us,"
         "gap3_prefix_n,gap3_first_us,gap3_l1_us,gap3_l2_us,gap3_l3_us,gap3_l4_us,gap3_between_us,"
         "other_prefix_n,other_first_us,other_l1_us,other_l2_us,other_l3_us,other_l4_us,other_between_us,"
         "gap3_l2_cpu_n,gap3_l2_full_us,gap3_l2_cpu_us,"
         "other_l2_cpu_n,other_l2_full_us,other_l2_cpu_us,program_hash_hits,"
         "gap3_l2_prog_us,gap3_l2_uniform_us,gap3_l2_tex_us,"
         "gap3_l2_state_us,gap3_l2_attr_us,gap3_l2_draw_us,"
         "other_l2_prog_us,other_l2_uniform_us,other_l2_tex_us,"
         "other_l2_state_us,other_l2_attr_us,other_l2_draw_us,"
         "gap3_l2_tex_bytes,gap3_l2_vbo_bytes,other_l2_tex_bytes,"
         "other_l2_vbo_bytes,peak_check_bytes,"
         "gap3_l2_page_bytes,gap3_l2_periodic_bytes,"
         "other_l2_page_bytes,other_l2_periodic_bytes,"
         "empty_presents,gap_check_bytes,gap3_l2_gap_bytes,other_l2_gap_bytes,"
         "presents_with_backlog,deferred_commands,"
         "uniform_rows,saved_rows,pad_mask,touch_events,draw_timing,"
         "ebo_upload_bytes,ebo_reuse_bytes,probe_cpu_us,"
         "long_l2_n,long_l2_wall_us,long_l2_cpu_us,"
         "prefix_rows,range_queries,relay_n,relay_dispatch_us,relay_relock_us,"
         "gap3_first_n,gap3_prepare_us,gap3_queued_us,gap3_before_swap_end,gap3_overlap_us,gap3_callback_us,"
         "other_first_n,other_prepare_us,other_queued_us,other_before_swap_end,other_overlap_us,other_callback_us,"
         "focus_lost_n,unfocused,long_recheck,index_scan_bytes,index_cmp_bytes,"
         "group_streams,group_draws,group_indices,group_bytes,"
         "draw_peak_stage,draw_peak_at,draw_peak_program,draw_peak_us,"
         "long_l2_svcs,long_l2_mixes,long_l2_mix_us,"
         "uni_cpu_us,uni_switch_n,uni_switch_us,uni_switch_cpu_us,"
         "uni_c_calls,uni_c_rows,uni_c_us,uni_bone_calls,uni_bone_rows,uni_bone_us,"
         "uni_misc_calls,uni_misc_us,draw_cpu_us,draw_switch_us,"
         "idle_swaps,forced_swaps,early_swaps";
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
      "%llu,%u,%u,%u,%u,%u,%u,%u,%llu,%u,%llu,%d,%d,%d,%d,%llu,%llu,%u,%u,%llu,%llu,%u,%llu,%llu,%llu,%llu,%llu,%llu,%u,%u,%u,%u,%u,%llu,%u,%u,%llu,%u,%u,%u,%u,%u,%u,%u,%u,%llu,%llu,%llu,%u,%llu,%llu,%llu,"
      "%u,%llu,%llu,%llu,%llu,%llu,%llu,%u,%llu,%llu,%llu,%llu,%llu,%llu,"
      "%u,%llu,%llu,%u,%llu,%llu,%u,"
      "%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,"
      "%llu,%llu,%llu,%llu,%u,%llu,%llu,%llu,%llu,%u,%u,%llu,%llu,%u,%u,%u,%u,%u,%u,%u,%u,%u,%d,%u,%llu,%llu,%u,%u,%u,%llu,%llu,"
      "%u,%llu,%llu,%u,%llu,%llu,%u,%llu,%llu,%u,%llu,%llu,%u,%u,%u,%u,%u,"
      "%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u",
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
      static_cast<int>(s.dsp_cpu_pct), static_cast<int>(s.total_cpu_pct),
      static_cast<unsigned long long>(s.lut_us),
      static_cast<unsigned long long>(s.hash_us),
      s.vbo_upload_bytes, s.vbo_reuse_bytes,
      static_cast<unsigned long long>(s.pre_cmd_wait_us),
      static_cast<unsigned long long>(s.post_transfer_wait_us), s.vbo_check_bytes,
      static_cast<unsigned long long>(s.csv_write_us),
      static_cast<unsigned long long>(s.after_list_us[0]),
      static_cast<unsigned long long>(s.after_list_us[1]),
      static_cast<unsigned long long>(s.after_list_us[2]),
      static_cast<unsigned long long>(s.after_list_us[3]),
      static_cast<unsigned long long>(s.after_list_us[4]),
      s.vblank_gaps[0], s.vblank_gaps[1], s.vblank_gaps[2], s.vblank_gaps[3],
      s.merged_presents, static_cast<unsigned long long>(s.present_queue_us),
      s.index_reuse, s.list5_samples, static_cast<unsigned long long>(s.list5_elapsed_us),
      s.list5_by_33ms, s.list5_gap3_by_33ms,
      s.gap3_order, s.gap3_submit2, s.gap3_done2, s.gap3_transfer, s.gap3_transfer2,
      s.late5.samples, static_cast<unsigned long long>(s.late5.submit_us),
      static_cast<unsigned long long>(s.late5.queue_us),
      static_cast<unsigned long long>(s.late5.run_us),
      s.other5.samples, static_cast<unsigned long long>(s.other5.submit_us),
      static_cast<unsigned long long>(s.other5.queue_us),
      static_cast<unsigned long long>(s.other5.run_us),
      s.late_prefix.samples,
      static_cast<unsigned long long>(s.late_prefix.first_us),
      static_cast<unsigned long long>(s.late_prefix.run_us[0]),
      static_cast<unsigned long long>(s.late_prefix.run_us[1]),
      static_cast<unsigned long long>(s.late_prefix.run_us[2]),
      static_cast<unsigned long long>(s.late_prefix.run_us[3]),
      static_cast<unsigned long long>(s.late_prefix.idle_us),
      s.other_prefix.samples,
      static_cast<unsigned long long>(s.other_prefix.first_us),
      static_cast<unsigned long long>(s.other_prefix.run_us[0]),
      static_cast<unsigned long long>(s.other_prefix.run_us[1]),
      static_cast<unsigned long long>(s.other_prefix.run_us[2]),
      static_cast<unsigned long long>(s.other_prefix.run_us[3]),
      static_cast<unsigned long long>(s.other_prefix.idle_us),
      s.late5.cpu_samples,
      static_cast<unsigned long long>(s.late5.list2_wall_us),
      static_cast<unsigned long long>(s.late5.list2_cpu_us),
      s.other5.cpu_samples,
      static_cast<unsigned long long>(s.other5.list2_wall_us),
      static_cast<unsigned long long>(s.other5.list2_cpu_us), s.program_hash_hits,
      static_cast<unsigned long long>(s.late5.stages[0]),
      static_cast<unsigned long long>(s.late5.stages[1]),
      static_cast<unsigned long long>(s.late5.stages[2]),
      static_cast<unsigned long long>(s.late5.stages[3]),
      static_cast<unsigned long long>(s.late5.stages[4]),
      static_cast<unsigned long long>(s.late5.stages[5]),
      static_cast<unsigned long long>(s.other5.stages[0]),
      static_cast<unsigned long long>(s.other5.stages[1]),
      static_cast<unsigned long long>(s.other5.stages[2]),
      static_cast<unsigned long long>(s.other5.stages[3]),
      static_cast<unsigned long long>(s.other5.stages[4]),
      static_cast<unsigned long long>(s.other5.stages[5]),
      static_cast<unsigned long long>(s.late5.tex_bytes),
      static_cast<unsigned long long>(s.late5.vbo_bytes),
      static_cast<unsigned long long>(s.other5.tex_bytes),
      static_cast<unsigned long long>(s.other5.vbo_bytes), s.peak_check_bytes,
      static_cast<unsigned long long>(s.late5.page_bytes),
      static_cast<unsigned long long>(s.late5.periodic_bytes),
      static_cast<unsigned long long>(s.other5.page_bytes),
      static_cast<unsigned long long>(s.other5.periodic_bytes),
      s.empty_presents, s.gap_bytes,
      static_cast<unsigned long long>(s.late5.gap_bytes),
      static_cast<unsigned long long>(s.other5.gap_bytes),
      s.presents_with_backlog, s.deferred_commands, s.uniform_rows,
      s.saved_rows, s.pad_mask, s.touch_events, s.draw_timing,
      s.ebo_upload_bytes, s.ebo_reuse_bytes, s.probe_cpu_us,
      s.long_l2_n, static_cast<unsigned long long>(s.long_l2_wall_us),
      static_cast<unsigned long long>(s.long_l2_cpu_us),
      s.prefix_rows, s.range_queries, s.relay_n,
      static_cast<unsigned long long>(s.relay_dispatch),
      static_cast<unsigned long long>(s.relay_relock),
      s.late5.first_n, static_cast<unsigned long long>(s.late5.prepare),
      static_cast<unsigned long long>(s.late5.queued), s.late5.queued_in_swap,
      static_cast<unsigned long long>(s.late5.swap_overlap),
      static_cast<unsigned long long>(s.late5.callback),
      s.other5.first_n, static_cast<unsigned long long>(s.other5.prepare),
      static_cast<unsigned long long>(s.other5.queued), s.other5.queued_in_swap,
      static_cast<unsigned long long>(s.other5.swap_overlap),
      static_cast<unsigned long long>(s.other5.callback), s.focus_lost_n,
      s.unfocused, s.long_recheck ? 1u : 0u, s.index_scan_bytes,
      s.index_cmp_bytes, s.group_streams ? 1u : 0u, s.group_draws, s.group_indices,
      s.group_bytes, s.peak.stage, s.peak.draw, s.peak.program, s.peak.us,
      s.long_l2_svcs, s.long_l2_mixes, s.long_l2_mix_us);
  if (n < 0) {
    return 0;
  }
  if (static_cast<std::size_t>(n) >= cap) return static_cast<int>(cap) - 1;
  const auto& u = s.uni;
  using ull = unsigned long long;
  const int m = std::snprintf(
      out + n, cap - n, ",%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu\n",
      ull(u.cpu_us), ull(u.switch_n), ull(u.switch_us), ull(u.switch_cpu_us), ull(u.c_calls),
      ull(u.c_rows), ull(u.c_us), ull(u.bone_calls), ull(u.bone_rows), ull(u.bone_us),
      ull(u.misc_calls), ull(u.misc_us), ull(u.draw_cpu_us), ull(u.draw_switch_us),
      ull(s.swap.idle), ull(s.swap.forced), ull(s.swap.early));
  if (m < 0) return 0;
  const int total = n + m;
  return static_cast<std::size_t>(total) < cap ? total : static_cast<int>(cap) - 1;
}

}  // namespace oot3d::gpu
