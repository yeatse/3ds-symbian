#include "audio/audio_out.h"

#include <atomic>
#include <cstdlib>
#include <span>

#include <e32base.h>
#include <e32debug.h>
#include <f32file.h>
#include <guest_pcm16.h>
#include <guest_volume_keys.h>
#include <mmf/common/mmffourcc.h>
#include <mmf/server/sounddevice.h>

#include "audio/dsp_core.h"
#include "audio/output_ring.h"
#include "audio/volume.h"
#include "runtime.h"
#include "crash_report.h"
#include "host_thread.h"
#include "input.h"

namespace oot3d::audio {

namespace {

Volume gVolume;

Refill gRefill = nullptr;
void* gRefillContext = nullptr;

class Player final : public MDevSoundObserver {
 public:
  static TInt Run(TAny* self) {
    auto* player = static_cast<Player*>(self);
    WatchFaults();
    oot3d_set_runfast();
    CTrapCleanup* cleanup = CTrapCleanup::New();
    if (!cleanup) {
      RDebug::Printf("OOT3D audio output: no cleanup stack, audio off");
      player->running_.store(false, std::memory_order_relaxed);
      return KErrNoMemory;
    }
    TRAPD(err, player->RunL());
    player->running_.store(false, std::memory_order_relaxed);
    if (err != KErrNone) {
      RDebug::Printf("OOT3D audio output stopped: %d, audio off", err);
    }
    delete cleanup;
    return err;
  }

  std::uint32_t Fill() const { return ring_.Fill(); }

  bool Ahead() const {
    return running_.load(std::memory_order_relaxed) && ring_.Ahead();
  }

  void Push(const std::int16_t (*frames)[2], std::size_t count) {
    if (running_.load(std::memory_order_relaxed)) {
      ring_.Push(frames, count);
    }
  }

 private:
  // RemCon delivers the volume keys on this thread; up is the L button.
  static void RemoteKey(void*, int direction, symbian::VolumeKeyAction action) {
    if (direction < 0) return;
    input::RemoteVolumeUp(action == symbian::VolumeKeyAction::kClick   ? input::RemoteAction::kClick
                          : action == symbian::VolumeKeyAction::kPress ? input::RemoteAction::kPress
                                                                       : input::RemoteAction::kRelease);
  }

  void ApplyVolume() {
    const int level = gVolume.Level();
    if (maximum_ <= 0 || applied_ == level) {
      return;
    }
    const int value = Volume::DeviceLevel(level, maximum_);
    device_->SetVolume(value);
    applied_ = level;
    RDebug::Printf("OOT3D game volume request=%d actual=%d max=%d", value,
                   device_->Volume(), maximum_);
  }

  TInt StartPlayback() {
    // SDK StartPcm16 resets DevSound to maximum on every start.
    applied_ = -1;
    ApplyVolume();
    TRAPD(err, device_->PlayInitL());
    applied_ = -1;  // Reapply before submitting the first buffer.
    return err;
  }

  void RunL() {
    CActiveScheduler* scheduler = new (ELeave) CActiveScheduler;
    CleanupStack::PushL(scheduler);
    CActiveScheduler::Install(scheduler);
    device_ = CMMFDevSound::NewL();
    CleanupStack::PushL(device_);
    device_->InitializeL(*this, TFourCC(KMMFFourCCCodePCM16), EMMFStatePlaying);
    CBase* listener = nullptr;
    TRAPD(key_error, listener = symbian::OpenVolumeKeyEventsL(RemoteKey, this));
    RDebug::Printf("OOT3D RemCon volume listener status=%d", key_error);
    if (listener) {
      CleanupStack::PushL(listener);
    }
    CActiveScheduler::Start();
    if (listener) {
      CleanupStack::PopAndDestroy(listener);
    }
    CleanupStack::PopAndDestroy(device_);
    device_ = nullptr;
    CActiveScheduler::Install(nullptr);
    CleanupStack::PopAndDestroy(scheduler);
  }

  void Fail(const char* what, TInt err) {
    running_.store(false, std::memory_order_relaxed);
    RDebug::Printf("OOT3D audio output %s failed: %d, audio off", what, err);
    CActiveScheduler::Stop();
  }

  void InitializeComplete(TInt err) override {
    if (err != KErrNone) {
      Fail("initialize", err);
      return;
    }
    const int rates[] = {32000, 48000, 44100, 22050, 16000};
    err = symbian::ConfigurePcm16(device_, rates, &format_);
    if (err != KErrNone) {
      Fail("configure", err);
      return;
    }
    maximum_ = device_->MaxVolume();
    if (maximum_ <= 0) {
      Fail("volume range", KErrNotSupported);
      return;
    }
    step_ = static_cast<double>(kSampleRate) / format_.rate;
    RDebug::Printf("OOT3D audio output %d Hz, %d channels", format_.rate, format_.channels);
    err = StartPlayback();
    if (err != KErrNone) {
      Fail("start", err);
    }
  }

  void BufferToBeFilled(CMMFBuffer* buffer) override {
    ApplyVolume();
    std::span<std::int16_t> out = symbian::RequestPcm16Samples(buffer, format_.channels);
    const std::size_t frames = out.size() / format_.channels;
    const std::uint32_t fill = ring_.Fill();
    if (!buffers_) {
      RDebug::Printf("OOT3D audio output buffer %u frames", static_cast<unsigned>(frames));
    }
    const auto missing = ring_.Missing(frames, step_);
    if (missing && gRefill) {
      gRefill(gRefillContext, Ring::RefillTarget(frames, step_));
    }
    ring_.Render(out, format_.channels, step_);
    // Compare adjacent samples at buffer joins with the same channel inside.
    if (frames >= 2) {
      for (int c = 0; c < format_.channels; ++c) {
        const int first = out[c];
        const int second = out[format_.channels + c];
        const int last = out[(frames - 1) * format_.channels + c];
        if (have_tail_) {
          joins_ += std::abs(first - tail_[c]);
          inside_ += std::abs(second - first);
          ++pairs_;
        }
        tail_[c] = last;
        if (first != 0 || last != 0) {
          ++active_channels_;
        }
      }
      have_tail_ = true;
    }
    if (++buffers_ % 1024 == 0 || (buffers_ <= 1024 && buffers_ % 64 == 0)) {
      RDebug::Printf(
          "OOT3D audio output buffers=%u underruns=%u overruns=%u fill=%u "
          "priming=%u",
          buffers_, ring_.Underruns(), ring_.Overruns(), fill, ring_.Priming());
      if (pairs_) {
        RDebug::Printf(
            "OOT3D pcm pairs=%u active_edges=%u mean_delta_join=%u inside=%u",
            pairs_, active_channels_, joins_ / pairs_, inside_ / pairs_);
      }
      pairs_ = joins_ = inside_ = active_channels_ = 0;
    }
    symbian::SubmitPcm16(device_, buffer, out.size());
  }

  void PlayError(TInt err) override {
    RDebug::Printf("OOT3D audio PlayError %d", err);
    if (err == KErrUnderflow) {
      err = StartPlayback();
      if (err == KErrNone) return;
    }
    Fail("play", err);
  }

  void ToneFinished(TInt) override {}
  void BufferToBeEmptied(CMMFBuffer*) override {}
  void RecordError(TInt) override {}
  void ConvertError(TInt) override {}
  void DeviceMessage(TUid, const TDesC8&) override {}

  int maximum_ = 0, applied_ = -1;
  CMMFDevSound* device_ = nullptr;
  symbian::Pcm16Format format_;
  std::atomic<bool> running_{true};
  Ring ring_;
  double step_ = 1.0;
  std::uint32_t buffers_ = 0;
  bool have_tail_ = false;
  int tail_[2] = {};
  std::uint32_t pairs_ = 0;
  std::uint32_t joins_ = 0;
  std::uint32_t inside_ = 0;
  std::uint32_t active_channels_ = 0;
};

Player* gPlayer = nullptr;

// Written from the producer thread, which owns the file server session.
class Dump {
 public:
  explicit Dump(int seconds)
      : remaining_(static_cast<std::uint32_t>(seconds) * kSampleRate) {}

  void Write(const std::int16_t (*frames)[2], std::size_t count) {
    if (!remaining_) {
      return;
    }
    if (!open_) {
      Open();
    }
    const std::uint32_t take = count < remaining_ ? static_cast<std::uint32_t>(count) : remaining_;
    remaining_ -= take;
    const TInt err = file_.Write(TPtrC8(reinterpret_cast<const TUint8*>(frames), take * 4));
    if (err != KErrNone) {
      Fatal("write audio dump", err);
    }
    if (!remaining_) {
      file_.Close();
      fs_.Close();
      RDebug::Printf("OOT3D audio dump complete");
    }
  }

 private:
  void Open() {
    _LIT(KPath, "E:\\oot3d\\audio.raw");
    TInt err = fs_.Connect();
    if (err == KErrNone) {
      err = file_.Replace(fs_, KPath, EFileWrite);
    }
    if (err != KErrNone) {
      Fatal("open audio dump", err);
    }
    open_ = true;
  }

  std::uint32_t remaining_;
  bool open_ = false;
  RFs fs_;
  RFile file_;
};

Dump* gDump = nullptr;

}  // namespace

void SetVolume(int level) { gVolume.Set(level); }

int VolumeLevel() { return gVolume.Level(); }

static void StartOutput() {
  auto* player = new Player;
  _LIT(KName, "dsp-out");
  RThread thread;
  // The thread shares this heap: the ring lives in it.
  const TInt err = thread.Create(KName, Player::Run, 0x4000, nullptr, player);
  if (err != KErrNone) {
    delete player;
    RDebug::Printf("OOT3D audio output thread: %d, audio off", err);
    return;
  }
  gPlayer = player;
  thread.SetPriority(EPriorityMore);
  thread.Resume();
  thread.Close();
}

bool OutputAhead() {
  return gPlayer && gPlayer->Ahead();
}

std::uint32_t OutputFill() {
  return gPlayer->Fill();
}

void SetRefill(Refill refill, void* context) {
  // The dump owns a file server session local to the tick thread.
  if (!gDump) {
    gRefill = refill;
    gRefillContext = context;
  }
}

void EnableDump(int seconds) { gDump = new Dump(seconds); }

void PushOutput(const std::int16_t (*frames)[2], std::size_t count) {
  if (gDump) {
    gDump->Write(frames, count);
  }
  // The DSP runs through a long silent boot before the first sound.
  static bool attempted = false;
  if (!attempted) {
    for (std::size_t i = 0; i < count; ++i) {
      if (frames[i][0] || frames[i][1]) {
        attempted = true;
        StartOutput();
        break;
      }
    }
  }
  if (gPlayer) {
    gPlayer->Push(frames, count);
  }
}

}  // namespace oot3d::audio
