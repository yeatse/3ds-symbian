#include "game.h"
#include "host_thread.h"

#include <e32base.h>
#include <e32debug.h>

#include "crash_report.h"
#include "runtime.h"

namespace ctr {

namespace {

struct Start {
  TThreadFunction function;
  TAny* arg;
};

constexpr TInt kMaxThreads = 16;
RThread gThreads[kMaxThreads];
TInt gThreadCount = 0;

TInt Entry(TAny* p) {
  WatchFaults();
  ctr_set_runfast();
  const Start start = *static_cast<Start*>(p);
  delete static_cast<Start*>(p);
  User::SetCritical(User::EProcessCritical);
  if (!CTrapCleanup::New()) {
    Fatal("host thread cleanup stack", 0);
  }
  return start.function(start.arg);
}

}  // namespace

void StartHostThread(const TDesC& name, TThreadFunction function, TAny* arg,
                     TInt stack_size, TThreadPriority priority) {
  auto* start = new Start{function, arg};
  RThread thread;
  const TInt err = thread.Create(name, Entry, stack_size, nullptr, start);
  if (err != KErrNone) {
    Fatal("create host thread", static_cast<uint32_t>(err));
  }
  thread.SetPriority(priority);
  if (gThreadCount == kMaxThreads) {
    Fatal("too many host threads", kMaxThreads);
  }
  gThreads[gThreadCount++] = thread;
  thread.Resume();
}

void CheckHostThreads() {
  for (TInt i = 0; i < gThreadCount; ++i) {
    if (gThreads[i].ExitType() != EExitPending) {
      const TName name = gThreads[i].Name();
      RDebug::Print(WIDE_L(GAME_TAG, " host thread %S ended"), &name);
      Fatal("host thread ended", gThreads[i].ExitReason());
    }
  }
}

}  // namespace ctr
