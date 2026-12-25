#include "game.h"
#include "gpu/perf_stats.h"

#include <e32debug.h>
#include <e32std.h>
#include <f32file.h>

#include <atomic>
#include <cstring>

#include "cpu_profile.h"
#include "gpu/stall_trace.h"
#include "hle/ipc.h"
#include "hle/kernel.h"

namespace ctr::gpu {

bool gPerfEnabled = false;
bool gPerfDetailed = false;
bool gDrawTiming = false;
int gPerfHudMode = 0;
PerfCounters gPerfAccum;
PerfGauges gPerfGauges;

namespace {

constexpr int64_t kHudUs = 500000;
constexpr int64_t kCsvUs = 1000000;

struct CpuTimes {
  int64_t gpu = -1, guest = -1, dsp = -1;
};

// The HUD and the CSV accumulate separately.
struct Accumulator {
  int64_t start_us = 0;
  uint32_t frames = 0;
  bool fully_timed = true;
  PerfCounters counters;
  CpuTimes cpu;
};

int gPerfLogMode = 0;
uint32_t gLastDspMix = 0;
int64_t gStartUs = 0;
Accumulator gHud, gCsv;

struct {
#define X(name) std::atomic<uint32_t> name{0};
  CTR_PERF_SHARED(X)
#undef X
} gShared;
std::atomic<int64_t> gDspCpuUs{-1};

RFs gFs;
RFile gFile;
bool gFileOpen = false;

void Count(std::atomic<uint32_t>& counter, uint32_t n = 1) {
  counter.fetch_add(n, std::memory_order_relaxed);
}

CpuTimes ReadCpuTimes() {
  if (!gPerfDetailed) return {};
  return {ThreadCpuUs(), GuestCpuTimeUs(), gDspCpuUs.load(std::memory_order_relaxed)};
}

int32_t Percent(int64_t from, int64_t to, int64_t wall_us) {
  if (from < 0 || to < from || wall_us <= 0) return -1;
  const int64_t pct = ((to - from) * 100 + wall_us / 2) / wall_us;
  return pct > 100 ? 100 : static_cast<int32_t>(pct);
}

// Closes the window ending now and starts the next one.
PerfWindow Finish(Accumulator& a, int64_t now_us, const CpuTimes& cpu) {
  const int64_t wall = now_us - a.start_us;
  PerfWindow w;
  w.uptime_ms = static_cast<uint32_t>((now_us - gStartUs) / 1000);
  w.sec_ms = static_cast<uint32_t>(wall / 1000);
  w.frames = a.frames;
  w.draw_timing = a.fully_timed;
  w.counters = a.counters;
  w.gpu_cpu_pct = Percent(a.cpu.gpu, cpu.gpu, wall);
  w.guest_cpu_pct = Percent(a.cpu.guest, cpu.guest, wall);
  w.dsp_cpu_pct = Percent(a.cpu.dsp, cpu.dsp, wall);
  if (w.gpu_cpu_pct >= 0 && w.guest_cpu_pct >= 0) {
    const int32_t sum = w.gpu_cpu_pct + w.guest_cpu_pct +
                        (w.dsp_cpu_pct > 0 ? w.dsp_cpu_pct : 0);
    w.total_cpu_pct = sum > 100 ? 100 : sum;
  }
  a = {};
  a.start_us = now_us;
  a.cpu = cpu;
  return w;
}

void WriteRow(PerfWindow& w) {
#define X(name) w.shared.name = gShared.name.exchange(0, std::memory_order_relaxed);
  CTR_PERF_SHARED(X)
#undef X
  if (!gFileOpen) return;
  stall::Collect();
  const auto mixes = DspMixCount();
  w.dsp_mixes = mixes - gLastDspMix;
  gLastDspMix = mixes;
  w.gauges = gPerfGauges;
  const uint64_t start = PerfNowUs();
  char row[kPerfCsvRowMax];
  const int len = FormatPerfCsvRow(w, row, sizeof(row));
  if (!len) RDebug::Printf(GAME_TAG " perf row too long");
  // Flushed on close: the write itself belongs to the next window.
  TInt err;
  stall::Measure(stall::Kind::Write, 1, -1, [&] {
    err = gFile.Write(TPtrC8(reinterpret_cast<const TUint8*>(row), len));
  });
  if (err != KErrNone) RDebug::Printf(GAME_TAG " perf write error %d", err);
  gPerfAccum.csv_write_us += PerfNowUs() - start;
}

}  // namespace

void ConfigurePerf(int show_fps, int perf_log) {
  gPerfHudMode = show_fps < 0 ? 0 : show_fps > 2 ? 2 : show_fps;
  gPerfLogMode = perf_log > 0 ? perf_log : 0;
  gPerfEnabled = gPerfHudMode > 0 || gPerfLogMode > 0;
  gPerfDetailed = gPerfHudMode >= 2 || gPerfLogMode > 0;
  gDrawTiming = DrawTiming(gPerfHudMode, gPerfLogMode);
}

int64_t PerfStartUs() { return gStartUs; }

int64_t ThreadCpuUs() {
  TTimeIntervalMicroSeconds cpu;
  return RThread().GetCpuTime(cpu) == KErrNone ? cpu.Int64() : -1;
}

uint64_t PerfNowUs() {
  TTime now;
  now.UniversalTime();
  return static_cast<uint64_t>(now.Int64());
}

void PerfRecordFsRead(uint32_t bytes, bool hit, uint32_t io_us) {
  Count(gShared.fs_reads);
  Count(gShared.fs_hits, hit);
  Count(gShared.fs_bytes, bytes);
  Count(gShared.fs_io_us, io_us);
}

void PerfSetDspCpuUs(int64_t cpu_us) {
  gDspCpuUs.store(cpu_us, std::memory_order_relaxed);
}

namespace {

void OpenCsv() {
  gLastDspMix = DspMixCount();
  if (gFileOpen) return;
  if (gFs.Connect() == KErrNone) {
    if (gFile.Replace(gFs, WIDE_L(GAME_DIR, "perf.csv"), EFileWrite) == KErrNone) {
      gFileOpen = true;
      const char* header = PerfCsvHeader();
      gFile.Write(TPtrC8(reinterpret_cast<const TUint8*>(header),
                         static_cast<TInt>(std::strlen(header))));
      gFile.Flush();
      return;
    }
    gFs.Close();
  }
  RDebug::Printf(GAME_TAG " perf_log could not open " GAME_DIR "perf.csv");
}

}  // namespace

void PerfInitOnGpuThread() {
  if (!gPerfEnabled) return;
  gStartUs = gHud.start_us = gCsv.start_us = static_cast<int64_t>(PerfNowUs());
  gHud.cpu = gCsv.cpu = ReadCpuTimes();
  if (gPerfLogMode) {
    OpenCsv();
    if (gFileOpen) stall::Start(gFs);
  }
}

void SetPerfModes(int show_fps, int perf_log) {
  const bool was_enabled = gPerfEnabled;
  const bool was_timed = gDrawTiming;
  const int old_hud = gPerfHudMode, old_log = gPerfLogMode;
  ConfigurePerf(show_fps, perf_log);
  const auto now = static_cast<int64_t>(PerfNowUs());
  const CpuTimes cpu = ReadCpuTimes();
  if (!gStartUs && gPerfEnabled) gStartUs = now;
  if (!was_enabled) gPerfAccum = {};
  if (gPerfLogMode && old_log && gDrawTiming != was_timed) {
    gCsv.fully_timed = false;
  }
  // Each switch-on starts a fresh window rather than averaging in the time
  // spent switched off.
  if (gPerfHudMode && gPerfHudMode != old_hud) {
    gHud = {};
    gHud.start_us = now;
    gHud.cpu = cpu;
  }
  if (gPerfLogMode && !old_log) {
    gCsv = {};
    gCsv.start_us = now;
    gCsv.cpu = cpu;
#define X(name) gShared.name.store(0, std::memory_order_relaxed);
    CTR_PERF_SHARED(X)
#undef X
    OpenCsv();  // the first switch-on of a run replaces perf.csv; later ones append
    if (gFileOpen) stall::Start(gFs);
  }
  if (!gPerfLogMode && old_log && gFileOpen) {
    stall::Stop(false);
    gFile.Flush();
  }
}

int PerfLogMode() { return gPerfLogMode; }

void PerfClose() {
  stall::Stop(true);
  profile::Stop();
  if (gFileOpen) {
    gFile.Flush();
    gFile.Close();
    gFs.Close();
    gFileOpen = false;
  }
}

void PerfOnFrameEnd(char* line1, std::size_t n1, char* line2, std::size_t n2) {
  if (!gPerfEnabled) return;
  if (gPerfHudMode) {
    ++gHud.frames;
    if (gPerfHudMode >= 2) {
      gHud.counters.Add(gPerfAccum);
    }
  }
  if (gPerfLogMode) {
    ++gCsv.frames;
    gCsv.fully_timed &= gDrawTiming;
    gCsv.counters.Add(gPerfAccum);
  }
  gPerfAccum = {};

  const auto now_us = static_cast<int64_t>(PerfNowUs());
  const bool hud = gPerfHudMode && now_us - gHud.start_us >= kHudUs;
  const bool csv = gPerfLogMode && now_us - gCsv.start_us >= kCsvUs;
  if (!hud && !csv) return;
  const CpuTimes cpu = ReadCpuTimes();
  if (hud) {
    FormatHudLines(Finish(gHud, now_us, cpu), gPerfHudMode, line1, n1, line2, n2);
  }
  if (csv) {
    PerfWindow w = Finish(gCsv, now_us, cpu);
    WriteRow(w);
  }
}

}  // namespace ctr::gpu
