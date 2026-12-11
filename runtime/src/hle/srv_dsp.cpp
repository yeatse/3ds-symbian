// dsp::DSP as an M2 shell (SPEC M2 task 3): the audio pipe handshake and a
// periodic audio-frame interrupt, no mixing. Protocol and DSP RAM layout
// follow Citra/Azahar's HLE DSP.

#include <e32debug.h>

#include "hle/ipc.h"
#include "runtime.h"
#include "stack_tls.h"

namespace oot3d {

namespace {

constexpr TInt kDspRamSize = 0x80000;
constexpr uint32_t kDspRamProcessOffset = 0x40000;  // DSP word 0 -> byte
constexpr TInt kAudioFrameUs = 4889;  // 160 samples at 32728 Hz
constexpr uint32_t kPipeAudio = 2;
constexpr uint32_t kPipes = 8;
constexpr uint32_t kInterruptPipe = 2;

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
  Dsp() : Service("dsp::DSP") {
    if (ram_.CreateLocal(kDspRamSize, kDspRamSize) != KErrNone) {
      Fatal("DSP RAM", 0);
    }
    Mem::FillZ(ram_.Base(), kDspRamSize);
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
      case 0x000C:  // ConvertProcessAddressFromDspDram(addr)
        cmd[0] = Header(0xC, 2, 0);
        cmd[1] = kResultSuccess;
        cmd[2] = reinterpret_cast<uint32_t>(ram_.Base()) +
                 kDspRamProcessOffset + (cmd[1] << 1);
        return;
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
      if (state == 0) {
        Mem::FillZ(ram_.Base(), kDspRamSize);
      }
      uint16_t* out = reinterpret_cast<uint16_t*>(pipe_[kPipeAudio]);
      out[0] = sizeof(kStructAddresses) / sizeof(kStructAddresses[0]);
      Mem::Copy(out + 1, kStructAddresses, sizeof(kStructAddresses));
      pipe_size_[kPipeAudio] = sizeof(kStructAddresses) + 2;
      pipe_read_[kPipeAudio] = 0;
      on_ = true;
      StartTicks();
      Signal(kPipeAudio);
    } else if (state == 1 || state == 3) {  // Shutdown, Sleep
      on_ = false;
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

  static TInt TickThread(TAny* self) {
    auto* dsp = static_cast<Dsp*>(self);
    for (;;) {
      User::AfterHighRes(kAudioFrameUs);
      Lock();
      if (dsp->on_) {
        dsp->Signal(kPipeAudio);
      }
      Unlock();
    }
  }


  void StartTicks() {
    if (ticking_) {
      return;
    }
    ticking_ = true;
    _LIT(KName, "dsp-frame");
    RThread thread;
    if (thread.Create(KName, TickThread, 0x2000, nullptr, this) != KErrNone) {
      Fatal("DSP frame thread", 0);
    }
    thread.SetPriority(EPriorityMore);
    thread.Resume();
    thread.Close();
  }

  RChunk ram_;
  KEvent* semaphore_event_;
  KEvent* events_[kPipes] = {};
  uint8_t pipe_[kPipes][64] = {};
  uint32_t pipe_size_[kPipes] = {};
  uint32_t pipe_read_[kPipes] = {};
  bool on_ = false;
  bool ticking_ = false;
};

}  // namespace

Service* NewDspService() { return new Dsp; }

}  // namespace oot3d
