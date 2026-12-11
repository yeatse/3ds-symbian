#include "hle/kernel.h"

#include "runtime.h"

namespace oot3d {

namespace {

constexpr TInt kMaxHandles = 1024;
constexpr uint32_t kHandleBase = 0x1000;
constexpr TInt kMaxThreads = 32;

RMutex gLock;
RCondVar gWake;
KObject* gHandles[kMaxHandles];
KThread* gThreads[kMaxThreads];  // indexed by slot

}  // namespace

void KObject::Release() {
  if (--refs_ <= 0) {
    delete this;
  }
}

void KEvent::Signal() {
  signaled_ = true;
  WakeAll();
}

void InitKernel() {
  if (gLock.CreateLocal() != KErrNone || gWake.CreateLocal() != KErrNone) {
    Fatal("kernel lock", 0);
  }
}

void Lock() { gLock.Wait(); }

void Unlock() { gLock.Signal(); }

void WakeAll() { gWake.Broadcast(); }

bool Sleep(int64_t* remaining_ns) {
  if (*remaining_ns < 0) {
    gWake.Wait(gLock);
    return true;
  }
  if (*remaining_ns == 0) {
    return false;
  }
  TTime start;
  start.UniversalTime();
  const int64_t us = (*remaining_ns + 999) / 1000;
  const TInt timeout = us > KMaxTInt ? KMaxTInt : static_cast<TInt>(us);
  gWake.TimedWait(gLock, timeout);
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
  for (TInt i = 0; i < kMaxThreads; ++i) {
    if (gThreads[i] && gThreads[i]->slot.base == base) {
      return gThreads[i];
    }
  }
  Fatal("SVC from a thread without a slot", base);
}

void RegisterThread(KThread* thread) {
  for (TInt i = 0; i < kMaxThreads; ++i) {
    if (!gThreads[i]) {
      gThreads[i] = thread;
      thread->AddRef();
      return;
    }
  }
  Fatal("too many threads", kMaxThreads);
}

std::span<KThread* const> AllThreads() { return gThreads; }

}  // namespace oot3d
