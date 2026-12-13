#include "gpu/perf_stats.h"

#include <atomic>
#include <cstdio>
#include <cstring>

#include <e32debug.h>
#include <e32std.h>
#include <f32file.h>

#include "hle/kernel.h"

namespace oot3d::gpu {

bool gPerfEnabled = false;
bool gPerfDetailed = false;
int gPerfHudMode = 0;

namespace {

int gPerfLogMode = 0;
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
  std::memset(&a, 0, sizeof(a));
  a.total_programs = total_progs;
  a.tex_count = tex_cnt;
  a.tex_vram_bytes = tex_vram;
}

}  // namespace

void ConfigurePerf(int show_fps, int perf_log) {
  gPerfHudMode = show_fps < 0 ? 0 : (show_fps > 2 ? 2 : show_fps);
  gPerfLogMode = perf_log > 0 ? 1 : 0;
  gPerfEnabled = gPerfHudMode > 0 || gPerfLogMode > 0;
  gPerfDetailed = gPerfHudMode >= 2 || gPerfLogMode > 0;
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
    FormatHudLines(s, gPerfHudMode, hud_line1, n1, hud_line2, n2);
    gHudFrames = 0;
    ResetCounters(gHudSnapshot);
    gHudWindowUs = now_us;
  }

  if (do_csv) {
    PerfWindowSummary s;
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
      char row[512];
      const int len = FormatPerfCsvRow(s, row, sizeof(row));
      if (len > 0) {
        gPerfFile.Write(
            TPtrC8(reinterpret_cast<const TUint8*>(row), static_cast<TInt>(len)));
        gPerfFile.Flush();
      }
    }
    gCsvFrames = 0;
    ResetCounters(gCsvAccum);
    gCsvWindowUs = now_us;
  }
}

}  // namespace oot3d::gpu
