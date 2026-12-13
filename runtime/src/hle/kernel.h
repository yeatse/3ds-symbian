// Minimal 3DS kernel objects on top of Symbian threads. One process-wide lock
// guards kernel state. Each waiter has a private wake semaphore.
#pragma once

#include <e32std.h>

#include <cstdint>
#include <span>

#include "stack_tls.h"

namespace oot3d {

using std::int64_t;
using std::uint32_t;

inline constexpr uint32_t kResultSuccess = 0;
inline constexpr uint32_t kResultTimeout = 0x09401BFE;
inline constexpr uint32_t kCurrentThread = 0xFFFF8000;
inline constexpr uint32_t kCurrentProcess = 0xFFFF8001;

class KThread;

enum class KType { kEvent, kThread, kArbiter, kProcess, kResourceLimit,
                   kSession, kPort, kMemoryBlock, kMutex, kSemaphore,
                   kTimer };

// Notify eligible waiters while holding the kernel lock.
class KObject;
void WakeReady(const KObject* changed);
void WakeArbiter(KThread* thread);

class KObject {
 public:
  explicit KObject(KType type) : type_(type) {}

  virtual ~KObject() = default;

  KType type() const { return type_; }

  // Waitable objects override both; called with the kernel lock held.
  virtual bool ShouldWait(const KThread* thread) const { return true; }

  virtual void Acquire(KThread* thread) {}

  void AddRef() { ++refs_; }

  void Release();  // deletes the object at zero; caller holds the lock

 private:
  KType type_;
  TInt refs_ = 0;
};

class KEvent : public KObject {
 public:
  enum ResetType { kOneShot = 0, kSticky = 1, kPulse = 2 };

  explicit KEvent(uint32_t reset) : KObject(KType::kEvent), reset_(reset) {}

  bool ShouldWait(const KThread*) const override { return !signaled_; }

  void Acquire(KThread*) override {
    if (reset_ == kOneShot) {
      signaled_ = false;
    }
  }

  // Caller holds the kernel lock.
  bool relay = false;
  void Signal();

  void Clear() { signaled_ = false; }

 private:
  uint32_t reset_;
  bool signaled_ = false;
};

class KMutex : public KObject {
 public:
  KMutex() : KObject(KType::kMutex) {}

  bool ShouldWait(const KThread* thread) const override {
    return owner_ && owner_ != thread;
  }

  void Acquire(KThread* thread) override {
    owner_ = thread;
    ++count_;
  }

  // False when the caller does not own the mutex.
  bool Release(const KThread* thread) {
    if (owner_ != thread) {
      return false;
    }
    if (--count_ == 0) {
      owner_ = nullptr;
      WakeReady(this);
    }
    return true;
  }

 private:
  KThread* owner_ = nullptr;
  TInt count_ = 0;
};

// Memory shared with an HLE service. It has no storage until the guest maps
// it; then `host` is the mapped address and stays there.
class KMemoryBlock : public KObject {
 public:
  explicit KMemoryBlock(uint32_t size)
      : KObject(KType::kMemoryBlock), size(size) {}

  uint8_t* host = nullptr;
  uint32_t size;
};

class KThread : public KObject {
 public:
  KThread() : KObject(KType::kThread) {}

  bool ShouldWait(const KThread*) const override { return !exited_; }

  uint32_t id = 0;
  int priority = 0x30;
  Slot slot;
  uint32_t entry = 0;
  uint32_t arg = 0;
  RThread host;
  RSemaphore wake;
  bool waiting = false;
  bool notified = false;
  std::uint64_t relay_signal_us = 0;
  bool has_host_handle = false;
  std::span<KObject*> wait_objects;
  bool wait_all = false;
  bool exited_ = false;
  // Address arbitration.
  uint32_t arbiter_address = 0;
  bool arbiter_woken = false;
  // Last SVC other than GetSystemTick, for DumpThreads().
  uint32_t wait_handle = 0;
  uint32_t last_svc = 0;
  uint32_t last_args[4] = {};
  uint32_t last_lr = 0;
  uint32_t last_sp = 0;  // guest SP at that SVC
};

// Kernel lock and wake-ups.
void InitKernel();

void Lock();

void Unlock();

// svcGetSystemTick's clock: 268,111,856 Hz ARM11 ticks.
uint64_t SystemTicks();

// Prints every live guest thread's last SVC; caller holds the lock.
void DumpThreads();

// Blocks with the lock held (it is released while asleep). Returns false on
// timeout; timeout_ns < 0 waits forever.
bool Sleep(int64_t* remaining_ns);

// Handle table and object references; the caller holds the kernel lock.
// Returns 0 when the table is full.
uint32_t CreateHandle(KObject* object);

// Resolves the pseudo-handles too; valid until the lock is released.
KObject* GetObject(uint32_t handle);

template <typename T>
T* Get(uint32_t handle, KType type) {
  KObject* object = GetObject(handle);
  return object && object->type() == type ? static_cast<T*>(object) : nullptr;
}

bool CloseHandle(uint32_t handle);

KThread* CurrentThread();

void RegisterThread(KThread* thread);

// Cumulative CPU time across all guest threads (us), or -1 if unsupported.
struct RelayTiming {
  uint32_t samples = 0;
  std::uint64_t dispatch = 0, relock = 0;
};
RelayTiming TakeRelayTiming();
int64_t GuestCpuTimeUs();
void AddExitedGuestCpuUs(int64_t cpu_us);

// Every registered thread in registration order. Caller holds the lock.
std::span<KThread* const> AllThreads();

}  // namespace oot3d
