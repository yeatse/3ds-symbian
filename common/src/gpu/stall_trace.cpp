#include "game.h"
#include "gpu/stall_trace.h"

#include <e32debug.h>
#include <f32file.h>
#include <hal.h>

#include "gpu/perf_stats.h"

namespace ctr::stall {

bool gEnabled = false;
uint32_t gThreshold = 0, gListThreshold = 0;
int gDirection = 0;

namespace {

uint32_t gHz = 0;
RFile gFile;
bool gOpen = false;
bool gFailed = false;

// RFile retains the descriptor and the bytes until the request completes.
Batch gBatches[2];
unsigned gCurrent = 0;
TPtrC8 gBytes;
TRequestStatus gStatus;
bool gWriting = false;

void InitClock() {
  if (gHz) {
    return;
  }
  TInt hz, up;
  if (HAL::Get(HALData::EFastCounterFrequency, hz) == KErrNone && hz > 0 &&
      HAL::Get(HALData::EFastCounterCountsUp, up) == KErrNone) {
    gHz = hz;
    gDirection = up ? 1 : -1;
  } else {
    RDebug::Printf(GAME_TAG " stall trace using universal time");
    gHz = 1000000;
  }
  gThreshold = Threshold(gHz, 2000);
  gListThreshold = Threshold(gHz, 15000);
}

void CheckIo(TInt err) {
  if (err != KErrNone) {
    gFailed = true;
    gEnabled = false;
    gpu::gPerfGauges.stall_log = 0;
    RDebug::Printf(GAME_TAG " stalls.bin file error %d", err);
  }
}

void FinishWrite() {
  if (gWriting) {
    User::WaitForRequest(gStatus);
    gWriting = false;
    CheckIo(gStatus.Int());
  }
}

void Drain(bool final) {
  // During play, postpone the next anchor instead of waiting for storage.
  if (gWriting && !final && gStatus == KRequestPending) {
    return;
  }
  FinishWrite();
  if (gFailed) {
    return;
  }
  auto& batch = gBatches[gCurrent];
  const auto tick = Tick();
  const auto ms =
      static_cast<uint32_t>((gpu::PerfNowUs() - gpu::PerfStartUs()) / 1000);
  gpu::gPerfGauges.stall_lost += batch.Seal(tick, ms, gHz, final);
  if (final || batch.used >= Batch::kWriteAt) {
    gBytes.Set(reinterpret_cast<const TUint8*>(batch.records),
               static_cast<TInt>(batch.used * sizeof(Record)));
    gFile.Write(gBytes, gStatus);
    gWriting = true;
    gCurrent ^= 1;
    gBatches[gCurrent].used = 0;
  }
}

}  // namespace

void Start(RFs& fs) {
  if (gEnabled || gFailed) {
    return;
  }
  if (!gOpen) {
    CheckIo(gFile.Replace(fs, WIDE_L(GAME_DIR, "stalls.bin"), EFileWrite));
    if (gFailed) {
      return;
    }
    gOpen = true;
  }
  InitClock();
  gEnabled = true;
  const auto tick = Tick();
  gBatches[gCurrent].Push({Kind::Start, 0, tick, tick, 0});
  gpu::gPerfGauges.stall_log = 1;
}

void Collect() {
  if (gEnabled) {
    Drain(false);
  }
}

void Stop(bool close) {
  if (gEnabled) {
    gEnabled = false;
    Drain(true);
    FinishWrite();
    CheckIo(gFile.Flush());
    gpu::gPerfGauges.stall_log = 0;
  }
  if (close && gOpen) {
    gFile.Close();
    gOpen = false;
  }
}

void Slow(Kind kind, uint16_t detail, uint32_t begin, uint32_t end,
          int64_t cpu_start) {
  const auto cpu_end = cpu_start < 0 ? -1 : gpu::ThreadCpuUs();
  const auto bound = cpu_start >= 0 && cpu_end > 0 && cpu_end >= cpu_start
                         ? static_cast<uint32_t>(cpu_end - cpu_start)
                         : ~0u;
  gBatches[gCurrent].Push({kind, detail, begin, end, bound});
}

}  // namespace ctr::stall
