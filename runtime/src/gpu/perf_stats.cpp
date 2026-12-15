#include "gpu/perf_stats.h"

#include <atomic>
#include <cstdio>
#include <cstring>

#include <e32debug.h>
#include <e32std.h>
#include <f32file.h>

#include "cpu_profile.h"
#include "gpu/gpu.h"
#include "gpu/dirty_pages.h"
#include "hle/kernel.h"

namespace oot3d::gpu {

bool gPerfEnabled = false;
bool gPerfDetailed = false;
bool gDrawTiming = false;
bool gGroupStreams = false;
int gPerfHudMode = 0;

namespace {

int gPerfLogMode = 0;
int gGroupPolicy = 0;
uint32_t gTimingWindow = 0;
bool gHudFullyTimed = true;
PerfFrameAccum gAccum;

std::atomic<uint32_t> gSvcs{0};
std::atomic<uint32_t> gTickSvcs{0};
std::atomic<uint32_t> gIpcSvcs{0};
std::atomic<uint32_t> gWaitSvcs{0};
std::atomic<uint32_t> gFsReads{0};
std::atomic<uint32_t> gFsHits{0};
std::atomic<uint32_t> gFsBytes{0};
std::atomic<uint32_t> gFsIoUs{0};
std::atomic<uint32_t> gDspMixes{0};
std::atomic<uint32_t> gDspMixUs{0};
std::atomic<int64_t> gDspCpuUs{-1};

RFs gPerfFs;
RFile gPerfFile;
bool gPerfFileOpen = false;

int64_t gStartUs = 0;
int64_t gHudWindowUs = 0;
int64_t gCsvWindowUs = 0;
uint32_t gHudFrames = 0;
PerfFrameAccum gHudSnapshot{};
int64_t gPrevHudGpuCpuUs = -1;
int64_t gPrevHudGuestCpuUs = -1;
int64_t gPrevHudDspCpuUs = -1;

// Per-second CSV totals track their own baseline so HUD (0.5s) and CSV (1s)
// windows stay independent.
uint32_t gCsvFrames = 0;
PerfFrameAccum gCsvAccum{};
int64_t gPrevCsvGpuCpuUs = -1;
int64_t gPrevCsvGuestCpuUs = -1;
int64_t gPrevCsvDspCpuUs = -1;
uint32_t gPrevCsvSvcs = 0;
uint32_t gPrevCsvTickSvcs = 0;
uint32_t gPrevCsvIpcSvcs = 0;
uint32_t gPrevCsvWaitSvcs = 0;
uint32_t gPrevCsvFsReads = 0;
uint32_t gPrevCsvFsHits = 0;
uint32_t gPrevCsvFsBytes = 0;
uint32_t gPrevCsvFsIoUs = 0;
uint32_t gPrevCsvDspMixes = 0;
uint32_t gPrevCsvDspMixUs = 0;

int64_t CurrentGpuCpuUs() {
  TTimeIntervalMicroSeconds cpu;
  if (RThread().GetCpuTime(cpu) != KErrNone || cpu.Int64() < 0) {
    return -1;
  }
  return cpu.Int64();
}

// Fixed dependent arithmetic, once per CSV window, outside command timing.
int32_t ProbeCpuUs() {
  const auto start = CurrentGpuCpuUs();
  if (start < 0) return -1;
  uint32_t x = 0x3715u;
  for (unsigned i = 0; i < 32768; ++i) {
    x = (x ^ (x >> 13)) * 0x9e3779b9u + i;
    __asm__ volatile("" : "+r"(x));
  }
  const auto end = CurrentGpuCpuUs();
  return end > start ? static_cast<int32_t>(end - start) : -1;
}

int32_t DeltaPct(int64_t cur, int64_t* prev, uint64_t wall_us) {
  if (cur < 0 || !wall_us) {
    *prev = cur;
    return -1;
  }
  const int64_t p = *prev;
  *prev = cur;
  if (p < 0 || cur < p) {
    return -1;
  }
  const uint64_t pct =
      (static_cast<uint64_t>(cur - p) * 100ULL + wall_us / 2) / wall_us;
  return pct > 100 ? 100 : static_cast<int32_t>(pct);
}

void AddAccum(PerfFrameAccum& dst, const PerfFrameAccum& src) {
  dst.cmd_us += src.cmd_us;
  dst.other_gsp_us += src.other_gsp_us;
  dst.present_us += src.present_us;
  dst.swap_us += src.swap_us;
  dst.wait_us += src.wait_us;
  dst.poll_us += src.poll_us;
  dst.prog_us += src.prog_us;
  dst.compile_us += src.compile_us;
  dst.uniform_us += src.uniform_us;
  dst.tex_us += src.tex_us;
  dst.lut_us += src.lut_us;
  dst.hash_us += src.hash_us;
  dst.state_us += src.state_us;
  dst.attr_us += src.attr_us;
  dst.draw_us += src.draw_us;
  dst.cmd_lists += src.cmd_lists;
  dst.cmd_bytes += src.cmd_bytes;
  dst.draws += src.draws;
  dst.skipped_bottom += src.skipped_bottom;
  dst.gs_draws += src.gs_draws;
  dst.verts += src.verts;
  dst.vbuf_bytes += src.vbuf_bytes;
  dst.vbo_upload_bytes += src.vbo_upload_bytes;
  dst.vbo_check_bytes += src.vbo_check_bytes;
  dst.vbo_reuse_bytes += src.vbo_reuse_bytes;
  dst.pre_cmd_wait_us += src.pre_cmd_wait_us;
  for (int i = 0; i < 4; ++i) dst.vblank_gaps[i] += src.vblank_gaps[i];
  dst.merged_presents += src.merged_presents;
  dst.present_queue_us += src.present_queue_us;
  dst.index_reuse += src.index_reuse;
  dst.ebo_upload_bytes += src.ebo_upload_bytes;
  dst.ebo_reuse_bytes += src.ebo_reuse_bytes;
  dst.program_hash_hits += src.program_hash_hits;
  dst.empty_presents += src.empty_presents;
  dst.presents_with_backlog += src.presents_with_backlog;
  dst.deferred_commands += src.deferred_commands;
  dst.uniform_rows += src.uniform_rows;
  dst.saved_rows += src.saved_rows;
  dst.long_l2_n += src.long_l2_n;
  dst.prefix_rows += src.prefix_rows;
  dst.range_queries += src.range_queries;
  dst.long_l2_wall_us += src.long_l2_wall_us;
  dst.long_l2_cpu_us += src.long_l2_cpu_us;
  dst.pad_mask |= src.pad_mask;
  dst.touch_events += src.touch_events;
  dst.gap_bytes += src.gap_bytes;
  const auto checked = src.tex_hash_bytes + src.vbo_check_bytes;
  if (checked > dst.peak_check_bytes) dst.peak_check_bytes = checked;
  dst.list5_samples += src.list5_samples;
  dst.list5_elapsed_us += src.list5_elapsed_us;
  dst.list5_by_33ms += src.list5_by_33ms;
  dst.list5_gap3_by_33ms += src.list5_gap3_by_33ms;
  dst.gap3_order += src.gap3_order;
  dst.gap3_submit2 += src.gap3_submit2;
  dst.gap3_done2 += src.gap3_done2;
  dst.gap3_transfer += src.gap3_transfer;
  dst.late5.Add(src.late5);
  dst.other5.Add(src.other5);
  dst.late_prefix.Add(src.late_prefix);
  dst.other_prefix.Add(src.other_prefix);
  dst.gap3_transfer2 += src.gap3_transfer2;
  dst.csv_write_us += src.csv_write_us;
  for (int i = 0; i < 5; ++i) dst.after_list_us[i] += src.after_list_us[i];
  dst.post_transfer_wait_us += src.post_transfer_wait_us;
  dst.skin_draws += src.skin_draws;
  dst.skin_verts += src.skin_verts;
  dst.fog_draws += src.fog_draws;
  dst.blend_draws += src.blend_draws;
  dst.prog_switches += src.prog_switches;
  dst.compiles += src.compiles;
  dst.total_programs = src.total_programs;
  dst.tex_binds += src.tex_binds;
  dst.tex_hashes += src.tex_hashes;
  dst.tex_hash_bytes += src.tex_hash_bytes;
  dst.tex_uploads += src.tex_uploads;
  dst.tex_upload_bytes += src.tex_upload_bytes;
  dst.tex_evictions += src.tex_evictions;
  dst.tex_count = src.tex_count;
  dst.tex_vram_bytes = src.tex_vram_bytes;
  dst.focus_lost_n += src.focus_lost_n;
  dst.unfocused = src.unfocused;
  dst.index_scan_bytes += src.index_scan_bytes;
  dst.index_cmp_bytes += src.index_cmp_bytes;
  dst.group_draws += src.group_draws;
  dst.group_indices += src.group_indices;
  dst.group_bytes += src.group_bytes;
  if (src.peak.us > dst.peak.us) dst.peak = src.peak;
  dst.long_l2_svcs += src.long_l2_svcs;
  dst.long_l2_mixes += src.long_l2_mixes;
  dst.long_l2_mix_us += src.long_l2_mix_us;
  dst.uni.Add(src.uni);
  dst.swap.Add(src.swap);
}

void FillGpuAndCpuFields(PerfWindowSummary& out, const PerfFrameAccum& a,
                         uint32_t frames, uint64_t elapsed_us, int64_t gpu_cpu,
                         int64_t guest_cpu, int64_t dsp_cpu,
                         int64_t* prev_gpu_cpu, int64_t* prev_guest_cpu,
                         int64_t* prev_dsp_cpu) {
  out.sec_ms = static_cast<uint32_t>(elapsed_us / 1000ULL);
  if (!out.sec_ms) out.sec_ms = 1;
  out.frames = frames;
  out.cmd_lists = a.cmd_lists;
  out.cmd_bytes = a.cmd_bytes;
  out.draws = a.draws;
  out.skipped_bottom = a.skipped_bottom;
  out.gs_draws = a.gs_draws;
  out.verts = a.verts;
  out.vbuf_bytes = a.vbuf_bytes;
  out.vbo_upload_bytes = a.vbo_upload_bytes;
  out.vbo_check_bytes = a.vbo_check_bytes;
  out.vbo_reuse_bytes = a.vbo_reuse_bytes;
  out.pre_cmd_wait_us = a.pre_cmd_wait_us;
  for (int i = 0; i < 4; ++i) out.vblank_gaps[i] = a.vblank_gaps[i];
  out.merged_presents = a.merged_presents;
  out.present_queue_us = a.present_queue_us;
  out.index_reuse = a.index_reuse;
  out.ebo_upload_bytes = a.ebo_upload_bytes;
  out.ebo_reuse_bytes = a.ebo_reuse_bytes;
  out.program_hash_hits = a.program_hash_hits;
  out.peak_check_bytes = a.peak_check_bytes;
  out.empty_presents = a.empty_presents;
  out.presents_with_backlog = a.presents_with_backlog;
  out.deferred_commands = a.deferred_commands;
  out.uniform_rows = a.uniform_rows;
  out.saved_rows = a.saved_rows;
  out.long_l2_n = a.long_l2_n;
  out.prefix_rows = a.prefix_rows;
  out.range_queries = a.range_queries;
  out.long_l2_wall_us = a.long_l2_wall_us;
  out.long_l2_cpu_us = a.long_l2_cpu_us;
  out.pad_mask = a.pad_mask;
  out.touch_events = a.touch_events;
  out.gap_bytes = a.gap_bytes;
  out.list5_samples = a.list5_samples;
  out.list5_elapsed_us = a.list5_elapsed_us;
  out.list5_by_33ms = a.list5_by_33ms;
  out.list5_gap3_by_33ms = a.list5_gap3_by_33ms;
  out.gap3_order = a.gap3_order;
  out.gap3_submit2 = a.gap3_submit2;
  out.gap3_done2 = a.gap3_done2;
  out.gap3_transfer = a.gap3_transfer;
  out.late5 = a.late5;
  out.other5 = a.other5;
  out.late_prefix = a.late_prefix;
  out.other_prefix = a.other_prefix;
  out.gap3_transfer2 = a.gap3_transfer2;
  out.csv_write_us = a.csv_write_us;
  for (int i = 0; i < 5; ++i) out.after_list_us[i] = a.after_list_us[i];
  out.post_transfer_wait_us = a.post_transfer_wait_us;
  out.skin_draws = a.skin_draws;
  out.skin_verts = a.skin_verts;
  out.fog_draws = a.fog_draws;
  out.blend_draws = a.blend_draws;
  out.prog_switches = a.prog_switches;
  out.compiles = a.compiles;
  out.total_programs = a.total_programs;
  out.tex_binds = a.tex_binds;
  out.tex_hashes = a.tex_hashes;
  out.tex_hash_bytes = a.tex_hash_bytes;
  out.tex_uploads = a.tex_uploads;
  out.tex_upload_bytes = a.tex_upload_bytes;
  out.tex_evictions = a.tex_evictions;
  out.tex_count = a.tex_count;
  out.tex_vram_bytes = a.tex_vram_bytes;
  out.focus_lost_n = a.focus_lost_n;
  out.unfocused = a.unfocused;
  out.index_scan_bytes = a.index_scan_bytes;
  out.index_cmp_bytes = a.index_cmp_bytes;
  out.group_streams = gGroupStreams;
  out.group_draws = a.group_draws;
  out.group_indices = a.group_indices;
  out.group_bytes = a.group_bytes;
  out.peak = a.peak;
  out.long_l2_svcs = a.long_l2_svcs;
  out.long_l2_mixes = a.long_l2_mixes;
  out.long_l2_mix_us = a.long_l2_mix_us;
  out.uni = a.uni;
  out.swap = a.swap;
  out.cmd_us = a.cmd_us;
  out.other_gsp_us = a.other_gsp_us;
  out.present_us = a.present_us;
  out.swap_us = a.swap_us;
  out.wait_us = a.wait_us;
  out.poll_us = a.poll_us;
  out.prog_us = a.prog_us;
  out.compile_us = a.compile_us;
  out.uniform_us = a.uniform_us;
  out.tex_us = a.tex_us;
  out.lut_us = a.lut_us;
  out.hash_us = a.hash_us;
  out.state_us = a.state_us;
  out.attr_us = a.attr_us;
  out.draw_us = a.draw_us;
  out.gpu_cpu_pct = DeltaPct(gpu_cpu, prev_gpu_cpu, elapsed_us);
  out.guest_cpu_pct = DeltaPct(guest_cpu, prev_guest_cpu, elapsed_us);
  out.dsp_cpu_pct = DeltaPct(dsp_cpu, prev_dsp_cpu, elapsed_us);
  if (out.gpu_cpu_pct >= 0 && out.guest_cpu_pct >= 0) {
    int32_t sum = out.gpu_cpu_pct + out.guest_cpu_pct +
                  (out.dsp_cpu_pct > 0 ? out.dsp_cpu_pct : 0);
    out.total_cpu_pct = sum > 100 ? 100 : sum;
  } else {
    out.total_cpu_pct = -1;
  }
}

void ResetCounters(PerfFrameAccum& a) {
  const uint32_t total_progs = a.total_programs;
  const uint32_t tex_cnt = a.tex_count;
  const uint32_t tex_vram = a.tex_vram_bytes;
  const uint32_t unfocused = a.unfocused;
  a = {};
  a.total_programs = total_progs;
  a.tex_count = tex_cnt;
  a.tex_vram_bytes = tex_vram;
  a.unfocused = unfocused;
}

}  // namespace

void ConfigurePerf(int show_fps, int perf_log, int group_streams) {
  gGroupPolicy = group_streams;
  gGroupStreams = GroupForWindow(gGroupPolicy, 0);
  gPerfHudMode = show_fps < 0 ? 0 : (show_fps > 2 ? 2 : show_fps);
  gPerfLogMode = perf_log > 0 ? perf_log : 0;
  gPerfEnabled = gPerfHudMode > 0 || gPerfLogMode > 0;
  gPerfDetailed = gPerfHudMode >= 2 || gPerfLogMode > 0;
  gTimingWindow = 0;
  gHudFullyTimed = true;
  gDrawTiming = gPerfDetailed && DrawTimingForWindow(gPerfLogMode, 0);
  gLongRecheck = LongRecheckForWindow(gPerfLogMode, 0);
}

int64_t PerfGpuCpuUs() { return CurrentGpuCpuUs(); }
int64_t PerfStartUs() { return gStartUs; }

int32_t PerfProbeCpuUs() { return ProbeCpuUs(); }

BackgroundCounts PerfBackgroundCounts() {
  return {gSvcs.load(std::memory_order_relaxed),
          gDspMixes.load(std::memory_order_relaxed),
          gDspMixUs.load(std::memory_order_relaxed)};
}

uint64_t PerfNowUs() {
  TTime now;
  now.UniversalTime();
  return static_cast<uint64_t>(now.Int64());
}

PerfFrameAccum& PerfAccum() { return gAccum; }

void PerfRecordSvc(uint32_t number) {
  gSvcs.fetch_add(1, std::memory_order_relaxed);
  if (number == 0x28) {
    gTickSvcs.fetch_add(1, std::memory_order_relaxed);
  } else if (number == 0x32) {
    gIpcSvcs.fetch_add(1, std::memory_order_relaxed);
  } else if (number == 0x22 || number == 0x24 || number == 0x25) {
    gWaitSvcs.fetch_add(1, std::memory_order_relaxed);
  }
}

void PerfRecordFsRead(uint32_t bytes, bool hit, uint32_t io_us) {
  gFsReads.fetch_add(1, std::memory_order_relaxed);
  if (hit) {
    gFsHits.fetch_add(1, std::memory_order_relaxed);
  }
  gFsBytes.fetch_add(bytes, std::memory_order_relaxed);
  if (io_us) {
    gFsIoUs.fetch_add(io_us, std::memory_order_relaxed);
  }
}

void PerfRecordDspMix(uint32_t us) {
  gDspMixes.fetch_add(1, std::memory_order_relaxed);
  gDspMixUs.fetch_add(us, std::memory_order_relaxed);
}

void PerfSetDspCpuUs(int64_t cpu_us) {
  gDspCpuUs.store(cpu_us, std::memory_order_relaxed);
}

void PerfInitOnGpuThread() {
  if (!gPerfEnabled) {
    return;
  }
  TTime now;
  now.UniversalTime();
  gStartUs = now.Int64();
  gHudWindowUs = gStartUs;
  gCsvWindowUs = gStartUs;
  if (gPerfDetailed) {
    const int64_t gpu_cpu = CurrentGpuCpuUs();
    const int64_t guest_cpu = GuestCpuTimeUs();
    const int64_t dsp_cpu = gDspCpuUs.load(std::memory_order_relaxed);
    gPrevHudGpuCpuUs = gPrevCsvGpuCpuUs = gpu_cpu;
    gPrevHudGuestCpuUs = gPrevCsvGuestCpuUs = guest_cpu;
    gPrevHudDspCpuUs = gPrevCsvDspCpuUs = dsp_cpu;
  }
  if (!gPerfLogMode) {
    return;
  }
  if (gPerfFs.Connect() == KErrNone) {
    _LIT(KPerfPath, "E:\\oot3d\\perf.csv");
    if (gPerfFile.Replace(gPerfFs, KPerfPath, EFileWrite) == KErrNone) {
      gPerfFileOpen = true;
      const char* hdr = PerfCsvHeader();
      gPerfFile.Write(TPtrC8(reinterpret_cast<const TUint8*>(hdr),
                             static_cast<TInt>(std::strlen(hdr))));
      _LIT8(KNl, "\n");
      gPerfFile.Write(KNl);
      gPerfFile.Flush();
      RDebug::Printf("OOT3D perf_log enabled -> E:\\oot3d\\perf.csv");
      return;
    }
    gPerfFs.Close();
  }
  RDebug::Printf("OOT3D perf_log could not open E:\\oot3d\\perf.csv");
}

void PerfClose() {
  profile::Stop();
  if (gPerfFileOpen) {
    gPerfFile.Flush();
    gPerfFile.Close();
    gPerfFs.Close();
    gPerfFileOpen = false;
  }
}

void PerfOnFrameEnd(char* hud_line1, std::size_t n1, char* hud_line2,
                    std::size_t n2) {
  if (!gPerfEnabled) {
    return;
  }
  gHudFullyTimed &= gDrawTiming;
  ++gHudFrames;
  ++gCsvFrames;
  AddAccum(gHudSnapshot, gAccum);
  AddAccum(gCsvAccum, gAccum);
  ResetCounters(gAccum);

  TTime now;
  now.UniversalTime();
  const int64_t now_us = now.Int64();

  const int64_t hud_dt = now_us - gHudWindowUs;
  const int64_t csv_dt = now_us - gCsvWindowUs;
  const bool do_hud = gPerfHudMode > 0 && hud_dt >= 500000;
  const bool do_csv = gPerfLogMode && csv_dt >= 1000000;
  if (!do_hud && !do_csv) {
    return;
  }

  int64_t gpu_cpu = -1;
  int64_t guest_cpu = -1;
  int64_t dsp_cpu = -1;
  if (gPerfDetailed) {
    gpu_cpu = CurrentGpuCpuUs();
    guest_cpu = GuestCpuTimeUs();
    dsp_cpu = gDspCpuUs.load(std::memory_order_relaxed);
  }

  if (do_hud) {
    PerfWindowSummary s;
    FillGpuAndCpuFields(s, gHudSnapshot, gHudFrames,
                        static_cast<uint64_t>(hud_dt), gpu_cpu, guest_cpu,
                        dsp_cpu, &gPrevHudGpuCpuUs, &gPrevHudGuestCpuUs,
                        &gPrevHudDspCpuUs);
    s.draw_timing = gHudFullyTimed;
    gHudFullyTimed = true;
    FormatHudLines(s, gPerfHudMode, hud_line1, n1, hud_line2, n2);
    gHudFrames = 0;
    ResetCounters(gHudSnapshot);
    gHudWindowUs = now_us;
  }

  if (do_csv) {
    PerfWindowSummary s;
    s.draw_timing = gDrawTiming;
    s.long_recheck = gLongRecheck;
    const auto relay = TakeRelayTiming();
    s.relay_n = relay.samples;
    s.relay_dispatch = relay.dispatch;
    s.relay_relock = relay.relock;
    s.uptime_ms = static_cast<uint32_t>((now_us - gStartUs) / 1000);
    FillGpuAndCpuFields(s, gCsvAccum, gCsvFrames, static_cast<uint64_t>(csv_dt),
                        gpu_cpu, guest_cpu, dsp_cpu, &gPrevCsvGpuCpuUs,
                        &gPrevCsvGuestCpuUs, &gPrevCsvDspCpuUs);
    const uint32_t svcs = gSvcs.load(std::memory_order_relaxed);
    const uint32_t t_svcs = gTickSvcs.load(std::memory_order_relaxed);
    const uint32_t i_svcs = gIpcSvcs.load(std::memory_order_relaxed);
    const uint32_t w_svcs = gWaitSvcs.load(std::memory_order_relaxed);
    const uint32_t fs_r = gFsReads.load(std::memory_order_relaxed);
    const uint32_t fs_h = gFsHits.load(std::memory_order_relaxed);
    const uint32_t fs_b = gFsBytes.load(std::memory_order_relaxed);
    const uint32_t fs_u = gFsIoUs.load(std::memory_order_relaxed);
    const uint32_t dsp_m = gDspMixes.load(std::memory_order_relaxed);
    const uint32_t dsp_u = gDspMixUs.load(std::memory_order_relaxed);
    s.svcs = svcs - gPrevCsvSvcs;
    s.tick_svcs = t_svcs - gPrevCsvTickSvcs;
    s.ipc_svcs = i_svcs - gPrevCsvIpcSvcs;
    s.wait_svcs = w_svcs - gPrevCsvWaitSvcs;
    s.fs_reads = fs_r - gPrevCsvFsReads;
    s.fs_hits = fs_h - gPrevCsvFsHits;
    s.fs_bytes = fs_b - gPrevCsvFsBytes;
    s.fs_io_us = fs_u - gPrevCsvFsIoUs;
    s.dsp_mixes = dsp_m - gPrevCsvDspMixes;
    s.dsp_mix_us = dsp_u - gPrevCsvDspMixUs;
    gPrevCsvSvcs = svcs;
    gPrevCsvTickSvcs = t_svcs;
    gPrevCsvIpcSvcs = i_svcs;
    gPrevCsvWaitSvcs = w_svcs;
    gPrevCsvFsReads = fs_r;
    gPrevCsvFsHits = fs_h;
    gPrevCsvFsBytes = fs_b;
    gPrevCsvFsIoUs = fs_u;
    gPrevCsvDspMixes = dsp_m;
    gPrevCsvDspMixUs = dsp_u;

    if (gPerfFileOpen) {
      s.probe_cpu_us = ProbeCpuUs();
      const uint64_t start = PerfNowUs();
      char row[3072];
      const int len = FormatPerfCsvRow(s, row, sizeof(row));
      if (len > 0) {
        const TInt err = gPerfFile.Write(
            TPtrC8(reinterpret_cast<const TUint8*>(row), static_cast<TInt>(len)));
        if (err != KErrNone) RDebug::Printf("OOT3D perf write error %d", err);
        // This write belongs to the next window. Flush on close.
        gAccum.csv_write_us += PerfNowUs() - start;
      }
    }
    ++gTimingWindow;
    gGroupStreams = GroupForWindow(gGroupPolicy, gTimingWindow);
    gDrawTiming = DrawTimingForWindow(gPerfLogMode, gTimingWindow);
    gLongRecheck = LongRecheckForWindow(gPerfLogMode, gTimingWindow);
    gCsvFrames = 0;
    ResetCounters(gCsvAccum);
    gCsvWindowUs = now_us;
  }
}

}  // namespace oot3d::gpu
