#include "game.h"
#include "motion.h"

#include <e32base.h>
#include <e32debug.h>
#include <sensrvaccelerometersensor.h>
#include <sensrvchannel.h>
#include <sensrvchannelfinder.h>
#include <sensrvdatalistener.h>

#include <atomic>
#include <cstring>
#include <new>

#include "crash_report.h"
#include "host_thread.h"
#include "motion_math.h"

namespace ctr::motion {
namespace {

std::atomic<bool> gStarted{false};
std::atomic<bool> gValid{false};
std::atomic<std::int32_t> gRoll{0}, gPitch{0};
int gScale = 100;

class Listener : public MSensrvDataListener {
 public:
  void DataReceived(CSensrvChannel& channel, TInt count, TInt) override {
    for (TInt i = 0; i < count; ++i) {
      TPckgBuf<TSensrvAccelerometerAxisData> sample;
      if (channel.GetData(sample) != KErrNone) break;
      tracker_.Add(static_cast<float>(sample().iAxisX), static_cast<float>(sample().iAxisY),
                   static_cast<float>(sample().iAxisZ));
    }
    gRoll.store(static_cast<std::int32_t>(tracker_.Roll() * 1000), std::memory_order_relaxed);
    gPitch.store(static_cast<std::int32_t>(tracker_.Pitch() * 1000), std::memory_order_relaxed);
    gValid.store(true, std::memory_order_release);
  }

  void DataError(CSensrvChannel&, TSensrvErrorSeverity error) override {
    RDebug::Printf(GAME_TAG " motion: sensor data error %d", static_cast<int>(error));
  }

  void GetDataListenerInterfaceL(TUid, TAny*& interface) override { interface = nullptr; }

 private:
  TiltTracker tracker_;
};

CSensrvChannel* OpenL(Listener* listener) {
  CSensrvChannelFinder* finder = CSensrvChannelFinder::NewLC();
  RSensrvChannelInfoList found;
  CleanupClosePushL(found);
  // The constructor lives in sensrvutil.dll, which the SDK has no proxy for:
  // zero the search conditions as it would and construct the buffers.
  alignas(TSensrvChannelInfo) unsigned char storage[sizeof(TSensrvChannelInfo)];
  std::memset(storage, 0, sizeof(storage));
  auto& wanted = *reinterpret_cast<TSensrvChannelInfo*>(storage);
  new (&wanted.iLocation) TBuf8<KSensrvLocationLength>();
  new (&wanted.iVendorId) TBuf8<KSensrvVendorIdLength>();
  wanted.iChannelType = KSensrvChannelTypeIdAccelerometerXYZAxisData;
  finder->FindChannelsL(found, wanted);
  if (found.Count() == 0) User::Leave(KErrNotFound);
  CSensrvChannel* channel = CSensrvChannel::NewLC(found[0]);
  channel->OpenChannelL();
  // Default data rate: setting it needs TSensrvProperty from sensrvutil.dll.
  channel->StartDataListeningL(listener, 1, 8, 0);
  CleanupStack::Pop(channel);
  CleanupStack::PopAndDestroy(2, finder);  // found, finder
  return channel;
}

TInt MotionThread(TAny*) {
  WatchFaults();
  ctr_set_runfast();
  CTrapCleanup* cleanup = CTrapCleanup::New();
  auto* scheduler = new CActiveScheduler;
  if (!cleanup || !scheduler) return KErrNoMemory;
  CActiveScheduler::Install(scheduler);
  auto* listener = new Listener;
  CSensrvChannel* channel = nullptr;
  TRAPD(err, channel = OpenL(listener));
  if (err != KErrNone) {
    // Optional hardware: the game simply sees a still device.
    RDebug::Printf(GAME_TAG " motion: no accelerometer (%d)", err);
    delete listener;
    delete scheduler;
    delete cleanup;
    return err;
  }
  RDebug::Printf(GAME_TAG " motion: accelerometer open");
  CActiveScheduler::Start();
  delete channel;
  delete listener;
  delete scheduler;
  delete cleanup;
  return KErrNone;
}

}  // namespace

void Start() {
  if (gStarted.exchange(true)) return;
  // Not process-critical, unlike the other host threads: a missing sensor
  // ends this thread alone.
  RThread thread;
  if (thread.Create(_L("motion"), MotionThread, 0x4000, nullptr, nullptr) != KErrNone) {
    RDebug::Printf(GAME_TAG " motion: thread not created");
    return;
  }
  thread.SetPriority(EPriorityMore);
  thread.Resume();
  thread.Close();
}

void Configure(int scale_percent) {
  if (scale_percent > 0) gScale = scale_percent;
}

int ScalePercent() { return gScale; }

bool Read(std::int32_t* roll_mdeg, std::int32_t* pitch_mdeg) {
  if (!gValid.load(std::memory_order_acquire)) return false;
  *roll_mdeg = gRoll.load(std::memory_order_relaxed);
  *pitch_mdeg = gPitch.load(std::memory_order_relaxed);
  return true;
}

}  // namespace ctr::motion
