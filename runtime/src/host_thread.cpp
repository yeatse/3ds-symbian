#include "host_thread.h"

#include <e32base.h>

#include "crash_report.h"
#include "runtime.h"

namespace oot3d {

namespace {

struct Start {
  TThreadFunction function;
  TAny* arg;
};

TInt Entry(TAny* p) {
  WatchFaults();
  oot3d_set_runfast();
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
  thread.Resume();
  thread.Close();
}

}  // namespace oot3d
