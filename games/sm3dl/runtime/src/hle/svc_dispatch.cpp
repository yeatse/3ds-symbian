// 3DS SVC entry point. Each SVC arrives on the calling guest thread with its
// registers in an SvcFrame; results are written back into the frame. Register
// usage follows the kernel ABI, not the SDK wrappers (the loader runs the
// original wrapper bodies around the SVC).

#include "hle/svc_dispatch.h"

#include <e32debug.h>
#include <f32file.h>

#include <cstdio>

#include "gpu/perf_stats.h"
#include "hle/ipc.h"
#include "hle/kernel.h"
#include "hle/memory.h"
#include "hle/wait_refs.h"
#include "crash_report.h"
#include "patch_format.h"
#include "runtime.h"
#include "stack_tls.h"

namespace sm3dl {

namespace {

constexpr uint32_t kProcessId = 0x30;
constexpr uint32_t kInvalidHandle = 0xD8E007F7;
constexpr uint32_t kOutOfHandles = 0xD8600413;

SvcFrame* gCurrentFrame = nullptr;  // last frame, for Fatal's context dump
uint32_t gNextThreadId = 1;

int64_t Nanoseconds(uint32_t lo, uint32_t hi) {
  return static_cast<int64_t>((static_cast<TUint64>(hi) << 32) | lo);
}

void Dump(const SvcFrame& f) {
  for (int i = 0; i < 12; i += 4) {
    RDebug::Printf("SM3DL   r%d=0x%08x r%d=0x%08x r%d=0x%08x r%d=0x%08x", i,
                   f.r[i], i + 1, f.r[i + 1], i + 2, f.r[i + 2], i + 3,
                   f.r[i + 3]);
  }
  RDebug::Printf("SM3DL   r12=0x%08x lr=0x%08x (orig 0x%08x) tls=0x%08x",
                 f.r[12], f.lr, HostToOrig(f.lr), CurrentSlotBase());
  // Guest words right after a call: the return addresses, innermost first.
  const uint32_t top = CurrentSlotBase() + kSlotSize - 16;
  for (uint32_t a = reinterpret_cast<uint32_t>(&f), n = 0; a < top && n < 32;
       a += 4) {
    const uint32_t v = *reinterpret_cast<const uint32_t*>(a);
    const uint32_t orig = HostToOrig(v);
    if (orig <= kOrigImageBase || orig >= gImage.orig_end || (v & 3)) continue;
    const uint32_t call = reinterpret_cast<const uint32_t*>(v)[-1];
    if ((call & 0x0F000000) == 0x0B000000 || (call & 0x0FFFFFF0) == 0x012FFF30) {
      RDebug::Printf("SM3DL   called from orig 0x%08x", orig - 4);
      ++n;
    }
  }
}

}  // namespace

uint64_t SystemTicks() {
  TTime now;
  now.UniversalTime();
  const TUint64 us = static_cast<TUint64>(now.Int64());
  return us * 268 + us * 111856 / 1000000;
}

namespace {

void GetSystemTick(SvcFrame& f) {
  const uint64_t ticks = SystemTicks();
  f.r[0] = static_cast<uint32_t>(ticks);
  f.r[1] = static_cast<uint32_t>(ticks >> 32);
}

void Created(SvcFrame& f, KObject* object) {
  const uint32_t handle = CreateHandle(object);
  f.r[0] = handle ? kResultSuccess : kOutOfHandles;
  f.r[1] = handle;
  if (!handle) {
    delete object;
  }
}

void ExitCurrentThread() {
  Lock();
  KThread* thread = CurrentThread();
  if (gpu::PerfEnabled() && thread->has_host_handle) {
    TTimeIntervalMicroSeconds cpu;
    if (thread->host.GetCpuTime(cpu) == KErrNone && cpu.Int64() >= 0) {
      AddExitedGuestCpuUs(cpu.Int64());
    }
  }
  thread->exited_ = true;
  RDebug::Printf("SM3DL thread %u exits", thread->id);
  WakeReady(thread);
  Unlock();
  User::Exit(KErrNone);
}

TInt GuestThreadMain(TAny* arg) {
  KThread* thread = static_cast<KThread*>(arg);
  WatchFaults();
  User::SetCritical(User::EProcessCritical);
  sm3dl_call_on_stack(thread->entry, thread->slot.top, thread->arg);
  ExitCurrentThread();
  return KErrNone;
}

// Loader threads run below the game's main thread on the 3DS, which idles in
// every frame. Here the main and GPU threads can use the whole core, so a lower
// host priority would keep the loaders from ever running.
TThreadPriority HostPriority(int priority) {
  return priority < 0x20 ? EPriorityMore : EPriorityNormal;
}

void CreateThread(SvcFrame& f) {
  ReapThreads();
  KThread* thread = new KThread;
  thread->priority = static_cast<int>(f.r[0]);
  thread->entry = f.r[1];
  thread->arg = f.r[2];
  thread->id = gNextThreadId++;
  if (AllocateSlot(&thread->slot) != KErrNone) {
    Fatal("no free stack slot", thread->id);
  }
  TBuf<16> name;
  name.Format(_L("guest%u"), thread->id);
  const TInt err = thread->host.Create(name, GuestThreadMain, 0x4000, nullptr,
                                       thread);
  if (err != KErrNone) {
    Fatal("RThread::Create", static_cast<uint32_t>(err));
  }
  thread->has_host_handle = true;
  thread->host.SetPriority(HostPriority(thread->priority));
  RDebug::Printf("SM3DL CreateThread id=%u prio=0x%x entry=0x%08x (orig "
                 "0x%08x) arg=0x%08x core=%d",
                 thread->id, thread->priority, thread->entry,
                 HostToOrig(thread->entry), thread->arg, f.r[4]);
  RegisterThread(thread);
  Created(f, thread);
  thread->host.Resume();
}

void WaitSynchronizationN(SvcFrame& f) {
  const uint32_t* handles = reinterpret_cast<const uint32_t*>(f.r[1]);
  const TInt count = static_cast<TInt>(f.r[2]);
  const bool wait_all = f.r[3] != 0;
  int64_t remaining = Nanoseconds(f.r[0], f.r[4]);
  if (count < 0 || count > 64) {
    Fatal("WaitSynchronizationN count", f.r[2]);
  }
  KObject* objects[64];
  KThread* self = CurrentThread();
  for (TInt i = 0; i < count; ++i) {
    objects[i] = GetObject(handles[i]);
    if (!objects[i]) {
      f.r[0] = kInvalidHandle;
      return;
    }
  }
  const auto targets = std::span(objects, static_cast<unsigned>(count));
  const WaitRefs<KObject> refs(targets);
  for (;;) {
    const TInt ready = ReadyIndex(self, targets, wait_all);
    if (ready >= 0) {
      if (wait_all) {
        for (auto* object : targets) object->Acquire(self);
      } else {
        objects[ready]->Acquire(self);
      }
      f.r[0] = kResultSuccess;
      f.r[1] = static_cast<uint32_t>(ready);
      return;
    }
    self->wait_handle = count ? handles[0] : 0;
    self->wait_objects = targets;
    self->wait_all = wait_all;
    const bool woke = Sleep(&remaining);
    self->wait_objects = {};
    self->wait_handle = 0;
    if (!woke) {
      f.r[0] = kResultTimeout;
      f.r[1] = 0xFFFFFFFF;
      return;
    }
  }
}

// Holds the lock while touching the word, so it is atomic with respect to
// the other HLE arbiter calls (the 3DS kernel gives the same guarantee).
void ArbitrateAddress(SvcFrame& f) {
  if (!Get<KObject>(f.r[0], KType::kArbiter)) {
    f.r[0] = kInvalidHandle;
    return;
  }
  const uint32_t address = f.r[1];
  const uint32_t type = f.r[2];
  const int32_t value = static_cast<int32_t>(f.r[3]);
  int64_t remaining = type >= 3 ? Nanoseconds(f.r[4], f.r[5]) : -1;
  volatile int32_t* word = reinterpret_cast<volatile int32_t*>(address);
  f.r[0] = kResultSuccess;
  if (type == 0) {  // signal up to `value` waiters, all when negative
    TInt left = value < 0 ? KMaxTInt : value;
    // Highest guest priority (lowest number) first.
    while (left > 0) {
      KThread* best = nullptr;
      for (KThread* t : AllThreads()) {
        if (t && t->arbiter_address == address && !t->arbiter_woken &&
            (!best || t->priority < best->priority)) {
          best = t;
        }
      }
      if (!best) {
        break;
      }
      WakeArbiter(best);
      --left;
    }
    return;
  }
  if (type > 4) {
    Fatal("ArbitrateAddress type", type);
  }
  if (*word >= value) {
    return;
  }
  if (type == 2 || type == 4) {
    *word = *word - 1;
  }
  KThread* self = CurrentThread();
  self->arbiter_address = address;
  self->arbiter_woken = false;
  while (!self->arbiter_woken) {
    if (!Sleep(&remaining)) {
      f.r[0] = kResultTimeout;
      break;
    }
  }
  self->arbiter_address = 0;
  self->arbiter_woken = false;
}

// Only the current values; names follow the 3DS ResourceLimitType order.
void ResourceLimitValues(SvcFrame& f) {
  if (!Get<KObject>(f.r[1], KType::kResourceLimit)) {
    f.r[0] = kInvalidHandle;
    return;
  }
  TInt64* values = reinterpret_cast<TInt64*>(f.r[0]);
  const uint32_t* names = reinterpret_cast<const uint32_t*>(f.r[2]);
  for (uint32_t i = 0; i < f.r[3]; ++i) {
    TInt64 value = 0;
    switch (names[i]) {
      case 1:  // COMMIT
        value = CommittedMemory();
        break;
      case 2: {  // THREAD
        for (KThread* t : AllThreads()) {
          value += t && !t->exited_ ? 1 : 0;
        }
        break;
      }
      default:
        Fatal("resource limit name", names[i]);
    }
    RDebug::Printf("SM3DL ResourceLimitCurrent name=%u value=0x%x", names[i],
                   static_cast<uint32_t>(value));
    values[i] = value;
  }
  f.r[0] = kResultSuccess;
}

// MapMemoryBlock(handle, addr, my perm, other perm). The guest picks addr
// from its region allocator, whose base the loader moved into a window.
void MapMemoryBlock(SvcFrame& f) {
  KMemoryBlock* block = Get<KMemoryBlock>(f.r[0], KType::kMemoryBlock);
  if (!block) {
    f.r[0] = kInvalidHandle;
    return;
  }
  auto* addr = reinterpret_cast<uint8_t*>(f.r[1]);
  RDebug::Printf("SM3DL MapMemoryBlock handle=0x%x addr=0x%08x size=0x%x",
                 f.r[0], f.r[1], block->size);
  if (block->host && block->host != addr) {
    Fatal("memory block mapped at a second address", f.r[1]);
  }
  if (!block->host) {
    if (block->size) {
      CommitWindow(f.r[1], (block->size + 0xFFF) & ~0xFFFu);
    }
    block->host = addr;
  }
  f.r[0] = kResultSuccess;
}

TInt gTraceLeft = 0;

// The most recent SVCs, printed by DumpThreads().
struct RecentSvc {
  uint32_t thread, number, r[4], lr;
};
constexpr TInt kRecent = 256;
RecentSvc gRecent[kRecent];
TInt gRecentNext = 0;

void Trace(uint32_t number, const SvcFrame& f) {
  --gTraceLeft;
  const KThread* thread = CurrentThread();
  RDebug::Printf(
      "SM3DL svc t=%u n=0x%02x r0=0x%x r1=0x%x r2=0x%x r3=0x%x lr=0x%08x",
      thread ? thread->id : 0, number, f.r[0], f.r[1], f.r[2], f.r[3],
      HostToOrig(f.lr));
}

void Dispatch(uint32_t number, SvcFrame& f) {
  if (number != 0x28) {
    if (gTraceLeft > 0) {
      Trace(number, f);
    }
    if (KThread* self = CurrentThread()) {
      RecentSvc& recent = gRecent[gRecentNext++ % kRecent];
      recent = {self->id, number, {f.r[0], f.r[1], f.r[2], f.r[3]}, f.lr};
      self->last_svc = number;
      __builtin_memcpy(self->last_args, f.r, sizeof self->last_args);
      self->last_lr = f.lr;
      self->last_sp = reinterpret_cast<uint32_t>(&f + 1);
    }
  }
  switch (number) {
    case 0x01:
      Unlock();
      ControlMemory(f.r);
      Lock();
      return;
    case 0x03:
      RDebug::Printf("SM3DL ExitProcess");
      Unlock();
      RProcess().Kill(KErrNone);
      return;
    case 0x08:
      CreateThread(f);
      return;
    case 0x09:
      Unlock();
      ExitCurrentThread();
      return;
    case 0x0A: {
      const int64_t ns = Nanoseconds(f.r[0], f.r[1]);
      Unlock();
      User::AfterHighRes(static_cast<TInt>(ns > 0 ? ns / 1000 : 0));
      Lock();
      return;
    }
    case 0x0B:    // GetThreadPriority(out, thread)
    case 0x37: {  // GetThreadId(out, thread)
      const KThread* thread = Get<KThread>(f.r[1], KType::kThread);
      if (!thread) {
        f.r[0] = kInvalidHandle;
        return;
      }
      f.r[0] = kResultSuccess;
      f.r[1] = number == 0x0B ? static_cast<uint32_t>(thread->priority)
                              : thread->id;
      return;
    }
    case 0x0C: {  // SetThreadPriority(thread, priority)
      KThread* thread = Get<KThread>(f.r[0], KType::kThread);
      if (!thread) {
        f.r[0] = kInvalidHandle;
        return;
      }
      if (f.r[1] > 0x3F) {
        Fatal("thread priority", f.r[1]);
      }
      thread->priority = static_cast<int>(f.r[1]);
      if (thread->has_host_handle) {
        thread->host.SetPriority(HostPriority(thread->priority));
      }
      f.r[0] = kResultSuccess;
      return;
    }
    case 0x13: {  // CreateMutex(out, initially locked)
      auto* mutex = new KMutex;
      if (f.r[1]) {
        mutex->Acquire(CurrentThread());
      }
      Created(f, mutex);
      return;
    }
    case 0x14: {
      KMutex* mutex = Get<KMutex>(f.r[0], KType::kMutex);
      f.r[0] = !mutex                          ? kInvalidHandle
               : mutex->Release(CurrentThread()) ? kResultSuccess
                                                 : 0xD8E0041F;  // not owner
      return;
    }
    case 0x17:
      Created(f, new KEvent(f.r[1]));
      return;
    case 0x18:
    case 0x19: {
      KEvent* event = Get<KEvent>(f.r[0], KType::kEvent);
      if (!event) {
        f.r[0] = kInvalidHandle;
        return;
      }
      number == 0x18 ? event->Signal() : event->Clear();
      f.r[0] = kResultSuccess;
      return;
    }
    case 0x1E: {  // CreateMemoryBlock(other perm, addr, size, my perm)
      if (!f.r[1]) {
        Fatal("memory block without backing memory", f.r[2]);
      }
      RDebug::Printf("SM3DL CreateMemoryBlock addr=0x%08x size=0x%x", f.r[1], f.r[2]);
      auto* block = new KMemoryBlock(f.r[2]);
      block->host = reinterpret_cast<uint8_t*>(f.r[1]);
      Created(f, block);
      return;
    }
    case 0x1F:
      MapMemoryBlock(f);
      return;
    case 0x20:  // UnmapMemoryBlock: blocks stay where they are
      f.r[0] = Get<KMemoryBlock>(f.r[0], KType::kMemoryBlock)
                   ? kResultSuccess
                   : kInvalidHandle;
      return;
    case 0x21:
      Created(f, new KObject(KType::kArbiter));
      return;
    case 0x22:
      ArbitrateAddress(f);
      return;
    case 0x23:
      f.r[0] = CloseHandle(f.r[0]) ? kResultSuccess : kInvalidHandle;
      return;
    case 0x25:
      WaitSynchronizationN(f);
      return;
    case 0x27: {
      KObject* object = GetObject(f.r[1]);
      if (!object) {
        f.r[0] = kInvalidHandle;
        return;
      }
      const uint32_t handle = CreateHandle(object);
      f.r[0] = handle ? kResultSuccess : kOutOfHandles;
      f.r[1] = handle;
      return;
    }
    case 0x28:
      GetSystemTick(f);
      return;
    case 0x38:
      Created(f, new KObject(KType::kResourceLimit));
      return;
    case 0x3A:
      ResourceLimitValues(f);
      return;
    case 0x2D:
      ConnectToPort(f.r);
      return;
    case 0x32:
      SendSyncRequest(f.r);
      return;
    case 0x35:
      f.r[0] = kResultSuccess;
      f.r[1] = kProcessId;
      return;
    case 0x3C:
      Fatal("svcBreak", f.r[0]);
    default:
      Fatal("unimplemented SVC", number);
  }
}

}  // namespace

void SetSvcTrace(int count) { gTraceLeft = count; }

void DumpThreads() {
  const TInt start = gRecentNext > kRecent ? gRecentNext - kRecent : 0;
  for (TInt i = start; i < gRecentNext; ++i) {
    const RecentSvc& r = gRecent[i % kRecent];
    RDebug::Printf("SM3DL recent t=%u n=0x%02x r0=0x%x r1=0x%x r2=0x%x r3=0x%x lr=0x%08x",
                   r.thread, r.number, r.r[0], r.r[1], r.r[2], r.r[3],
                   HostToOrig(r.lr));
  }
  for (const KThread* t : AllThreads()) {
    if (!t || t->exited_) {
      continue;
    }
    RDebug::Printf(
        "SM3DL thread %u prio=0x%x last svc=0x%02x r0=0x%x r1=0x%x r2=0x%x "
        "r3=0x%x lr=0x%08x (orig 0x%08x)",
        t->id, t->priority, t->last_svc, t->last_args[0], t->last_args[1],
        t->last_args[2], t->last_args[3], t->last_lr, HostToOrig(t->last_lr));
    if (t->arbiter_address) {
      const auto* word = reinterpret_cast<const volatile int32_t*>(t->arbiter_address);
      RDebug::Printf("SM3DL   arbiter value=%d woken=%d", *word, t->arbiter_woken);
    } else if (t->wait_handle) {
      RDebug::Printf("SM3DL   waiting first handle=0x%x", t->wait_handle);
    }
    // Stack words that look like return addresses into the image.
    const auto* stack = reinterpret_cast<const uint32_t*>(t->last_sp);
    TBuf8<160> chain;
    for (TInt i = 0, found = 0; i < 128 && found < 10 && t->last_sp; ++i) {
      const uint32_t orig = HostToOrig(stack[i]);
      if (orig >= kOrigImageBase && orig < gImage.orig_end && (orig & 3) == 0) {
        chain.AppendFormat(_L8(" %x"), orig);
        ++found;
      }
    }
    chain.Append('\0');
    RDebug::Printf("SM3DL   stack:%s", chain.Ptr());
  }
}

void Fatal(const char* what, uint32_t detail) {
  RDebug::Printf("SM3DL FATAL %s detail=0x%08x", what, detail);
  if (gCurrentFrame) {
    Dump(*gCurrentFrame);
  }
  char buf[160];
  const int n = std::snprintf(buf, sizeof(buf), "SM3DL FATAL %s detail=0x%08x\n",
                              what ? what : "", detail);
  if (n > 0) WriteFatalFile(buf, n < static_cast<int>(sizeof(buf)) ? n : sizeof(buf) - 1);
  _LIT(KCategory, "SM3DL");
  RProcess().Panic(KCategory, 1);
  for (;;) {
  }
}

[[noreturn]] void StartMainThread(uint32_t entry) {
  RegisterServices();
  KThread* thread = new KThread;
  thread->id = gNextThreadId++;
  thread->entry = entry;
  if (AllocateSlot(&thread->slot) != KErrNone) {
    Fatal("no slot for the main thread", 0);
  }
  if (thread->host.Open(RThread().Id(), EOwnerProcess) == KErrNone) {
    thread->has_host_handle = true;
  }
  Lock();
  RegisterThread(thread);
  Unlock();
  RDebug::Printf("SM3DL enter _start=0x%08x sp=0x%08x", entry,
                 thread->slot.top);
  const uint32_t result = sm3dl_call_on_stack(entry, thread->slot.top, 0);
  Fatal("_start returned", result);
}

}  // namespace sm3dl

extern "C" void sm3dl_svc_dispatch(std::uint32_t number,
                                   sm3dl::SvcFrame* frame) {
  sm3dl::Lock();
  sm3dl::gCurrentFrame = frame;
  sm3dl::Dispatch(number, *frame);
  sm3dl::Unlock();
}
