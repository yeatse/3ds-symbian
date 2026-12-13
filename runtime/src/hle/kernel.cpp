#include "hle/kernel.h"

#include "hle/wait_refs.h"
#include "gpu/perf_stats.h"
#include "runtime.h"

namespace oot3d {

namespace {

constexpr TInt kMaxHandles = 1024;
constexpr uint32_t kHandleBase = 0x1000;
constexpr TInt kMaxThreads = 32;

RMutex gLock;
RelayTiming gRelay;
KObject* gHandles[kMaxHandles];
KThread* gThreads[kMaxThreads];
TInt gThreadCount = 0;
int64_t gExitedGuestCpuUs = 0;

}  // namespace

void KObject::Release() {
  if (--refs_ <= 0) {
    delete this;
  }
}

void KEvent::Signal() {
  if (signaled_) return;
  signaled_ = true;
  WakeReady(this);
}

void InitKernel() {
  if (gLock.CreateLocal() != KErrNone) {
    Fatal("kernel lock", 0);
  }
}

void Lock() { gLock.Wait(); }

void Unlock() { gLock.Signal(); }

void WakeReady(const KObject* changed) {
  for (auto* t : AllThreads()) {
    if (!t->waiting || t->notified || t->arbiter_address) continue;
    if (ReadyOnChange(t, t->wait_objects, t->wait_all, changed)) {
      if (gpu::PerfDetailed() && changed && changed->type() == KType::kEvent &&
          static_cast<const KEvent*>(changed)->relay) {
        t->relay_signal_us = gpu::PerfNowUs();
      }
      t->notified = true;
      t->wake.Signal();
    }
  }
}

void WakeArbiter(KThread* t) {
  t->arbiter_woken = true;
  if (t->waiting && !t->notified) {
    t->notified = true;
    t->wake.Signal();
  }
}

static void Block(TInt timeout) {
  KThread* t = CurrentThread();
  t->waiting = true;
  Unlock();
  TInt err = KErrNone;
  if (timeout < 0) {
    t->wake.Wait();
  } else {
    err = t->wake.Wait(timeout);
  }
  const auto resumed = !err && gpu::PerfDetailed() ? gpu::PerfNowUs() : 0;
  Lock();
  if (t->relay_signal_us && resumed >= t->relay_signal_us) {
    const auto acquired = gpu::PerfNowUs();
    if (acquired >= resumed) {
      ++gRelay.samples;
      gRelay.dispatch += resumed - t->relay_signal_us;
      gRelay.relock += acquired - resumed;
    }
  }
  t->relay_signal_us = 0;
  t->waiting = false;
  if (err == KErrTimedOut && t->notified) {
    // A signal arrived between timeout and reacquiring the lock.
    const TInt drain = t->wake.Poll();
    if (drain) Fatal("wake drain", drain);
  }
  if (err && err != KErrTimedOut) Fatal("thread wait", err);
  t->notified = false;
}

bool Sleep(int64_t* remaining_ns) {
  if (*remaining_ns < 0) {
    Block(-1);
    return true;
  }
  if (*remaining_ns == 0) {
    return false;
  }
  TTime start;
  start.UniversalTime();
  const int64_t us = (*remaining_ns + 999) / 1000;
  const TInt timeout = us > KMaxTInt ? KMaxTInt : static_cast<TInt>(us);
  Block(timeout);
  TTime now;
  now.UniversalTime();
  const int64_t spent = now.MicroSecondsFrom(start).Int64() * 1000;
  *remaining_ns = spent >= *remaining_ns ? 0 : *remaining_ns - spent;
  return *remaining_ns > 0;
}

uint32_t CreateHandle(KObject* object) {
  for (TInt i = 0; i < kMaxHandles; ++i) {
    if (!gHandles[i]) {
      gHandles[i] = object;
      object->AddRef();
      return kHandleBase + i;
    }
  }
  return 0;
}

KObject* GetObject(uint32_t handle) {
  if (handle == kCurrentThread) {
    return CurrentThread();
  }
  const uint32_t index = handle - kHandleBase;
  return index < static_cast<uint32_t>(kMaxHandles) ? gHandles[index] : nullptr;
}

bool CloseHandle(uint32_t handle) {
  const uint32_t index = handle - kHandleBase;
  if (index >= static_cast<uint32_t>(kMaxHandles) || !gHandles[index]) {
    return false;
  }
  KObject* object = gHandles[index];
  gHandles[index] = nullptr;
  object->Release();
  return true;
}

KThread* CurrentThread() {
  const uint32_t base = CurrentSlotBase();
  for (auto* t : AllThreads()) {
    if (t->slot.base == base) return t;
  }
  Fatal("SVC from a thread without a slot", base);
}

void RegisterThread(KThread* thread) {
  if (gThreadCount == kMaxThreads) Fatal("too many threads", kMaxThreads);
  const TInt err = thread->wake.CreateLocal(0);
  if (err) Fatal("create thread wake", err);
  gThreads[gThreadCount++] = thread;
  thread->AddRef();
}

std::span<KThread* const> AllThreads() {
  return {gThreads, static_cast<unsigned>(gThreadCount)};
}

void AddExitedGuestCpuUs(int64_t cpu_us) {
  if (cpu_us > 0) {
    gExitedGuestCpuUs += cpu_us;
  }
}

RelayTiming TakeRelayTiming() {
  Lock();
  const auto result = gRelay;
  gRelay = {};
  Unlock();
  return result;
}

int64_t GuestCpuTimeUs() {
  Lock();
  int64_t total = gExitedGuestCpuUs;
  bool ok = true;
  for (const KThread* t : gThreads) {
    if (!t || t->exited_ || !t->has_host_handle) {
      continue;
    }
    TTimeIntervalMicroSeconds cpu;
    if (t->host.GetCpuTime(cpu) != KErrNone || cpu.Int64() < 0) {
      ok = false;
      break;
    }
    total += cpu.Int64();
  }
  Unlock();
  return ok ? total : -1;
}

}  // namespace oot3d
