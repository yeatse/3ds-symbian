#include "audio/audio_out.h"

#include <e32base.h>
#include <e32debug.h>
#include <f32file.h>
#include <mmf/common/mmffourcc.h>
#include <mmf/server/sounddevice.h>

#include <atomic>
#include <span>

#include <guest_pcm16.h>

#include "audio/dsp_core.h"
#include "runtime.h"

namespace oot3d::audio {

namespace {

constexpr std::uint32_t kRingFrames = 1u << 15;  // 1 s at the DSP rate
constexpr std::uint32_t kRingMask = kRingFrames - 1;
// The DSP clock and the device clock drift apart; the resampler steers the
// ring towards one device buffer plus this margin, changing the step by at
// most 0.5%.
constexpr std::uint32_t kFillMargin = 4096;

class Ring {
 public:
  void Push(const std::int16_t (*frames)[2], std::size_t count) {
    const std::uint32_t head = head_.load(std::memory_order_relaxed);
    const std::uint32_t tail = tail_.load(std::memory_order_acquire);
    if (head - tail + count > kRingFrames) {
      ++overruns_;
      return;
    }
    for (std::size_t i = 0; i < count; ++i) {
      samples_[(head + i) & kRingMask][0] = frames[i][0];
      samples_[(head + i) & kRingMask][1] = frames[i][1];
    }
    head_.store(head + static_cast<std::uint32_t>(count), std::memory_order_release);
  }

  std::uint32_t Fill() const {
    return head_.load(std::memory_order_acquire) - tail_.load(std::memory_order_relaxed);
  }

  const std::int16_t* At(std::uint32_t offset) const {
    return samples_[(tail_.load(std::memory_order_relaxed) + offset) & kRingMask];
  }

  void Drop(std::uint32_t count) { tail_.fetch_add(count, std::memory_order_release); }

  std::uint32_t Overruns() const { return overruns_; }

 private:
  std::int16_t samples_[kRingFrames][2] = {};
  std::atomic<std::uint32_t> head_{0};
  std::atomic<std::uint32_t> tail_{0};
  std::uint32_t overruns_ = 0;
};

class Player final : public MDevSoundObserver {
 public:
  static TInt Run(TAny* self) {
    CTrapCleanup* cleanup = CTrapCleanup::New();
    if (!cleanup) {
      RDebug::Printf("OOT3D audio output: no cleanup stack, audio off");
      return KErrNoMemory;
    }
    TRAPD(err, static_cast<Player*>(self)->RunL());
    if (err != KErrNone) {
      RDebug::Printf("OOT3D audio output stopped: %d, audio off", err);
    }
    delete cleanup;
    return err;
  }

  void Push(const std::int16_t (*frames)[2], std::size_t count) {
    if (running_.load(std::memory_order_relaxed)) {
      ring_.Push(frames, count);
    }
  }

 private:
  void RunL() {
    CActiveScheduler* scheduler = new (ELeave) CActiveScheduler;
    CleanupStack::PushL(scheduler);
    CActiveScheduler::Install(scheduler);
    device_ = CMMFDevSound::NewL();
    CleanupStack::PushL(device_);
    device_->InitializeL(*this, TFourCC(KMMFFourCCCodePCM16), EMMFStatePlaying);
    CActiveScheduler::Start();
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
    device_->SetVolume(device_->MaxVolume());
    step_ = static_cast<double>(kSampleRate) / format_.rate;
    RDebug::Printf("OOT3D audio output %d Hz, %d channels", format_.rate, format_.channels);
    running_.store(true, std::memory_order_relaxed);
    err = symbian::StartPcm16(device_);
    if (err != KErrNone) {
      Fail("start", err);
    }
  }

  void BufferToBeFilled(CMMFBuffer* buffer) override {
    std::span<std::int16_t> out = symbian::RequestPcm16Samples(buffer, format_.channels);
    const std::size_t frames = out.size() / format_.channels;
    const std::uint32_t fill = ring_.Fill();
    const double target = frames * step_ + kFillMargin;
    if (!buffers_) {
      RDebug::Printf("OOT3D audio output buffer %u frames", static_cast<unsigned>(frames));
    }
    double steer = (fill - target) / target * 0.005;
    steer = steer > 0.005 ? 0.005 : (steer < -0.005 ? -0.005 : steer);
    const double step = step_ * (1.0 + steer);
    std::size_t written = 0;
    for (; written < frames; ++written) {
      // Linear interpolation between ring frames 0 and 1, then advance.
      if (ring_.Fill() < 2) {
        ++underruns_;
        break;
      }
      const std::int16_t* a = ring_.At(0);
      const std::int16_t* b = ring_.At(1);
      std::int16_t mixed[2];
      for (int c = 0; c < 2; ++c) {
        mixed[c] = static_cast<std::int16_t>(a[c] + (b[c] - a[c]) * phase_);
      }
      if (format_.channels == 2) {
        out[2 * written] = mixed[0];
        out[2 * written + 1] = mixed[1];
      } else {
        out[written] = static_cast<std::int16_t>((mixed[0] + mixed[1]) >> 1);
      }
      phase_ += step;
      const std::uint32_t advance = static_cast<std::uint32_t>(phase_);
      phase_ -= advance;
      ring_.Drop(advance);
    }
    for (std::size_t i = written * format_.channels; i < out.size(); ++i) {
      out[i] = 0;
    }
    if (++buffers_ % 1024 == 0) {
      RDebug::Printf("OOT3D audio output buffers=%u underruns=%u overruns=%u fill=%u",
                     buffers_, underruns_, ring_.Overruns(), fill);
    }
    symbian::SubmitPcm16(device_, buffer, out.size());
  }

  void PlayError(TInt err) override {
    if (err == KErrUnderflow && symbian::StartPcm16(device_) == KErrNone) {
      return;
    }
    Fail("play", err);
  }

  void ToneFinished(TInt) override {}
  void BufferToBeEmptied(CMMFBuffer*) override {}
  void RecordError(TInt) override {}
  void ConvertError(TInt) override {}
  void DeviceMessage(TUid, const TDesC8&) override {}

  CMMFDevSound* device_ = nullptr;
  symbian::Pcm16Format format_;
  std::atomic<bool> running_{false};
  Ring ring_;
  double step_ = 1.0;
  double phase_ = 0.0;
  std::uint32_t buffers_ = 0;
  std::uint32_t underruns_ = 0;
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

void StartOutput() {
  if (gPlayer) {
    return;
  }
  gPlayer = new Player;
  _LIT(KName, "dsp-out");
  RThread thread;
  // The thread shares this heap: the ring lives in it.
  const TInt err = thread.Create(KName, Player::Run, 0x4000, nullptr, gPlayer);
  if (err != KErrNone) {
    RDebug::Printf("OOT3D audio output thread: %d, audio off", err);
    return;
  }
  thread.SetPriority(EPriorityMore);
  thread.Resume();
  thread.Close();
}

void EnableDump(int seconds) { gDump = new Dump(seconds); }

void PushOutput(const std::int16_t (*frames)[2], std::size_t count) {
  if (gDump) {
    gDump->Write(frames, count);
  }
  if (gPlayer) {
    gPlayer->Push(frames, count);
  }
}

}  // namespace oot3d::audio
