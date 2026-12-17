// dsp::DSP: the audio pipe handshake and an
// audio-frame thread that mixes the shared memory regions and plays the
// result. Protocol and DSP RAM layout follow Citra/Azahar's HLE DSP.

#include <e32debug.h>
#include <hal.h>

#include <atomic>

#include "audio/audio_out.h"
#include "audio/dsp_core.h"
#include "gpu/gpu.h"
#include "gpu/perf_stats.h"
#include "hle/ipc.h"
#include "runtime.h"
#include "stack_tls.h"
#include "crash_report.h"
#include "host_thread.h"

namespace oot3d {

namespace {

std::atomic<uint32_t> gRefills{0};
std::atomic<uint32_t> gRefillTimeouts{0};
std::atomic<uint32_t> gSkipped{0};
std::atomic<uint32_t> gMixCount{0};
std::atomic<uint32_t> gInterruptCount{0};
std::atomic<uint32_t> gRegionPair{0};
std::atomic<uint32_t> gDspPhase{0};

constexpr TInt kDspRamSize = 0x80000;
constexpr uint32_t kDspRamProcessOffset = 0x40000;  // DSP word 0 -> byte
constexpr TInt kAudioFrameUs = 4889;  // 160 samples at 32728 Hz
constexpr uint32_t kPipeAudio = 2;
constexpr uint32_t kPipes = 8;
constexpr uint32_t kInterruptPipe = 2;
constexpr uint32_t kRegion0 = 0x50000;  // byte offsets in DSP RAM
constexpr uint32_t kRegion1 = 0x70000;
constexpr int64_t kMaxCatchUpFrames = 64;
// Allow DevSound to finish asynchronous initialization, but keep the game
// running if a device stops requesting buffers altogether.
constexpr unsigned kDeviceStallTicks = 5000000 / kAudioFrameUs;

const uint8_t* ReadPhysical(uint32_t paddr, uint32_t size) {
  return gpu::PhysicalPointer(paddr, size);
}

void ReportUnsupported(const char* what, uint32_t value) {
  static const char* seen[16];
  for (const char*& s : seen) {
    if (s == what) {
      return;
    }
    if (!s) {
      s = what;
      RDebug::Printf("OOT3D %s (0x%x)", what, value);
      return;
    }
  }
}

// DSP word addresses of the shared structures in region 0, in the order the
// application expects them on the audio pipe.
constexpr uint16_t kStructAddresses[] = {
    0xBFFF,  // frame_counter
    0x9E92,  // source_configurations
    0x8680,  // source_statuses
    0xA792,  // adpcm_coefficients
    0x9430,  // dsp_configuration
    0x8400,  // dsp_status
    0x8540,  // final_samples
    0x9492,  // intermediate_mix_samples
    0x8710,  // compressor
    0x8410,  // dsp_debug
    0xA912,  // surround_special_filter
    0xAA12,  // surround_speaker_fir
    0xAAD2,  // surround_headphone_fir
    0xAC52,  // surround_speaker_iir
    0xAC5C,  // surround_headphone_iir
};

class Dsp : public Service {
 public:
  Dsp() : Service("dsp::DSP"), core_(ReadPhysical, ReportUnsupported) {
    if (ram_.CreateLocal(kDspRamSize, kDspRamSize) != KErrNone) {
      Fatal("DSP RAM", 0);
    }
    Mem::FillZ(ram_.Base(), kDspRamSize);
    if (mixer_lock_.CreateLocal() != KErrNone) {
      Fatal("DSP mixer lock", 0);
    }
    // Half-rate mixing: on the 808 nobody heard the top octave go, and it
    // saves about a sixth of the mixing time.
    core_.SetLite(true);
    semaphore_event_ = new KEvent(KEvent::kOneShot);
    semaphore_event_->AddRef();
  }

  void Handle(uint32_t* cmd) override {
    const uint32_t id = cmd[0] >> 16;
    switch (id) {
      case 0x0001:  // RecvData(register): 1 until the DSP is on
        cmd[0] = Header(0x1, 2, 0);
        cmd[1] = kResultSuccess;
        cmd[2] = on_ ? 0 : 1;
        return;
      case 0x0002:  // RecvDataIsReady(register)
        cmd[0] = Header(0x2, 2, 0);
        cmd[1] = kResultSuccess;
        cmd[2] = 1;
        return;
      case 0x0007:  // SetSemaphore(value)
      case 0x0012:  // UnloadComponent
      case 0x0013:  // FlushDataCache(addr, size, process)
      case 0x0014:  // InvalidateDataCache(addr, size, process)
      case 0x0017:  // SetSemaphoreMask(mask)
        cmd[0] = Header(id, 1, 0);
        cmd[1] = kResultSuccess;
        return;
      case 0x000C: {  // ConvertProcessAddressFromDspDram(addr)
        const uint32_t addr = cmd[1];
        cmd[0] = Header(0xC, 2, 0);
        cmd[1] = kResultSuccess;
        cmd[2] = reinterpret_cast<uint32_t>(ram_.Base()) + kDspRamProcessOffset + (addr << 1);
        return;
      }
      case 0x000D:  // WriteProcessPipe(channel, size, data)
        WritePipe(cmd[1], cmd[2], reinterpret_cast<const uint8_t*>(cmd[4]));
        cmd[0] = Header(0xD, 1, 0);
        cmd[1] = kResultSuccess;
        return;
      case 0x000F:  // GetPipeReadableSize(channel, peer)
        cmd[0] = Header(0xF, 2, 0);
        cmd[1] = kResultSuccess;
        cmd[2] = cmd[1] < kPipes ? Readable(cmd[1]) : 0;
        return;
      case 0x0010:  // ReadPipeIfPossible(channel, peer, size)
        ReadPipe(cmd);
        return;
      case 0x0011:  // LoadComponent(size, prog mask, data mask, buffer)
        cmd[0] = Header(0x11, 2, 2);
        cmd[2] = 1;  // loaded
        cmd[3] = cmd[4];
        cmd[4] = cmd[5];
        cmd[1] = kResultSuccess;
        return;
      case 0x0015:  // RegisterInterruptEvents(interrupt, channel, event)
        RegisterInterrupt(cmd[1], cmd[2], cmd[4]);
        cmd[0] = Header(0x15, 1, 0);
        cmd[1] = kResultSuccess;
        return;
      case 0x0016:  // GetSemaphoreEventHandle
        cmd[0] = Header(0x16, 1, 2);
        cmd[1] = kResultSuccess;
        cmd[2] = kCopyHandleDesc;
        cmd[3] = CreateHandle(semaphore_event_);
        return;
      case 0x001F:  // GetHeadphoneStatus
        cmd[0] = Header(0x1F, 2, 0);
        cmd[1] = kResultSuccess;
        cmd[2] = 0;
        return;
      default:
        Unknown(cmd);
    }
  }

 private:
  uint32_t Readable(uint32_t pipe) const { return pipe_size_[pipe] - pipe_read_[pipe]; }

  void WritePipe(uint32_t channel, uint32_t size, const uint8_t* data) {
    if (channel != kPipeAudio || size < 4) {
      RDebug::Printf("OOT3D dsp pipe write channel=%u size=%u", channel, size);
      Fatal("unsupported DSP pipe write", channel);
    }
    // Bytes 2-3 are stack garbage on hardware too.
    const uint8_t state = data[0];
    RDebug::Printf("OOT3D dsp audio pipe state=%u", state);
    if (state == 0 || state == 2) {  // Initialize, Wakeup
      mixer_lock_.Wait();
      if (state == 0) {
        Mem::FillZ(ram_.Base(), kDspRamSize);
        core_.Reset();
      }
      uint16_t* out = reinterpret_cast<uint16_t*>(pipe_[kPipeAudio]);
      out[0] = sizeof(kStructAddresses) / sizeof(kStructAddresses[0]);
      Mem::Copy(out + 1, kStructAddresses, sizeof(kStructAddresses));
      pipe_size_[kPipeAudio] = sizeof(kStructAddresses) + 2;
      pipe_read_[kPipeAudio] = 0;
      on_ = true;
      mixer_lock_.Signal();
      StartTicks();
      Signal(kPipeAudio);
    } else if (state == 1 || state == 3) {  // Shutdown, Sleep
      mixer_lock_.Wait();
      on_ = false;
      mixer_lock_.Signal();
    } else {
      Fatal("unknown DSP state change", state);
    }
  }

  void ReadPipe(uint32_t* cmd) {
    const uint32_t channel = cmd[1];
    const uint32_t size = cmd[3] & 0xFFFF;
    const uint32_t* receive = IpcBuffer() + 0x40;  // TLS + 0x180
    if (channel >= kPipes || (receive[0] & 0xF) != 2 ||
        (receive[0] >> 14) < size) {
      Fatal("ReadPipeIfPossible arguments", channel);
    }
    uint32_t got = 0;
    if (Readable(channel) >= size) {
      Mem::Copy(reinterpret_cast<TAny*>(receive[1]),
                pipe_[channel] + pipe_read_[channel], size);
      pipe_read_[channel] += size;
      got = size;
    }
    cmd[0] = Header(0x10, 2, 2);
    cmd[1] = kResultSuccess;
    cmd[2] = got;
    cmd[3] = got << 14 | 2;
    cmd[4] = receive[1];
  }

  void RegisterInterrupt(uint32_t interrupt, uint32_t channel,
                         uint32_t handle) {
    if (interrupt != kInterruptPipe || channel >= kPipes) {
      RDebug::Printf("OOT3D dsp interrupt=%u channel=%u", interrupt, channel);
      Fatal("unsupported DSP interrupt registration", interrupt);
    }
    KEvent* event = handle ? Get<KEvent>(handle, KType::kEvent) : nullptr;
    if (handle && !event) {
      Fatal("DSP interrupt without an event", handle);
    }
    if (event) {
      event->AddRef();
    }
    if (events_[channel]) {
      events_[channel]->Release();
    }
    events_[channel] = event;
  }

  // Called with the kernel lock held.
  void Signal(uint32_t pipe) {
    if (events_[pipe]) {
      events_[pipe]->Signal();
    }
  }

  // Only one event may be pending while the dispatcher queues for the lock.
  static TInt InterruptThread(TAny* self) {
    auto* dsp = static_cast<Dsp*>(self);
    WatchFaults();
    oot3d_set_runfast();
    for (;;) {
      dsp->interrupt_ready_.Wait();
      Lock();
      dsp->pending_.store(false, std::memory_order_release);
      if (dsp->on_ && dsp->events_[kPipeAudio]) {
        dsp->Signal(kPipeAudio);
        ++gInterruptCount;
      }
      Unlock();
    }
  }

  // Device pacing must not wait for guest kernel work.
  static TInt TickThread(TAny* self) {
    auto* dsp = static_cast<Dsp*>(self);
    TTime start;
    start.UniversalTime();
    int64_t frames = 0;
    unsigned paced = 0;
    uint64_t ticks = 0;
    WatchFaults();
    oot3d_set_runfast();
    for (;;) {
      gDspPhase.store(1, std::memory_order_relaxed);
      User::AfterHighRes(kAudioFrameUs);
      if (gpu::PerfDetailed() && (++ticks % 20u) == 0u) {
        TTimeIntervalMicroSeconds cpu;
        if (RThread().GetCpuTime(cpu) == KErrNone && cpu.Int64() >= 0) {
          gpu::PerfSetDspCpuUs(cpu.Int64());
        }
      }
      TTime now;
      now.UniversalTime();
      const int64_t due = now.MicroSecondsFrom(start).Int64() * audio::kSampleRate /
                          (audio::kFrameSamples * 1000000);
      const auto assisted = dsp->credit_.exchange(0, std::memory_order_relaxed);
      if (due > frames) {
        frames += due - frames < assisted ? due - frames : assisted;
      }
      if (due - frames > kMaxCatchUpFrames) {
        gSkipped.fetch_add(static_cast<uint32_t>(due - frames - kMaxCatchUpFrames));
        frames = due - kMaxCatchUpFrames;
      }
      bool mixed = false;
      while (frames < due) {
        // Rebase on device stalls. Never discard already mixed samples.
        const bool ahead = audio::OutputAhead();
        if (ahead && paced < kDeviceStallTicks) {
          frames = due;
          ++paced;
          if (paced == kDeviceStallTicks) {
            RDebug::Printf("OOT3D dsp device stalled, resuming free run");
          }
          break;
        }
        if (!ahead) {
          paced = 0;
        }
        ++frames;
        gDspPhase.store(2, std::memory_order_relaxed);
        dsp->mixer_lock_.Wait();
        mixed |= dsp->MixLocked();
        dsp->mixer_lock_.Signal();
      }
      gDspPhase.store(5, std::memory_order_relaxed);
      if (mixed && !dsp->pending_.exchange(true, std::memory_order_acq_rel)) {
        dsp->interrupt_ready_.Signal();
      }
    }
  }

  // Bound priority inversion to one tick. Never take the guest kernel lock.
  static void Refill(void* context, uint32_t needed) {
    auto* dsp = static_cast<Dsp*>(context);
    const TInt err = dsp->mixer_lock_.Wait(kAudioFrameUs);
    if (err == KErrTimedOut) {
      ++gRefillTimeouts;
      return;
    }
    if (err != KErrNone) {
      Fatal("DSP refill lock", err);
    }
    constexpr uint32_t n = audio::kFrameSamples;
    // The producer may have published a block while we waited.
    const uint32_t available = audio::OutputFill();
    const uint32_t requested = needed > available ? (needed - available + n - 1) / n : 0;
    uint32_t mixed = 0;
    while (mixed < requested && mixed < 64 && dsp->MixLocked()) {
      ++mixed;
    }
    dsp->credit_.fetch_add(mixed, std::memory_order_relaxed);
    gRefills.fetch_add(mixed, std::memory_order_relaxed);
    dsp->mixer_lock_.Signal();
    if (mixed && !dsp->pending_.exchange(true, std::memory_order_acq_rel)) {
      dsp->interrupt_ready_.Signal();
    }
  }

  bool MixLocked() {
    const bool on = on_;
    if (on) {
      uint8_t* ram = ram_.Base();
      gDspPhase.store(3, std::memory_order_relaxed);
      auto counter = [ram](uint32_t region) {
        return *reinterpret_cast<const uint16_t*>(ram + region + audio::kRegionFrameCounter);
      };
      gRegionPair.store((uint32_t{counter(kRegion0)} << 16) | counter(kRegion1),
                        std::memory_order_relaxed);
      if (gpu::PerfEnabled() && counter_hz_ > 0) {
        const uint32_t t0 = User::FastCounter();
        core_.Tick(ram + kRegion0, ram + kRegion1, frame_);
        // Whole microseconds of the running total, so short mixes still count.
        mix_ticks_ += User::FastCounter() - t0;
        const uint64_t us = mix_ticks_ * 1000000u / static_cast<uint32_t>(counter_hz_);
        gpu::PerfRecordDspMix(static_cast<uint32_t>(us - mix_us_));
        mix_us_ = us;
      } else {
        core_.Tick(ram + kRegion0, ram + kRegion1, frame_);
      }
      ++gMixCount;
      gDspPhase.store(4, std::memory_order_relaxed);
      audio::PushOutput(frame_, audio::kFrameSamples);
    }
    return on;
  }

  void StartTicks() {
    if (ticking_) {
      return;
    }
    ticking_ = true;
    if (HAL::Get(HALData::EFastCounterFrequency, counter_hz_) != KErrNone) {
      counter_hz_ = 0;
    }
    RDebug::Printf("OOT3D dsp fast counter %d Hz", counter_hz_);
    audio::SetRefill(Refill, this);
    if (interrupt_ready_.CreateLocal(0) != KErrNone) {
      Fatal("DSP interrupt semaphore", 0);
    }
    _LIT(KInterrupt, "dsp-irq");
    RThread thread;
    if (thread.Create(KInterrupt, InterruptThread, 0x2000, nullptr, this) != KErrNone) {
      Fatal("DSP interrupt thread", 0);
    }
    thread.SetPriority(EPriorityMore);
    thread.Resume();
    thread.Close();
    _LIT(KName, "dsp-frame");
    if (thread.Create(KName, TickThread, 0x2000, nullptr, this) != KErrNone) {
      Fatal("DSP frame thread", 0);
    }
    // Let the mixer finish its short critical section before the next device request.
    thread.SetPriority(EPriorityMuchMore);
    thread.Resume();
    thread.Close();
  }

  RSemaphore interrupt_ready_;
  std::atomic<uint32_t> credit_{0};
  std::atomic<bool> pending_{false};
  RChunk ram_;
  RMutex mixer_lock_;  // core_, on_ and DSP RAM resets; taken inside the kernel lock
  audio::Core core_;
  audio::StereoFrame frame_ = {};
  KEvent* semaphore_event_;
  KEvent* events_[kPipes] = {};
  uint8_t pipe_[kPipes][64] = {};
  uint32_t pipe_size_[kPipes] = {};
  uint32_t pipe_read_[kPipes] = {};
  bool on_ = false;
  bool ticking_ = false;
  TInt counter_hz_ = 0;
  uint64_t mix_ticks_ = 0;  // FastCounter ticks inside Core::Tick
  uint64_t mix_us_ = 0;
};

}  // namespace

void DumpDspProgress() {
  RDebug::Printf("OOT3D dsp mixes=%u interrupts=%u regions=0x%08x phase=%u skipped=%u refills=%u timeouts=%u",
                 gMixCount.load(), gInterruptCount.load(), gRegionPair.load(), gDspPhase.load(),
                 gSkipped.load(), gRefills.load(), gRefillTimeouts.load());
}

Service* NewDspService() { return new Dsp; }

}  // namespace oot3d
