#include "cpu_profile.h"

#include <e32debug.h>
#include <e32std.h>
#include <f32file.h>

#include <atomic>
#include <cstdint>
#include <cstring>

#include "gpu/perf_stats.h"
#include "runtime.h"

extern "C" const char _GLOBAL_OFFSET_TABLE_[];

namespace oot3d::profile {
namespace {

using std::uint32_t;

// 16-byte little-endian records; tools/cpu_profile.py is the reader.
enum Kind : std::uint8_t {
  kSample = 0,
  kThread = 1,
  kAnchor = 2,   // a: exe code base, b: &Start, c: guest delta
  kTick = 3,     // a: t_ms, b: perf uptime ms, c: ticks
  kCallers = 4,  // follows a sample outside the exe: return addresses into it
  kModule = 5,   // thread: module index, a: ordinal 1 address, b: exe code size
  kExport = 6,   // thread: module index, a: ordinal, b: address
  kImport = 7,   // a: runtime address of a .got.plt slot, b: its value
};
struct Record {
  std::uint8_t kind;
  std::uint8_t thread;
  std::uint16_t weight;  // sample: CPU µs since the previous sample
  uint32_t a, b, c;      // sample: t_ms, pc, lr
};
static_assert(sizeof(Record) == 16);

constexpr int kMaxThreads = 32;
constexpr int kChunk = 4096;  // records per file write
constexpr TInt kPeriodUs = 1000;

struct Tracked {
  RThread thread;
  TThreadId id;
  std::int64_t cpu = 0;
  uint32_t stack_lo = 0, stack_hi = 0;
  bool open = false;
};

std::atomic<bool> gStop{false};
bool gStarted = false;
RThread gSampler;
int gDelay = 0;

class Sampler {
 public:
  TInt Run() {
    for (int i = 0; i < gDelay * 10; ++i) {
      if (gStop.load(std::memory_order_relaxed)) return KErrNone;
      User::After(100000);
    }
    if (fs_.Connect() != KErrNone) return KErrGeneral;
    _LIT(KPath, "E:\\oot3d\\profile.bin");
    fs_.MkDirAll(KPath);
    if (file_.Replace(fs_, KPath, EFileWrite) != KErrNone) {
      RDebug::Printf("OOT3D profile could not open E:\\oot3d\\profile.bin");
      fs_.Close();
      return KErrGeneral;
    }
    start_us_ = gpu::PerfNowUs();
    TProcessMemoryInfo info;
    if (RProcess().GetMemoryInfo(info) == KErrNone) {
      code_lo_ = info.iCodeBase;
      code_hi_ = info.iCodeBase + info.iCodeSize;
    }
    Push({kAnchor, 0, 2, code_lo_, reinterpret_cast<uint32_t>(&Start), gImage.delta});
    NoteModules();
    RDebug::Printf("OOT3D profile started");
    Scan();
    uint32_t ticks = 0;
    while (!gStop.load(std::memory_order_relaxed)) {
      User::AfterHighRes(kPeriodUs);
      SampleAll();
      if (++ticks % 1000 == 0) {
        Scan();
        const auto now = gpu::PerfNowUs();
        const auto perf = gpu::PerfStartUs();
        Push({kTick, 0, 0, Ms(now), perf ? static_cast<uint32_t>((now - perf) / 1000) : 0,
              ticks});
        // The app is usually killed from the task switcher, so Stop() may never
        // run: keep at most one second of samples in memory.
        Flush();
      }
    }
    Flush();
    file_.Close();
    fs_.Close();
    for (auto& t : threads_) {
      if (t.open) t.thread.Close();
    }
    RDebug::Printf("OOT3D profile stopped after %u records", written_);
    return KErrNone;
  }

 private:
  // Ordinal 1 of each DLL places driver and kernel-call PCs.
  void NoteModules() {
    _LIT(KGles, "libGLESv2.dll");
    _LIT(KEgl, "libEGL.dll");
    _LIT(KUser, "euser.dll");
    _LIT(KLibc, "libc.dll");
    const TDesC* const names[] = {&KGles, &KEgl, &KUser, &KLibc};
    for (std::uint8_t i = 0; i < 4; ++i) {
      RLibrary lib;
      if (lib.Load(*names[i]) != KErrNone) continue;
      const auto addr = reinterpret_cast<uint32_t>(lib.Lookup(1));
      Push({kModule, i, 0, addr, code_hi_ - code_lo_, 0});
      // Every export, so driver PCs resolve to the nearest named entry.
      int misses = 0;
      for (TInt ordinal = 1; ordinal < 8000 && misses < 256; ++ordinal) {
        const auto fn = reinterpret_cast<uint32_t>(lib.Lookup(ordinal));
        if (!fn) {
          ++misses;
          continue;
        }
        misses = 0;
        Push({kExport, i, 0, static_cast<uint32_t>(ordinal), fn, 0});
      }
      lib.Close();
    }
    // The loader fills .got.plt, which ends where .got starts, with the
    // addresses this EXE imports. The reader keeps only real slots.
    const auto got = reinterpret_cast<uint32_t>(_GLOBAL_OFFSET_TABLE_);
    for (uint32_t slot = got - 0x1000; slot < got; slot += 4) {
      if (slot >= code_lo_ && slot + 4 <= code_hi_) {
        const uint32_t value = *reinterpret_cast<const uint32_t*>(slot);
        Push({kImport, 0, 0, slot, value, 0});
      }
    }
  }

  bool InExe(uint32_t pc) const { return pc >= code_lo_ && pc < code_hi_; }

  uint32_t Ms(std::uint64_t us) const { return static_cast<uint32_t>((us - start_us_) / 1000); }

  void Push(const Record& r) {
    buffer_[used_++] = r;
    if (used_ == kChunk) Flush();
  }

  void Flush() {
    if (!used_) return;
    const TPtrC8 data(reinterpret_cast<const TUint8*>(buffer_), used_ * sizeof(Record));
    if (file_.Write(data) != KErrNone || file_.Flush() != KErrNone) {
      RDebug::Printf("OOT3D profile write failed; stopping");
      gStop.store(true, std::memory_order_relaxed);
    }
    written_ += used_;
    used_ = 0;
  }

  // Picks up threads created since the last scan, the guest's included.
  void Scan() {
    TFullName pattern = RProcess().FullName();
    pattern.Append(_L("::*"));
    TFindThread find(pattern);
    TFullName name;
    const TThreadId self = RThread().Id();
    while (find.Next(name) == KErrNone && count_ < kMaxThreads) {
      RThread thread;
      if (thread.Open(find) != KErrNone) continue;
      const TThreadId id = thread.Id();
      bool known = id == self;
      for (int i = 0; i < count_ && !known; ++i) known = threads_[i].id == id;
      if (known) {
        thread.Close();
        continue;
      }
      auto& t = threads_[count_];
      t.thread = thread;
      t.id = id;
      t.open = true;
      TTimeIntervalMicroSeconds cpu;
      t.cpu = thread.GetCpuTime(cpu) == KErrNone ? cpu.Int64() : 0;
      Record r{kThread, static_cast<std::uint8_t>(count_), 0, 0, 0, 0};
      const TPtrC short_name = thread.Name();
      auto* chars = reinterpret_cast<char*>(&r.a);
      for (int i = 0; i < 12 && i < short_name.Length(); ++i)
        chars[i] = static_cast<char>(short_name[i]);
      TThreadStackInfo stack;
      if (thread.StackInfo(stack) == KErrNone) {
        t.stack_lo = stack.iLimit;
        t.stack_hi = stack.iBase;
      }
      Push(r);
      ++count_;
    }
  }

  void SampleAll() {
    const uint32_t now = Ms(gpu::PerfNowUs());
    for (int i = 0; i < count_; ++i) {
      auto& t = threads_[i];
      if (!t.open) continue;
      TTimeIntervalMicroSeconds cpu;
      if (t.thread.GetCpuTime(cpu) != KErrNone || t.thread.ExitType() != EExitPending) {
        t.thread.Close();
        t.open = false;
        continue;
      }
      const std::int64_t delta = cpu.Int64() - t.cpu;
      if (delta <= 0) continue;
      t.cpu = cpu.Int64();
      TBuf8<128> ctx;
      t.thread.Context(ctx);
      if (ctx.Length() < 16 * 4) {
        // The emulator does not implement the call: record CPU time only.
        Push({kSample, static_cast<std::uint8_t>(i),
              static_cast<std::uint16_t>(delta > 0xFFFF ? 0xFFFF : delta), now, 0, 0});
        continue;
      }
      const auto* regs = reinterpret_cast<const uint32_t*>(ctx.Ptr());
      Push({kSample, static_cast<std::uint8_t>(i),
            static_cast<std::uint16_t>(delta > 0xFFFF ? 0xFFFF : delta), now, regs[15],
            regs[14]});
      if (!InExe(regs[15])) Callers(t, regs[13]);
    }
  }

  // Scans the preempted thread's stack (same process, so readable; it cannot
  // run while this higher-priority thread does) for return addresses.
  void Callers(const Tracked& t, uint32_t sp) {
    if (sp < t.stack_lo || sp >= t.stack_hi || !code_lo_) return;
    const uint32_t end = sp + 2048 < t.stack_hi ? sp + 2048 : t.stack_hi;
    uint32_t found[3] = {};
    int n = 0;
    for (uint32_t a = sp & ~3u; a < end && n < 3; a += 4) {
      const uint32_t v = *reinterpret_cast<const uint32_t*>(a);
      if (InExe(v)) found[n++] = v;
    }
    if (n) Push({kCallers, 0, 0, found[0], found[1], found[2]});
  }

  uint32_t code_lo_ = 0, code_hi_ = 0;
  RFs fs_;
  RFile file_;
  Record buffer_[kChunk];
  int used_ = 0;
  uint32_t written_ = 0;
  std::uint64_t start_us_ = 0;
  Tracked threads_[kMaxThreads];
  int count_ = 0;
};

TInt SamplerMain(TAny*) {
  CTrapCleanup* cleanup = CTrapCleanup::New();
  auto* sampler = new Sampler;
  const TInt err = sampler ? sampler->Run() : KErrNoMemory;
  delete sampler;
  delete cleanup;
  return err;
}

}  // namespace

void Start(int delay_s) {
  if (delay_s <= 0 || gStarted) return;
  gDelay = delay_s;
  if (gSampler.Create(_L("profile"), SamplerMain, 0x4000, 0x1000, 0x100000, nullptr) !=
      KErrNone) {
    Fatal("profile thread", 0);
  }
  gSampler.SetPriority(EPriorityRealTime);
  gStarted = true;
  gSampler.Resume();
}

bool Enabled() { return gStarted; }

void WriteInfo(const char* text) {
  if (!gStarted || !text) return;
  RFs fs;
  RFile file;
  _LIT(KPath, "E:\\oot3d\\gl_info.txt");
  if (fs.Connect() != KErrNone) return;
  if (file.Replace(fs, KPath, EFileWrite) == KErrNone) {
    const TInt err = file.Write(TPtrC8(reinterpret_cast<const TUint8*>(text),
                                       static_cast<TInt>(std::strlen(text))));
    if (err != KErrNone) RDebug::Printf("OOT3D gl_info write error %d", err);
    file.Close();
  }
  fs.Close();
}

void Stop() {
  if (!gStarted) return;
  gStarted = false;
  gStop.store(true, std::memory_order_relaxed);
  TRequestStatus status;
  gSampler.Logon(status);
  User::WaitForRequest(status);
  gSampler.Close();
}

}  // namespace oot3d::profile
