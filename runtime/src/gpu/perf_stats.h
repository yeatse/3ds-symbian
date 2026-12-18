// Performance counters behind the HUD (show_fps) and E:\oot3d\perf.csv
// (perf_log). All recorders are skipped unless one of them is on.
#pragma once

#include <cstddef>
#include <cstdint>

#include "gpu/perf_format.h"

namespace oot3d::gpu {

extern bool gPerfEnabled;
extern bool gPerfDetailed;
extern bool gDrawTiming;
extern int gPerfHudMode;
extern PerfCounters gPerfAccum;
extern PerfGauges gPerfGauges;

void ConfigurePerf(int show_fps, int perf_log);
// Switches the HUD and perf.csv while running; GPU thread only.
void SetPerfModes(int show_fps, int perf_log);
int PerfLogMode();

inline bool PerfEnabled() { return gPerfEnabled; }
inline bool PerfDetailed() { return gPerfDetailed; }     // stage times
inline bool PerfDrawTiming() { return gDrawTiming; }     // per-draw times
inline int PerfHudMode() { return gPerfHudMode; }

// Current frame's counters and the gauges; GPU thread only.
inline PerfCounters& PerfAccum() { return gPerfAccum; }

std::uint64_t PerfNowUs();

// Index of the current perf.csv window.

// CPU time of the calling thread, -1 when unavailable.
std::int64_t ThreadCpuUs();

// Zero until the perf window clock starts.
std::int64_t PerfStartUs();

// Any thread.
void PerfRecordSvc(std::uint32_t number);
void PerfRecordFsRead(std::uint32_t bytes, bool hit, std::uint32_t io_us);
void PerfRecordDspMix(std::uint32_t us);
void PerfSetDspCpuUs(std::int64_t cpu_us);

// GPU thread. PerfOnFrameEnd fills the lines when the HUD has new text.
void PerfInitOnGpuThread();
void PerfClose();
void PerfOnFrameEnd(char* line1, std::size_t n1, char* line2, std::size_t n2);

}  // namespace oot3d::gpu
