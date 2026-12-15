// The GPU host thread: owns the window and the GLES2 context, runs queued
// GSP commands in order, shows the top screen scaled to the window with the
// bottom screen as a toggled overlay, and feeds window input to hid:USER.

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <optional>
#include <vector>

#include <GLES2/gl2.h>
#include <e32debug.h>
#include <e32keys.h>
#include <e32std.h>
#include <f32file.h>

#include "audio/audio_out.h"
#include "controls.h"
#include "gpu/dirty_pages.h"
#include "gpu/gpu.h"
#include "gpu/switch_bench.h"
#include "gpu/trace.h"
#include "gpu/trace_memory.h"
#include "gpu/pad_overlay.h"
#include "gpu/perf_hud.h"
#include "gpu/perf_stats.h"
#include "gpu/renderer.h"
#include "hle/kernel.h"
#include "hle/memory.h"
#include "engine_hooks.h"
#include "patch_format.h"
#include "host_thread.h"
#include "runtime.h"
#include "symbian/api/display/gles_window_context.h"
#include "symbian/api/display/window_surface.h"

namespace oot3d::gpu {
namespace trace {
extern Reads commands, resources;
}

namespace {

namespace display = symbian::api::display;

constexpr uint32_t kQueueSlots = 64;
constexpr int kOverlayKey = 0xA4;  // EStdKeyDevice0, the left soft key
constexpr TInt kPollUs = 8000;
// Deferred swap: swap once no command has arrived for this long.
constexpr TInt kIdleSwapUs = 2000;

enum Interrupt : uint8_t {
  kPsc0 = 0,
  kPsc1 = 1,
  kPpf = 4,
  kP3d = 5,
  kDma = 6,
};

CompleteFn gComplete = nullptr;
RFastLock gQueueLock;
RSemaphore gWork;
RSemaphore gReady;
uint32_t gQueue[kQueueSlots][8];
uint64_t gSubmitted[kQueueSlots] = {};
uint64_t gDequeuedStamp = 0, gList5Submit = 0, gList5Start = 0;
uint32_t gHead = 0;
uint32_t gCount = 0;
PresentBoundary gPresent;
FrameOrder gOrder;
uint32_t gPresentVBlank = 0, gMerged = 0;
uint64_t gPresentTime = 0;
// Only the GPU thread reads or writes these timestamps.
uint64_t gPreviousRequest = 0, gList5Done = 0;
uint64_t gFirstSubmit = 0, gSwapEnd = 0, gSecondCallback = 0;
int64_t gList2CpuUs = -1;
uint64_t gList2Stages[6];
BackgroundCounts gList2Background{};
uint32_t gList2GapBytes;
uint32_t gList2TexBytes, gList2VboBytes, gList2PageBytes, gList2PeriodicBytes;

void List2Stages(bool finish) {
  const auto& a = PerfAccum();
  const auto bg = PerfBackgroundCounts();
  if (finish) {
    gList2Background.svcs = bg.svcs - gList2Background.svcs;
    gList2Background.mixes = bg.mixes - gList2Background.mixes;
    gList2Background.mix_us = bg.mix_us - gList2Background.mix_us;
  } else {
    gList2Background = bg;
  }
  gList2TexBytes = a.tex_hash_bytes - (finish ? gList2TexBytes : 0);
  gList2VboBytes = a.vbo_check_bytes - (finish ? gList2VboBytes : 0);
  gList2GapBytes = a.gap_bytes - (finish ? gList2GapBytes : 0);
  gList2PageBytes = a.page_bytes - (finish ? gList2PageBytes : 0);
  gList2PeriodicBytes = a.periodic_bytes - (finish ? gList2PeriodicBytes : 0);
  const uint64_t now[] = {a.prog_us, a.uniform_us, a.tex_us,
                          a.state_us, a.attr_us, a.draw_us};
  for (int i = 0; i < 6; ++i)
    gList2Stages[i] = finish ? now[i] - gList2Stages[i] : now[i];
}
uint64_t gListStarts[4] = {}, gListEnds[4] = {};
bool gWorkPending = false;
ScreenSource gTop;
ScreenSource gBottom;
std::atomic<bool> gAborting{false};
uint32_t gFrames = 0;
TInt64 gStartUs = 0;
display::WindowSurface* gWindow = nullptr;
display::GlesWindowContext* gContext = nullptr;

void WriteTextFile(RFs& fs, const TDesC& path, const char* data, size_t len) {
  RFile file;
  if (file.Replace(fs, path, EFileWrite) != KErrNone) {
    return;
  }
  file.Write(TPtrC8(reinterpret_cast<const TUint8*>(data),
                    static_cast<TInt>(len)));
  file.Flush();
  file.Close();
}

[[noreturn]] void AbortOnGlError(const char* stage, uint32_t error) {
  gAborting.store(true, std::memory_order_relaxed);
  const GlFailureInfo info = LastGlFailureInfo();
  TTime now;
  now.UniversalTime();
  const TInt64 uptime_us = gStartUs ? (now.Int64() - gStartUs) : 0;
  RHeap& heap = User::Heap();
  TInt heap_largest = 0;
  const TInt heap_avail = heap.Available(heap_largest);
  const TInt heap_size = heap.Size();
  const TInt heap_max = heap.MaxLength();

  RDebug::Printf(
      "OOT3D FATAL gl %s err=%u (0x%04x) frame=%u draws=%u progs=%u cur=%u "
      "key=%08x%08x split=%d c=%u cb=%u cn=%u cnt=%u max=%u",
      stage ? stage : "", static_cast<unsigned>(error),
      static_cast<unsigned>(error), static_cast<unsigned>(gFrames),
      static_cast<unsigned>(info.draws), static_cast<unsigned>(info.programs),
      static_cast<unsigned>(info.program_number),
      static_cast<unsigned>(info.program_key >> 32),
      static_cast<unsigned>(info.program_key), info.split_skin ? 1 : 0,
      static_cast<unsigned>(info.c_count), static_cast<unsigned>(info.cb_count),
      static_cast<unsigned>(info.cn_count), static_cast<unsigned>(info.count),
      static_cast<unsigned>(info.max_index));

  char report[2048];
  int n = std::snprintf(
      report, sizeof(report),
      "OOT3D GL_ERROR stage=%s err=%u (0x%04x)\n"
      "uptime_us=%lld frames=%u draws=%u programs=%u targets=%u\n"
      "program=%u key=%08x%08x split=%d path=%u skin=0x%x in=0x%x out=0x%x\n"
      "vs_bytes=%u fs_bytes=%u vs_dyn_reads=%u uniforms c=%u cb=%u cn=%u\n"
      "draw indexed=%d expanded_gs=%d topo=%u count=%u max_index=%u\n"
      "target=%ux%u color_fmt=%u depth_fmt=%u\n"
      "heap size=%d max=%d avail=%d largest=%d\n",
      stage ? stage : "", static_cast<unsigned>(error),
      static_cast<unsigned>(error), static_cast<long long>(uptime_us),
      static_cast<unsigned>(gFrames), static_cast<unsigned>(info.draws),
      static_cast<unsigned>(info.programs), static_cast<unsigned>(info.targets),
      static_cast<unsigned>(info.program_number),
      static_cast<unsigned>(info.program_key >> 32),
      static_cast<unsigned>(info.program_key), info.split_skin ? 1 : 0,
      static_cast<unsigned>(info.vs_path),
      static_cast<unsigned>(info.skin_bits),
      static_cast<unsigned>(info.input_mask),
      static_cast<unsigned>(info.output_mask),
      static_cast<unsigned>(info.vs_bytes),
      static_cast<unsigned>(info.fs_bytes),
      static_cast<unsigned>(info.vs_dyn_reads),
      static_cast<unsigned>(info.c_count), static_cast<unsigned>(info.cb_count),
      static_cast<unsigned>(info.cn_count), info.indexed ? 1 : 0,
      info.expanded_gs ? 1 : 0, static_cast<unsigned>(info.topology),
      static_cast<unsigned>(info.count), static_cast<unsigned>(info.max_index),
      static_cast<unsigned>(info.target_w),
      static_cast<unsigned>(info.target_h),
      static_cast<unsigned>(info.target_color_fmt),
      static_cast<unsigned>(info.target_depth_fmt),
      static_cast<int>(heap_size), static_cast<int>(heap_max),
      static_cast<int>(heap_avail), static_cast<int>(heap_largest));
  if (n < 0) {
    n = 0;
  }
  int len = n < static_cast<int>(sizeof(report))
                ? n
                : static_cast<int>(sizeof(report)) - 1;
  if (info.info_log && info.info_log[0] &&
      len < static_cast<int>(sizeof(report)) - 1) {
    const int extra =
        std::snprintf(report + len, sizeof(report) - static_cast<size_t>(len),
                      "info_log=%s\n", info.info_log);
    if (extra > 0) {
      len += (len + extra < static_cast<int>(sizeof(report)))
                 ? extra
                 : static_cast<int>(sizeof(report)) - 1 - len;
    }
  }

  RFs fs;
  if (fs.Connect() == KErrNone) {
    _LIT(KFatalPath, "E:\\oot3d\\fatal.txt");
    WriteTextFile(fs, KFatalPath, report, static_cast<size_t>(len));
    if (info.vs_source) {
      _LIT(KFailVert, "E:\\oot3d\\fail_gl.vert");
      WriteTextFile(fs, KFailVert, info.vs_source, std::strlen(info.vs_source));
    }
    if (info.fs_source) {
      _LIT(KFailFrag, "E:\\oot3d\\fail_gl.frag");
      WriteTextFile(fs, KFailFrag, info.fs_source, std::strlen(info.fs_source));
    }
    fs.Close();
  }

  PerfClose();
  if (gContext) {
    gContext->Close();
  }
  if (gWindow) {
    gWindow->Close();
  }
  RProcess().Kill(KErrGeneral);
  for (;;) {
  }
}

void Check(const absl::Status& status, const char* what) {
  if (!status.ok()) {
    RDebug::Printf("OOT3D gpu %s: %.*s", what,
                   static_cast<int>(status.message().size()),
                   status.message().data());
    Fatal(what, static_cast<uint32_t>(status.code()));
  }
}

// GL_OUT_OF_MEMORY leaves the context state undefined. Never submit another frame.
void CheckFrame(const char* stage) {
  if (const GLenum error = glGetError()) {
    AbortOnGlError(stage, error);
  }
}

#include "gpu/trace_bench.inc"
uint32_t gDumpDraws = 0;
uint32_t gDumpAfter = 0;

void DumpFile(RFs& fs, const TDesC& name, const void* data, uint32_t size) {
  RFile file;
  if (file.Replace(fs, name, EFileWrite)) Fatal("dump open", size);
  const auto* p = static_cast<const TUint8*>(data);
  for (uint32_t done = 0; done < size;) {
    const uint32_t n = size - done < (1u << 20) ? size - done : (1u << 20);
    if (file.Write(TPtrC8(p + done, n))) Fatal("dump write", done);
    done += n;
  }
  file.Close();
}

void DumpList(const uint32_t* command) {
  RFs fs;
  if (fs.Connect()) Fatal("dump fs", 0);
  fs.MkDirAll(_L("E:\\oot3d\\dump\\"));
  DumpFile(fs, _L("E:\\oot3d\\dump\\list.bin"),
           GuestPointer(command[1], command[2]), command[2]);
  const uint32_t heap = RegionBase(REGION_APP_HEAP);
  const uint32_t linear = RegionBase(REGION_LINEAR);
  DumpFile(fs, _L("E:\\oot3d\\dump\\image.bin"), gImage.base,
           gImage.orig_end - kOrigImageBase);
  DumpFile(fs, _L("E:\\oot3d\\dump\\heap.bin"), reinterpret_cast<void*>(heap),
           HeapSize());
  DumpFile(fs, _L("E:\\oot3d\\dump\\linear.bin"),
           reinterpret_cast<void*>(linear), LinearSize());
  char info[256];
  const int n = std::snprintf(info, sizeof(info),
                              "list=%08x size=%u image=%08x heap=%08x linear=%08x\n",
                              command[1], command[2],
                              reinterpret_cast<uint32_t>(gImage.base), heap, linear);
  DumpFile(fs, _L("E:\\oot3d\\dump\\info.txt"), info, n);
  fs.Close();
  RDebug::Printf("OOT3D dump %s", info);
}
bool armed = false;
bool requested = false;

// Diagnostic (cmd_stats): which GX DMAs land inside the next command list.
struct DmaStats {
  struct Copy { uint32_t src, dst, size; };
  Copy pending[512];
  uint32_t pending_count = 0, overflow = 0;
  uint32_t lists = 0, list_bytes = 0, dmas = 0, dma_bytes = 0;
  uint32_t in_list = 0, in_list_bytes = 0, sizes[8] = {}, size_counts[8] = {};
  uint32_t samples = 0;
};
DmaStats* gDmaStats = nullptr;

// Poison experiment: a consumed list is snapshotted and filled with kPoison.
// At the next submission of the same address, surviving words were not
// rewritten by the game; they are restored from the snapshot before parsing.
constexpr uint32_t kPoison = 0xD00DFEEDu;
struct PoisonStats {
  uint32_t lists = 0, checked = 0, words = 0, survived = 0, fully = 0;
  uint32_t runs = 0, run_words = 0, longest = 0, bytes_hist[4] = {};
};
PoisonStats gPoisonStats;
// Disjoint poisoned ranges with the words the GPU last consumed there.
struct PoisonRange {
  uint32_t addr = 0, stamp = 0;
  std::vector<uint32_t> words;
  uint32_t end() const { return addr + words.size() * 4; }
};
constexpr unsigned kPoisonRanges = 64;
std::vector<PoisonRange> gPoisonRanges;
uint32_t gPoisonStamp = 0;

// Restores poisoned words of `r` inside [lo, hi) and returns how many
// survived, reporting each run of survivors to `run`.
template <typename F>
uint32_t RestorePoison(PoisonRange& r, uint32_t lo, uint32_t hi, F&& run) {
  const uint32_t a = std::max(lo, r.addr), b = std::min(hi, r.end());
  if (a >= b) return 0;
  auto* w = reinterpret_cast<uint32_t*>(GuestPointer(a, b - a));
  const uint32_t base = (a - r.addr) / 4, n = (b - a) / 4;
  uint32_t survived = 0, length = 0;
  for (uint32_t k = 0; k < n; ++k) {
    if (w[k] == kPoison) {
      w[k] = r.words[base + k];
      ++survived;
      ++length;
    } else if (length) {
      run(length);
      length = 0;
    }
  }
  if (length) run(length);
  return survived;
}

void CheckPoison(uint32_t addr, uint32_t size) {
  auto& s = gPoisonStats;
  ++s.lists;
  bool overlapped = false;
  uint32_t survived = 0;
  for (auto& r : gPoisonRanges) {
    if (r.end() <= addr || r.addr >= addr + size) continue;
    overlapped = true;
    survived += RestorePoison(r, addr, addr + size, [&](uint32_t run) {
      ++s.runs;
      s.run_words += run;
      if (run > s.longest) s.longest = run;
      ++s.bytes_hist[run * 4 >= 1104 ? 3 : run * 4 >= 256 ? 2 : run * 4 >= 32 ? 1 : 0];
    });
  }
  if (overlapped) {
    ++s.checked;
    s.words += size / 4;
    s.survived += survived;
    if (survived == size / 4) ++s.fully;
  }
  if (s.lists >= 300) {
    RDebug::Printf(
        "OOT3D poison lists=%u checked=%u words=%u survived=%u untouched_lists=%u runs=%u "
        "run_words=%u longest=%u runs_by_bytes=<32:%u <256:%u <1104:%u >=1104:%u",
        s.lists, s.checked, s.words, s.survived, s.fully, s.runs, s.run_words, s.longest,
        s.bytes_hist[0], s.bytes_hist[1], s.bytes_hist[2], s.bytes_hist[3]);
    s = {};
  }
}

// Called after the list was parsed, so [addr, end) holds no poison: older
// ranges only need clipping.
void Poison(uint32_t addr, uint32_t size) {
  const uint32_t end = addr + size / 4 * 4;
  std::vector<PoisonRange> kept;
  for (auto& r : gPoisonRanges) {
    if (r.end() <= addr || r.addr >= end) {
      kept.push_back(std::move(r));
      continue;
    }
    if (r.addr < addr) {
      PoisonRange left{r.addr, r.stamp, {}};
      left.words.assign(r.words.begin(), r.words.begin() + (addr - r.addr) / 4);
      kept.push_back(std::move(left));
    }
    if (r.end() > end) {
      PoisonRange right{end, r.stamp, {}};
      right.words.assign(r.words.begin() + (end - r.addr) / 4, r.words.end());
      kept.push_back(std::move(right));
    }
  }
  gPoisonRanges = std::move(kept);
  while (gPoisonRanges.size() >= kPoisonRanges) {
    auto oldest = std::min_element(gPoisonRanges.begin(), gPoisonRanges.end(),
                                   [](const auto& x, const auto& y) { return x.stamp < y.stamp; });
    RestorePoison(*oldest, oldest->addr, oldest->end(), [](uint32_t) {});
    gPoisonRanges.erase(oldest);
  }
  auto* w = reinterpret_cast<uint32_t*>(GuestPointer(addr, end - addr));
  PoisonRange r{addr, ++gPoisonStamp, {}};
  r.words.assign(w, w + (end - addr) / 4);
  for (uint32_t k = 0; k < (end - addr) / 4; ++k) w[k] = kPoison;
  gPoisonRanges.push_back(std::move(r));
}

void NoteDma(uint32_t src, uint32_t dst, uint32_t size) {
  if (!CmdStatsEnabled()) return;
  if (!gDmaStats) gDmaStats = new DmaStats();
  auto& s = *gDmaStats;
  ++s.dmas;
  s.dma_bytes += size;
  if (s.pending_count < 512) {
    s.pending[s.pending_count++] = {src, dst, size};
  } else {
    ++s.overflow;
  }
}

void NoteList(uint32_t addr, uint32_t size) {
  if (!gDmaStats) return;
  auto& s = *gDmaStats;
  ++s.lists;
  s.list_bytes += size;
  for (uint32_t i = 0; i < s.pending_count; ++i) {
    const auto& c = s.pending[i];
    if (c.dst < addr || c.dst >= addr + size) continue;
    ++s.in_list;
    s.in_list_bytes += c.size;
    if (s.samples < 6) {
      ++s.samples;
      RDebug::Printf("OOT3D dma sample src=%08x dst=%08x size=%u list=%08x+%u", c.src, c.dst,
                     c.size, addr, c.dst - addr);
    }
    for (int k = 0; k < 8; ++k) {
      if (s.size_counts[k] && s.sizes[k] != c.size) continue;
      s.sizes[k] = c.size;
      ++s.size_counts[k];
      break;
    }
  }
  s.pending_count = 0;
  if (s.lists < 300) return;
  RDebug::Printf(
      "OOT3D dma lists=%u list_bytes=%u dmas=%u dma_bytes=%u in_list=%u in_list_bytes=%u "
      "overflow=%u",
      s.lists, s.list_bytes, s.dmas, s.dma_bytes, s.in_list, s.in_list_bytes, s.overflow);
  for (int k = 0; k < 8 && s.size_counts[k]; ++k)
    RDebug::Printf("OOT3D dma size=%u count=%u", s.sizes[k], s.size_counts[k]);
  const uint32_t samples = s.samples;
  s = {};
  s.samples = samples;
}

void Execute(const uint32_t* command) {
  const bool detailed = PerfDetailed();
  const uint64_t t0 = detailed ? PerfNowUs() : 0;
  switch (command[0] & 0xFF) {
    case 0:  // RequestDma(src, dst, size)
      if (command[3]) {
        NoteDma(command[1], command[2], command[3]);
        gDirtyPages.Mark(command[2], command[3]);
        std::memmove(GuestPointer(command[2], command[3]),
                     GuestPointer(command[1], command[3]), command[3]);
      }
      gComplete(kDma, false);
      if (detailed) PerfAccum().other_gsp_us += PerfNowUs() - t0;
      return;
    case 1: {  // SubmitGpuCommandList(addr, size, ...)
      const auto cpu = detailed && PerfAccum().cmd_lists == 1
                           ? PerfGpuCpuUs()
                           : -1;
      if (cpu >= 0) List2Stages(false);
      NoteList(command[1], command[2]);
      if (PoisonLists()) CheckPoison(command[1], command[2]);
      if (armed && PerfAccum().cmd_lists == 1) {
        trace::SaveParser();
        trace::calls = {};
        trace::mode = trace::Capture;
        RunCommandList(command[1], command[2]);
        Benchmark(command);
      }
      if (gDumpDraws) {
        const uint32_t before = engine::Tagging() ? UntaggedDraws() : ParsedDraws();
        RunCommandList(command[1], command[2]);
        const uint32_t after = engine::Tagging() ? UntaggedDraws() : ParsedDraws();
        if (after - before >= gDumpDraws && !(gDumpAfter && --gDumpAfter)) {
          gDumpDraws = 0;
          DumpList(command);
        }
      } else {
        RunCommandList(command[1], command[2]);
      }
      if (PoisonLists()) Poison(command[1], command[2]);
      const auto callback = detailed && PerfAccum().cmd_lists == 1 ? PerfNowUs() : 0;
      gComplete(kP3d, false);
      if (PerfEnabled()) {
        auto& acc = PerfAccum();
        ++acc.cmd_lists;
        acc.cmd_bytes += command[2];
        if (detailed) {
          const auto done = PerfNowUs();
          if (acc.cmd_lists == 1) gFirstSubmit = gDequeuedStamp;
          if (acc.cmd_lists == 2) {
            gSecondCallback = done >= callback ? done - callback : 0;
            const auto end = cpu >= 0 ? PerfGpuCpuUs() : -1;
            if (cpu >= 0) List2Stages(true);
            gList2CpuUs = cpu >= 0 && end >= cpu ? end - cpu : -1;
          }
          acc.cmd_us += done - t0;
          if (acc.cmd_lists <= 4) {
            gListStarts[acc.cmd_lists - 1] = t0;
            gListEnds[acc.cmd_lists - 1] = done;
          } else if (acc.cmd_lists == 5) {
            gList5Submit = gDequeuedStamp;
            gList5Start = t0;
            gList5Done = done;
          }
        }
      }
      return;
    }
    case 2: {  // MemoryFill: buf0 start/value/end, buf1 start/value/end,
               // control0 | control1 << 16
      bool hit0 = false;
      bool hit1 = false;
      FillTargetsPair(command[1], command[2], command[3], command[7] & 0xFFFF,
                      command[4], command[5], command[6], command[7] >> 16,
                      &hit0, &hit1);
      if (command[1] && !hit0) {
        MemoryFill(command[1], command[2], command[3], command[7] & 0xFFFF);
      }
      if (command[4] && !hit1) {
        MemoryFill(command[4], command[5], command[6], command[7] >> 16);
      }
      // With both buffers set only PSC0 is raised.
      if (command[1]) {
        gComplete(kPsc0, false);
      } else if (command[4]) {
        gComplete(kPsc1, false);
      }
      if (detailed) PerfAccum().other_gsp_us += PerfNowUs() - t0;
      return;
    }
    case 3:
      if (!TransferFromTarget(command)) {
        DisplayTransfer(command);
      }
      gComplete(kPpf, true);
      if (detailed) PerfAccum().other_gsp_us += PerfNowUs() - t0;
      return;
    case 4:
      NoteDma(command[1], command[2], command[3] | 1u);  // odd size marks TextureCopy
      TextureCopy(command);
      gComplete(kPpf, false);
      if (detailed) PerfAccum().other_gsp_us += PerfNowUs() - t0;
      return;
    default:
      Fatal("unknown GSP command", command[0]);
  }
}

const char kVertex[] =
    "attribute vec2 a_pos;\n"
    "attribute vec2 a_uv;\n"
    "varying vec2 v_uv;\n"
    "void main() {\n"
    "  v_uv = a_uv;\n"
    "  gl_Position = vec4(a_pos, 0.0, 1.0);\n"
    "}\n";

const char kFragment[] =
    "precision mediump float;\n"
    "uniform sampler2D u_tex;\n"
    "varying vec2 v_uv;\n"
    "void main() {\n"
    "  gl_FragColor = texture2D(u_tex, v_uv);\n"
    "}\n";

GLuint Compile(GLenum type, const char* source) {
  const GLuint shader = glCreateShader(type);
  glShaderSource(shader, 1, &source, nullptr);
  glCompileShader(shader);
  GLint ok = 0;
  glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
  if (!ok) {
    char log[512];
    glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
    RDebug::Printf("OOT3D gpu shader log: %s", log);
    Fatal("compile present shader", type);
  }
  return shader;
}

// Both LCD framebuffers hold columns of 240 pixels, each bottom to top: 400
// columns for the top screen, 320 for the bottom one.
constexpr uint32_t kColumn = 240;
constexpr uint32_t kTopColumns = 400;
constexpr uint32_t kBottomColumns = 320;

struct Rect {
  int x, y, w, h;
};

// The window as the player sees it: always landscape. A portrait window is
// read with the device held sideways, its top to the left.
struct Layout {
  int window_w = 0;
  int window_h = 0;
  bool sideways = false;
  int view_w = 0;
  int view_h = 0;
  Rect top{};
  Rect bottom{};

  void Update(int width, int height) {
    window_w = width;
    window_h = height;
    sideways = height > width;
    view_w = sideways ? height : width;
    view_h = sideways ? width : height;
    top = Fit(kTopColumns, kColumn);
    bottom = Fit(kBottomColumns, kColumn);
  }

  Rect Fit(int w, int h) const {
    int fw = view_w;
    int fh = view_w * h / w;
    if (fh > view_h) {
      fh = view_h;
      fw = view_h * w / h;
    }
    return {(view_w - fw) / 2, (view_h - fh) / 2, fw, fh};
  }

  void Viewport(const Rect& r) const {
    if (sideways) {
      glViewport(view_h - r.y - r.h, view_w - r.x - r.w, r.h, r.w);
    } else {
      glViewport(r.x, view_h - r.y - r.h, r.w, r.h);
    }
  }

  // Window pixel to bottom-screen pixel; false outside the bottom screen.
  bool ToBottom(int x, int y, int* bx, int* by) const {
    const int vx = sideways ? y : x;
    const int vy = sideways ? view_h - 1 - x : y;
    if (vx < bottom.x || vy < bottom.y || vx >= bottom.x + bottom.w ||
        vy >= bottom.y + bottom.h) {
      return false;
    }
    *bx = (vx - bottom.x) * static_cast<int>(kBottomColumns) / bottom.w;
    *by = (vy - bottom.y) * static_cast<int>(kColumn) / bottom.h;
    return true;
  }
};

class Presenter {
 public:
  void Init() {
    program_ = glCreateProgram();
    glAttachShader(program_, Compile(GL_VERTEX_SHADER, kVertex));
    glAttachShader(program_, Compile(GL_FRAGMENT_SHADER, kFragment));
    glBindAttribLocation(program_, 0, "a_pos");
    glBindAttribLocation(program_, 1, "a_uv");
    glLinkProgram(program_);
    GLint ok = 0;
    glGetProgramiv(program_, GL_LINK_STATUS, &ok);
    if (!ok) {
      Fatal("link present program", 0);
    }
    glUseProgram(program_);
    glUniform1i(glGetUniformLocation(program_, "u_tex"), 0);
    pad_.Init(pixels_);
    if (PerfHudMode() > 0) {
      hud_.Init(pixels_);
    }
  }

  void SetHudLines(const char* line1, const char* line2) {
    std::snprintf(hud_line1_, sizeof(hud_line1_), "%s", line1 ? line1 : "");
    std::snprintf(hud_line2_, sizeof(hud_line2_), "%s", line2 ? line2 : "");
  }

  void Draw(const Layout& layout, const ScreenSource& top,
            const ScreenSource& bottom, const input::Controls& controls) {
    PrepareClientArrays();
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_SCISSOR_TEST);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glViewport(0, 0, layout.window_w, layout.window_h);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glUseProgram(program_);
    glActiveTexture(GL_TEXTURE0);
    for (int i = 2; i < MaxVertexAttribs(); ++i) {
      glDisableVertexAttribArray(i);
    }
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    DrawScreen(layout, layout.top, top, 0, kTopColumns);
    if (controls.Bottom()) {
      DrawScreen(layout, layout.bottom, bottom, 1, kBottomColumns);
    }
    glViewport(0, 0, layout.window_w, layout.window_h);
    pad_.Draw(controls, layout.sideways);
    if (PerfHudMode() > 0) {
      hud_.Draw(hud_line1_, hud_line2_, layout.sideways);
    }
    InvalidateGlState();
  }

 private:
  PadOverlay pad_;
  PerfHud hud_;
  char hud_line1_[64]{};
  char hud_line2_[64]{};
  static GLuint NewTexture(uint32_t columns) {
    GLuint texture;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, kColumn, columns, 0, GL_RGB,
                 GL_UNSIGNED_SHORT_5_6_5, nullptr);
    return texture;
  }

  void DrawScreen(const Layout& layout, const Rect& rect, const ScreenSource& source,
                  int slot, uint32_t columns) {
    if (!source.addr) {
      return;
    }
    GLuint texture = textures_[slot];
    bool flipped = true;
    if (!DisplayAlias(source.addr, &texture, &flipped)) {
      if (!Upload(source, textures_[slot], columns, slot == 0)) {
        return;
      }
      texture = textures_[slot];
    }
    layout.Viewport(rect);
    // Window corners to texel (u: along a column, bottom to top; v: column
    // index). A transfer without the flip flag keeps render order: lines reversed.
    const GLfloat v0 = flipped ? 0 : 1;
    const GLfloat v1 = 1 - v0;
    const GLfloat upright[] = {
        -1, 1,  1, v0,  // top left
        1,  1,  1, v1,  // top right
        -1, -1, 0, v0,  // bottom left
        1,  -1, 0, v1,  // bottom right
    };
    const GLfloat turned[] = {
        -1, 1,  0, v0,  // screen bottom left
        1,  1,  1, v0,  // screen top left
        -1, -1, 0, v1,  // screen bottom right
        1,  -1, 1, v1,  // screen top right
    };
    const GLfloat* quad = layout.sideways ? turned : upright;
    glBindTexture(GL_TEXTURE_2D, texture);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 16, quad);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 16, quad + 2);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  }

  bool Upload(const ScreenSource& source, GLuint& texture, uint32_t columns,
              bool top) {
    const uint32_t bpp = BytesPerPixel(source.format);
    if (source.stride < kColumn * bpp) {
      Fatal("framebuffer stride too small", source.stride);
    }
    const uint32_t length = source.stride * columns;
    const uint8_t* src = GuestPointer(source.addr, length);
    if (!texture) {
      // The top viewport is already clear. The bottom overlays live content.
      if (top && source.format == kRgb8 && source.stride == kColumn * 3 &&
          src[0] == 0 && std::memcmp(src, src + 1, length - 1) == 0) {
        return false;
      }
      texture = NewTexture(columns);
    }
    for (uint32_t col = 0; col < columns; ++col) {
      const uint8_t* s = src + col * source.stride;
      uint16_t* d = pixels_ + col * kColumn;
      for (uint32_t i = 0; i < kColumn; ++i, s += bpp) {
        d[i] = ToRgb565(source.format, s);
      }
    }
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, kColumn, columns, GL_RGB,
                    GL_UNSIGNED_SHORT_5_6_5, pixels_);
    return true;
  }

  static uint16_t ToRgb565(uint32_t format, const uint8_t* p) {
    uint32_t r, g, b;
    switch (format) {
      case kRgba8:
        r = p[3], g = p[2], b = p[1];
        break;
      case kRgb8:
        r = p[2], g = p[1], b = p[0];
        break;
      case kRgb565:
        return static_cast<uint16_t>(p[0] | p[1] << 8);
      case kRgb5a1: {
        const uint32_t v = p[0] | p[1] << 8;
        return static_cast<uint16_t>((v & 0xFFC0) | (v >> 1 & 0x1F));
      }
      case kRgba4: {
        const uint32_t v = p[0] | p[1] << 8;
        r = (v >> 12) * 17, g = (v >> 8 & 15) * 17, b = (v >> 4 & 15) * 17;
        break;
      }
      default:
        Fatal("unknown framebuffer format", format);
    }
    return static_cast<uint16_t>((r >> 3) << 11 | (g >> 2) << 5 | b >> 3);
  }

  GLuint program_ = 0;
  GLuint textures_[2] = {};  // software uploads of the top and bottom screens
  uint16_t pixels_[kColumn * kTopColumns];
};

struct FlushRange {
  uint32_t addr, size;
};
FlushRange gFlushes[64];
uint32_t gFlushCount = 0;

bool PopCommand(uint32_t* command) {
  gQueueLock.Wait();
  const bool any = gPresent.Pop(gCount);
  if (any) {
    for (uint32_t i = 0; i < gFlushCount; ++i) {
      gDirtyPages.Mark(gFlushes[i].addr, gFlushes[i].size);
    }
    gFlushCount = 0;
  }
  if (any) {
    gDequeuedStamp = gSubmitted[gHead];
    std::memcpy(command, gQueue[gHead], sizeof(gQueue[0]));
    gHead = (gHead + 1) % kQueueSlots;
    --gCount;
  }
  gQueueLock.Signal();
  return any;
}

bool TakePresent(ScreenSource* top, ScreenSource* bottom) {
  gQueueLock.Wait();
  if (!gPresent.Take()) {
    gQueueLock.Signal();
    return false;
  }
  if (PerfDetailed()) {
    if (gCount) ++PerfAccum().presents_with_backlog;
    PerfAccum().deferred_commands += gCount;
    static uint32_t previous = 0;
    const uint32_t gap = gPresentVBlank - previous;
    auto& acc = PerfAccum();
    if (gFrames && gap) ++acc.vblank_gaps[gap >= 4 ? 3 : gap - 1];
    if (gFrames && !gMerged && gap == 3 &&
        gOrder.submitted == 5 && gOrder.completed == 5) {
      ++acc.gap3_order;
      acc.gap3_submit2 += gOrder.BeforeSecond(gOrder.submit_tick, previous);
      acc.gap3_done2 += gOrder.BeforeSecond(gOrder.complete_tick, previous);
      if (gOrder.transfers) {
        ++acc.gap3_transfer;
        acc.gap3_transfer2 += gOrder.BeforeSecond(gOrder.transfer_tick, previous);
      }
    }
    if (gPreviousRequest && !gMerged && acc.cmd_lists == 5 &&
        gList5Done >= gPreviousRequest && gList5Done <= gPresentTime) {
      const auto elapsed = gList5Done - gPreviousRequest;
      if (gList5Submit >= gPreviousRequest && gList5Submit <= gList5Start &&
          gList5Start <= gList5Done) {
        auto& prefix = gap == 3 ? acc.late_prefix : acc.other_prefix;
        prefix.Record(gPreviousRequest, gList5Submit, gListStarts, gListEnds);
        auto& split = gap == 3 ? acc.late5 : acc.other5;
        split.First(gPreviousRequest, gFirstSubmit, gListStarts[0], gSwapEnd, gSecondCallback);
        if (gList2CpuUs >= 0 && gListStarts[1] >= gPreviousRequest &&
            gListEnds[1] >= gListStarts[1] && gListEnds[1] <= gList5Start) {
          const auto wall = gListEnds[1] - gListStarts[1];
          if (wall >= 33334) {
            ++acc.long_l2_n;
            acc.long_l2_wall_us += wall;
            acc.long_l2_cpu_us += gList2CpuUs;
            acc.long_l2_svcs += gList2Background.svcs;
            acc.long_l2_mixes += gList2Background.mixes;
            acc.long_l2_mix_us += gList2Background.mix_us;
          }
          ++split.cpu_samples;
          split.list2_wall_us += gListEnds[1] - gListStarts[1];
          split.list2_cpu_us += gList2CpuUs;
          split.tex_bytes += gList2TexBytes;
          split.vbo_bytes += gList2VboBytes;
          split.gap_bytes += gList2GapBytes;
          split.page_bytes += gList2PageBytes;
          split.periodic_bytes += gList2PeriodicBytes;
          for (int i = 0; i < 6; ++i) split.stages[i] += gList2Stages[i];
        }
        ++split.samples;
        split.submit_us += gList5Submit - gPreviousRequest;
        split.queue_us += gList5Start - gList5Submit;
        split.run_us += gList5Done - gList5Start;
      }
      ++acc.list5_samples;
      acc.list5_elapsed_us += elapsed;
      if (elapsed <= 33334) {
        ++acc.list5_by_33ms;
        if (gap == 3) ++acc.list5_gap3_by_33ms;
      }
    }
    gPreviousRequest = gPresentTime;
    gList5Done = 0;
    previous = gPresentVBlank;
    acc.merged_presents += gMerged;
    gMerged = 0;
    const uint64_t now = PerfNowUs();
    if (now >= gPresentTime) acc.present_queue_us += now - gPresentTime;
  }
  *top = gTop;
  *bottom = gBottom;
  // This wake may have covered both the present and the next batch.
  const bool wake = gCount && !gWorkPending;
  if (wake) gWorkPending = true;
  gQueueLock.Signal();
  if (wake) gWork.Signal();
  return true;
}

TInt GpuThread(TAny*) {
  TTime start;
  start.UniversalTime();
  gStartUs = start.Int64();
  auto window = display::WindowSurface::CreateUnique(
      "OoT3D", display::WindowSurfaceOptions{.multi_touch = true,
                                             .prefer_landscape = true});
  Check(window.status(), "create window");
  auto context = display::GlesWindowContext::CreateUnique(window->get(), 2);
  Check(context.status(), "create GLES2 context");
  gWindow = window->get();
  gContext = context->get();
  Check((*context)->MakeCurrent(), "make context current");
  Check((*context)->SetSwapInterval(0), "set swap interval");
  InitRenderer();
  if (SwitchBenchEnabled()) {
    RunSwitchBench();
    InvalidateGlState();
  }
  PerfInitOnGpuThread();
  SetGlAbortHandler(AbortOnGlError);
  auto presenter = new Presenter;
  presenter->Init();
  auto size = (*context)->SurfaceSize();
  Check(size.status(), "surface size");
  RDebug::Printf("OOT3D gpu window %dx%d", size->width, size->height);
  Layout layout;
  layout.Update(size->width, size->height);
  input::Controls controls;
  bool call_held = false;
  SetBottomVisible(controls.Bottom());
  presenter->Draw(layout, {}, {}, controls);
  Check((*context)->Swap(), "startup swap");
  CheckFrame("startup draw");
  gReady.Signal();
  uint32_t command[8];
  char hud_line1[64]{};
  char hud_line2[64]{};
  bool after_transfer = false;
  // Compose at the present request and swap once idle, so the next frame's
  // lists need not queue behind a blocking eglSwapBuffers (D107).
  bool swap_pending = false;
  uint64_t idle_swap_us = 0;  // swap time inside the wait, kept out of wait_us
  auto swap = [&] {
    const bool timed = PerfDetailed();
    const uint64_t swap_t0 = timed ? PerfNowUs() : 0;
    Check((*context)->Swap(), "swap");
    if (timed) {
      const uint64_t end = PerfNowUs();
      // Deferred swaps keep the compose time as the frame's swap end.
      if (!swap_pending) gSwapEnd = end;
      PerfAccum().swap_us += end - swap_t0;
    }
    swap_pending = false;
  };
  for (;;) {
    const bool detailed = PerfDetailed();
    const uint64_t wait_t0 = detailed ? PerfNowUs() : 0;
    if (swap_pending) {
      if (gWork.Wait(kIdleSwapUs) == KErrTimedOut) {
        if (PerfEnabled()) {
          auto& acc = PerfAccum();
          ++acc.swap.idle;
          acc.swap.early += acc.cmd_lists < 5;
        }
        const uint64_t t0 = detailed ? PerfNowUs() : 0;
        swap();
        if (detailed) idle_swap_us = PerfNowUs() - t0;
        gWork.Wait(kPollUs);
      }
    } else {
      gWork.Wait(kPollUs);
    }
    if (detailed) {
      auto& acc = PerfAccum();
      const uint64_t elapsed = PerfNowUs() - wait_t0 - idle_swap_us;
      idle_swap_us = 0;
      acc.wait_us += elapsed;
      if (after_transfer) {
        acc.post_transfer_wait_us += elapsed;
      } else if (!acc.cmd_lists) {
        acc.pre_cmd_wait_us += elapsed;
      } else {
        acc.after_list_us[acc.cmd_lists < 5 ? acc.cmd_lists - 1 : 4] += elapsed;
      }
    }
    gQueueLock.Wait();
    gWorkPending = false;
    gQueueLock.Signal();
    // Poll window events even when the guest keeps submitting commands.
    unsigned batch = 0;
    while (batch < 32 && PopCommand(command)) {
      ++batch;
      Execute(command);
      if ((command[0] & 0xFF) == 3) after_transfer = true;
      if ((command[0] & 0xFF) == 1) after_transfer = false;
    }
    ScreenSource top, bottom;
    if (batch < 32 && TakePresent(&top, &bottom)) {
      if (swap_pending) {
        if (PerfEnabled()) ++PerfAccum().swap.forced;
        swap();
      }
      const uint64_t pres_t0 = detailed ? PerfNowUs() : 0;
      presenter->Draw(layout, top, bottom, controls);
      if (detailed) PerfAccum().present_us += PerfNowUs() - pres_t0;
      swap_pending = true;
      // Lets the first list of the next frame record from this point.
      if (detailed) gSwapEnd = PerfNowUs();
      after_transfer = false;
      ++gFrames;
      if ((gFrames & 31u) == 0) {
        CheckFrame("present draw");
      }
      if (trace::threshold > 0) {
        const auto& a = PerfAccum();
        static int stable = 0;
        stable = a.cmd_lists == 5 && a.skipped_bottom &&
                         a.draws >= static_cast<unsigned>(trace::threshold) &&
                         !a.compiles && !a.tex_uploads
                     ? stable + 1 : 0;
        armed = stable >= 6 && (trace::threshold > 1 || requested);
      }
      EndFrame();
      if (PerfEnabled()) {
        PerfOnFrameEnd(hud_line1, sizeof(hud_line1), hud_line2,
                       sizeof(hud_line2));
        if (PerfHudMode() > 0 && (hud_line1[0] || hud_line2[0])) {
          presenter->SetHudLines(hud_line1, hud_line2);
        }
      }
    }
    if (batch == 32) {
      bool wake = false;
      gQueueLock.Wait();
      if ((gCount != 0 || gPresent.pending) && !gWorkPending) {
        gWorkPending = true;
        wake = true;
      }
      gQueueLock.Signal();
      if (wake) {
        gWork.Signal();
      }
    }
    const bool prev_bottom = controls.Bottom();
    const uint64_t poll_t0 = detailed ? PerfNowUs() : 0;
    for (;;) {
      auto polled = (*window)->PollInput();
      Check(polled.status(), "poll input");
      if (!*polled) {
        break;
      }
      const display::WindowInput& in = **polled;
      switch (in.kind) {
        case display::WindowInputKind::kKeyDown:
        case display::WindowInputKind::kKeyUp: {
          const bool down = in.kind == display::WindowInputKind::kKeyDown;
          if (in.scan_code == EStdKeyIncVolume ||
              in.scan_code == EStdKeyDecVolume) {
            if (down) {
              audio::VolumeKey(in.scan_code == EStdKeyIncVolume ? 1 : -1);
            }
          } else if (in.scan_code == EStdKeyYes) {
            if (down && !call_held && !in.repeats) controls.Toggle();
            call_held = down;
          } else if (in.scan_code == kOverlayKey) {
            if (down && in.repeats == 0) {
              controls.Toggle();
            }
          } else {
            input::Key(in.scan_code, down);
            if (detailed && down) PerfAccum().pad_mask |= input::Snapshot().buttons;
          }
          break;
        }
        case display::WindowInputKind::kPointerDown:
        case display::WindowInputKind::kPointerMove:
        case display::WindowInputKind::kPointerUp: {
          const int x = layout.sideways ? in.y : in.x;
          const int y = layout.sideways ? layout.view_h - 1 - in.x : in.y;
          const auto action = in.kind == display::WindowInputKind::kPointerDown
                                  ? input::Action::Down
                              : in.kind == display::WindowInputKind::kPointerUp
                                  ? input::Action::Up
                                  : input::Action::Move;
          if (trace::threshold == 1 && action == input::Action::Down &&
              x < layout.view_w / 10 && y < layout.view_h / 8) {
            requested = true;
            RDebug::Printf("OOT3D bench requested");
            break;
          }
          int bx = 0, by = 0;
          const bool on_lcd = layout.ToBottom(in.x, in.y, &bx, &by);
          controls.Pointer(action, in.pointer, x * 640 / layout.view_w,
                           y * 360 / layout.view_h, on_lcd, bx, by);
          if (detailed && in.kind == display::WindowInputKind::kPointerDown) {
            const auto pad = input::Snapshot();
            PerfAccum().pad_mask |= pad.buttons;
            if (pad.touch) ++PerfAccum().touch_events;
          }
          break;
        }
        case display::WindowInputKind::kCloseRequested:
          RDebug::Printf("OOT3D window close requested");
          gAborting.store(true, std::memory_order_relaxed);
          PerfClose();
          if (gContext) {
            gContext->Close();
          }
          if (gWindow) {
            gWindow->Close();
          }
          RProcess().Kill(KErrNone);
          return KErrNone;
        case display::WindowInputKind::kFocusGained:
          audio::VolumeFocus(true);
          if (detailed) PerfAccum().unfocused = 0;
          break;
        case display::WindowInputKind::kFocusLost:
          audio::VolumeFocus(false);
          call_held = false;
          controls.Cancel();
          input::ReleaseKeys();
          if (detailed) {
            auto& acc = PerfAccum();
            ++acc.focus_lost_n;
            acc.unfocused = 1;
          }
          break;
        case display::WindowInputKind::kDisplayChanged:
          call_held = false;
          controls.Cancel();
          input::ReleaseKeys();
          Check((*context)->RefreshSurface(), "refresh surface");
          size = (*context)->SurfaceSize();
          Check(size.status(), "surface size");
          layout.Update(size->width, size->height);
          RDebug::Printf("OOT3D gpu window %dx%d", size->width, size->height);
          break;
        default:
          break;
      }
    }
    if (detailed) PerfAccum().poll_us += PerfNowUs() - poll_t0;
    if (controls.Bottom() != prev_bottom) {
      SetBottomVisible(controls.Bottom());
    }
  }
}

}  // namespace

void SetCompletion(CompleteFn complete) { gComplete = complete; }

void Start() {
  if (gQueueLock.CreateLocal() != KErrNone || gWork.CreateLocal(0) != KErrNone ||
      gReady.CreateLocal(0) != KErrNone) {
    Fatal("GPU queue", 0);
  }
  StartHostThread(_L("gpu"), GpuThread, nullptr, 0x10000, EPriorityNormal);
}

void WaitReady() {
  gReady.Wait();
}

void NotifyFlush(uint32_t addr, uint32_t size) {
  if (!size || !gCacheMode) return;
  gQueueLock.Wait();
  if (gFlushCount == 64) {
    gFlushCount = 1;
    gFlushes[0] = {0, ~0u};
  } else {
    gFlushes[gFlushCount++] = {addr, size};
  }
  gQueueLock.Signal();
}

void Submit(const uint32_t* command) {
  if (gAborting.load(std::memory_order_relaxed)) {
    return;
  }
  gQueueLock.Wait();
  if (gCount == kQueueSlots) {
    Fatal("GPU queue full", command[0]);
  }
  const uint32_t slot = (gHead + gCount) % kQueueSlots;
  if (PerfDetailed() && (command[0] & 0xff) == 1) gSubmitted[slot] = PerfNowUs();
  std::memcpy(gQueue[slot], command,
              sizeof(gQueue[0]));
  ++gCount;
  const bool wake = !gWorkPending;
  gWorkPending = true;
  gQueueLock.Signal();
  if (wake) {
    gWork.Signal();
  }
}

void Present(const ScreenSource& top, const ScreenSource& bottom, uint32_t vblank,
             const FrameOrder& order) {
  if (gAborting.load(std::memory_order_relaxed)) {
    return;
  }
  gQueueLock.Wait();
  if (PerfDetailed()) {
    gOrder = order;
    gPresentVBlank = vblank;
    gPresentTime = PerfNowUs();
    if (gPresent.pending) ++gMerged;
  }
  gTop = top;
  gBottom = bottom;
  gPresent.Request(gCount);
  const bool wake = !gWorkPending;
  gWorkPending = true;
  gQueueLock.Signal();
  if (wake) {
    gWork.Signal();
  }
}

void EnableListDump(uint32_t draws, uint32_t after) {
  gDumpDraws = draws;
  gDumpAfter = after;
}

}  // namespace oot3d::gpu
