#include <e32base.h>
#include <guest_pcm16.h>
#include <guest_volume_keys.h>
#include <mmf/common/mmffourcc.h>
#include <mmf/server/sounddevice.h>

TInt PhoneRecord(const char* name, TInt result);

void MarkPlayback(bool active);

namespace {
class AudioCheck final : public MDevSoundObserver {
 public:
  void RunL() {
    auto* scheduler = new (ELeave) CActiveScheduler;
    CleanupStack::PushL(scheduler);
    CActiveScheduler::Install(scheduler);
    User::LeaveIfError(PhoneRecord("devsound_begin", 0));
    device_ = CMMFDevSound::NewL();
    CleanupStack::PushL(device_);
    User::LeaveIfError(PhoneRecord("init_begin", 0));
    device_->InitializeL(*this, TFourCC(KMMFFourCCCodePCM16), EMMFStatePlaying);
    User::LeaveIfError(PhoneRecord("remcon_begin", 0));
    CBase* listener = nullptr;
    TRAPD(keyErr, listener = symbian::OpenVolumeKeysL(Key, this));
    if (listener) {
      CleanupStack::PushL(listener);
    }
    PhoneRecord("remcon", keyErr);
    auto* timer = CPeriodic::NewL(CActive::EPriorityHigh);
    CleanupStack::PushL(timer);
    timer->Start(8000000, 8000000, TCallBack(Timeout, this));
    CActiveScheduler::Start();
    CleanupStack::PopAndDestroy(timer);
    device_->Stop();
    if (listener) {
      CleanupStack::PopAndDestroy(listener);
    }
    CleanupStack::PopAndDestroy(device_);
    CActiveScheduler::Install(nullptr);
    CleanupStack::PopAndDestroy(scheduler);
    User::LeaveIfError(result_ ? result_ : keyErr);
  }

 private:
  static void Key(void*, int) {}
  static TInt Timeout(TAny* p) {
    static_cast<AudioCheck*>(p)->Finish("timeout", KErrTimedOut);
    return 0;
  }
  void Finish(const char* name, TInt error) {
    MarkPlayback(false);
    result_ = PhoneRecord(name, error);
    CActiveScheduler::Stop();
  }
  void InitializeComplete(TInt err) override {
    if (err) {
      Finish("init", err);
      return;
    }
    PhoneRecord("init", 0);
    const int rates[] = {32000, 48000, 44100, 22050, 16000};
    err = symbian::ConfigurePcm16(device_, rates, &format_);
    if (err) {
      Finish("configure", err);
      return;
    }
    PhoneRecord("configure", 0);
    PhoneRecord("play_begin", 0);
    err = symbian::StartPcm16(device_);
    if (err) {
      Finish("play", err);
    }
  }
  void BufferToBeFilled(CMMFBuffer* buffer) override {
    if (submitted_ == 8) {
      Finish("eight_submitted", 0);
      return;
    }
    auto out = symbian::RequestPcm16Samples(buffer, format_.channels);
    if (out.empty()) {
      Finish("empty_buffer", KErrCorrupt);
      return;
    }
    if (!submitted_) {
      PhoneRecord("first_buffer", 0);
    }
    Mem::FillZ(out.data(), out.size_bytes());
    ++submitted_;
    symbian::SubmitPcm16(device_, buffer, out.size());
    if (submitted_ == 1) {
      MarkPlayback(true);
    }
  }
  void PlayError(TInt err) override {
    Finish("play_error", err ? err : KErrGeneral);
  }
  void ToneFinished(TInt) override {}
  void BufferToBeEmptied(CMMFBuffer*) override {}
  void RecordError(TInt) override {}
  void ConvertError(TInt) override {}
  void DeviceMessage(TUid, const TDesC8&) override {}

  CMMFDevSound* device_ = nullptr;
  symbian::Pcm16Format format_;
  TInt submitted_ = 0;
  TInt result_ = KErrGeneral;
};
}  // namespace

TInt RunAudio() {
  auto* cleanup = CTrapCleanup::New();
  if (!cleanup) {
    return PhoneRecord("cleanup_stack", KErrNoMemory);
  }
  AudioCheck check;
  TRAPD(err, check.RunL());
  delete cleanup;
  return PhoneRecord("audio_exit", err);
}
